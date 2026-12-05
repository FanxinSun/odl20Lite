#include <odl/harness/optical_campaign.hpp>

#include <odl/atmosphere/space_weather.hpp>
#include <odl/core/units.hpp>
#include <odl/dynamics/force_set.hpp>
#include <odl/dynamics/parameter.hpp>
#include <odl/dynamics/variational.hpp>
#include <odl/eop/series.hpp>
#include <odl/ephemerides/ephemeris.hpp>
#include <odl/estimation/joint_covariance.hpp>
#include <odl/estimation/levenberg_marquardt.hpp>
#include <odl/estimation/normal_equations.hpp>
#include <odl/forcemodel/earth_orientation.hpp>
#include <odl/forcemodel/gravity_force.hpp>
#include <odl/forcemodel/relativity_force.hpp>
#include <odl/forcemodel/scaled_force.hpp>
#include <odl/forcemodel/third_body_force.hpp>
#include <odl/forcemodel/tides_force.hpp>
#include <odl/frames/transform.hpp>
#include <odl/gravity/field.hpp>
#include <odl/gravity/scaling.hpp>
#include <odl/harness/memoized_force.hpp>
#include <odl/harness/time_varying_drag.hpp>
#include <odl/integrators/integrate.hpp>
#include <odl/io/horizons.hpp>
#include <odl/macromodel/cited.hpp>
#include <odl/macromodel/macromodel.hpp>
#include <odl/measmod/tracks.hpp>
#include <odl/shadow/conical.hpp>
#include <odl/srp/srp.hpp>
#include <odl/thirdbody/attraction.hpp>
#include <odl/tides/ocean.hpp>

#include <algorithm>
#include <cmath>
#include <fstream>
#include <limits>
#include <optional>
#include <sstream>

namespace odl::harness {

namespace dyn = odl::dyn;
namespace est = odl::estimation;

namespace {

constexpr double kMaxPieceS = 86400.0;
constexpr double kFastStepS = 10.0;
constexpr double kLightTimeTaylorS = 0.02;
constexpr double kDensePassMaxSpanS = 60.0;
constexpr double kDenseGridStepS = 1.0;
constexpr double kDensePassPadS = 0.05;
constexpr double kDegToRad = 0.0174532925199432957692;
constexpr double kRadToArcsec = 206264.8062470963551565;

[[nodiscard]] HarnessError refusal(std::string_view id, std::string text) {
    return HarnessError{id, std::move(text)};
}

template <class E>
[[nodiscard]] HarnessError passed_on(std::string_view id, const char* what, const E& e) {
    return HarnessError{id, std::string(what) + ": " + std::string(e.id) + " " + std::string(e.message)};
}

[[nodiscard]] odl::Result<std::string, HarnessError> slurp_file(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return odl::err(refusal("HARN-F-040", "cannot read " + path));
    std::ostringstream os;
    os << f.rdbuf();
    return os.str();
}

struct OpticalBundle {
    dyn::ParameterRegistry registry;
    std::vector<dyn::ParameterId> fitted_pids;
    std::optional<dyn::ParameterId> cd_pid;
    std::optional<dyn::ParameterId> srp_pid;
    std::unique_ptr<dyn::ForceSet> set;
    bool has_drag = false;
};

[[nodiscard]] odl::Result<std::unique_ptr<OpticalBundle>, HarnessError> build_optical_bundle(
    const OpticalWorld& world,
    const OpticalFitOptions& opt);

[[nodiscard]] odl::Result<odl::frames::GcrsState, HarnessError> short_propagate_state(
    const dyn::ForceSet& forces,
    const dyn::ParameterSet& params,
    const odl::frames::GcrsState& x0,
    double step,
    double tol) {
    if (step == 0.0) return x0;
    bool failed = false;
    HarnessError fail_err{"HARN-F-043", ""};

    odl::integrators::Vec<6> y0{
        x0.position().x, x0.position().y, x0.position().z,
        x0.velocity().x, x0.velocity().y, x0.velocity().z};
    const auto t_start = x0.epoch();
    auto rhs = [&](double s, const odl::integrators::Vec<6>& u) -> odl::integrators::Vec<6> {
        odl::integrators::Vec<6> d{};
        if (failed) {
            d[0] = std::numeric_limits<double>::quiet_NaN();
            return d;
        }
        const auto when = t_start.add(odl::time::Duration::from_seconds(s));
        const odl::frames::GcrsState st{
            when, Vec3{u[0], u[1], u[2]}, Vec3{u[3], u[4], u[5]}};
        auto der = forces.derivative(when, st, params);
        if (!der) {
            failed = true;
            fail_err = passed_on("HARN-F-043", "force derivative", der.error());
            d[0] = std::numeric_limits<double>::quiet_NaN();
            return d;
        }
        d[0] = der->velocity_km_s.x;
        d[1] = der->velocity_km_s.y;
        d[2] = der->velocity_km_s.z;
        d[3] = der->acceleration_km_s2.x;
        d[4] = der->acceleration_km_s2.y;
        d[5] = der->acceleration_km_s2.z;
        return d;
    };

    auto sol = odl::integrators::integrate<odl::integrators::Vec<6>>(
        rhs, 0.0, y0, step, tol, odl::integrators::Control{}, step);
    if (failed) return odl::err(fail_err);
    if (!sol) return odl::err(passed_on("HARN-F-043", "short_propagate_state", sol.error()));
    return odl::frames::GcrsState{
        t_start.add(odl::time::Duration::from_seconds(step)),
        Vec3{sol->y[0], sol->y[1], sol->y[2]},
        Vec3{sol->y[3], sol->y[4], sol->y[5]}};
}

[[nodiscard]] odl::Result<void, HarnessError> short_propagate_variational(
    const dyn::ForceSet& forces,
    const dyn::ParameterSet& params,
    const std::vector<dyn::ParameterId>& fitted_pids,
    const odl::frames::GcrsState& x0,
    double step,
    double tol,
    odl::frames::GcrsState& state_out,
    dyn::Mat6& phi_step_out,
    std::vector<std::array<double, 6>>& sens_step_out) {
    const std::size_t nf = fitted_pids.size();
    const std::size_t width = 42 + 6 * nf;
    if (step == 0.0) {
        state_out = x0;
        phi_step_out = dyn::identity6();
        sens_step_out.assign(nf, std::array<double, 6>{});
        return {};
    }

    odl::integrators::DynVec y0(width, 0.0);
    y0[0] = x0.position().x; y0[1] = x0.position().y; y0[2] = x0.position().z;
    y0[3] = x0.velocity().x; y0[4] = x0.velocity().y; y0[5] = x0.velocity().z;
    for (std::size_t i = 0; i < 6; ++i) y0[6 + i * 6 + i] = 1.0;

    bool failed = false;
    HarnessError fail_err{"HARN-F-043", ""};
    const auto t_start = x0.epoch();

    auto rhs = [&](double s, const odl::integrators::DynVec& u) -> odl::integrators::DynVec {
        odl::integrators::DynVec d(width, 0.0);
        if (failed) {
            d[0] = std::numeric_limits<double>::quiet_NaN();
            return d;
        }
        const auto when = t_start.add(odl::time::Duration::from_seconds(s));
        const odl::frames::GcrsState st{
            when, Vec3{u[0], u[1], u[2]}, Vec3{u[3], u[4], u[5]}};
        auto der = forces.derivative(when, st, params);
        if (!der) {
            failed = true;
            fail_err = passed_on("HARN-F-043", "force derivative", der.error());
            d[0] = std::numeric_limits<double>::quiet_NaN();
            return d;
        }
        auto jac = forces.jacobians(when, st, params);
        if (!jac) {
            failed = true;
            fail_err = passed_on("HARN-F-043", "force jacobians", jac.error());
            d[0] = std::numeric_limits<double>::quiet_NaN();
            return d;
        }

        d[0] = der->velocity_km_s.x;
        d[1] = der->velocity_km_s.y;
        d[2] = der->velocity_km_s.z;
        d[3] = der->acceleration_km_s2.x;
        d[4] = der->acceleration_km_s2.y;
        d[5] = der->acceleration_km_s2.z;

        for (std::size_t j = 0; j < 6; ++j) {
            for (std::size_t i = 0; i < 3; ++i) d[6 + i * 6 + j] = u[6 + (i + 3) * 6 + j];
            for (std::size_t i = 0; i < 3; ++i) {
                double acc = 0.0;
                for (std::size_t k = 0; k < 3; ++k) {
                    acc += jac->da_dr.r[i][k] * u[6 + k * 6 + j]
                         + jac->da_dv.r[i][k] * u[6 + (k + 3) * 6 + j];
                }
                d[6 + (i + 3) * 6 + j] = acc;
            }
        }

        const std::size_t s0 = 42;
        for (std::size_t f = 0; f < nf; ++f) {
            auto col_m = jac->da_dp.column(fitted_pids[f]);
            if (!col_m) {
                failed = true;
                fail_err = passed_on("HARN-F-043", "da_dp column", col_m.error());
                d[0] = std::numeric_limits<double>::quiet_NaN();
                return d;
            }
            const Vec3 b_km = odl::state_accel_km_s2_from_m_s2(*col_m);
            const double b_arr[3] = {b_km.x, b_km.y, b_km.z};
            for (std::size_t i = 0; i < 3; ++i) d[s0 + i * nf + f] = u[s0 + (i + 3) * nf + f];
            for (std::size_t i = 0; i < 3; ++i) {
                double acc = 0.0;
                for (std::size_t k = 0; k < 3; ++k) {
                    acc += jac->da_dr.r[i][k] * u[s0 + k * nf + f]
                         + jac->da_dv.r[i][k] * u[s0 + (k + 3) * nf + f];
                }
                d[s0 + (i + 3) * nf + f] = acc + b_arr[i];
            }
        }
        return d;
    };

    auto sol = odl::integrators::integrate<odl::integrators::DynVec>(
        rhs, 0.0, y0, step, tol, odl::integrators::Control{}, step);
    if (failed) return odl::err(fail_err);
    if (!sol) return odl::err(passed_on("HARN-F-043", "short_propagate_variational", sol.error()));

    state_out = odl::frames::GcrsState{
        t_start.add(odl::time::Duration::from_seconds(step)),
        Vec3{sol->y[0], sol->y[1], sol->y[2]},
        Vec3{sol->y[3], sol->y[4], sol->y[5]}};
    for (std::size_t i = 0; i < 6; ++i) {
        for (std::size_t j = 0; j < 6; ++j) {
            const double v = sol->y[6 + i * 6 + j];
            if (!std::isfinite(v)) return odl::err(refusal("HARN-F-043", "non-finite phi entry in short_propagate_variational"));
            phi_step_out[i][j] = v;
        }
    }
    sens_step_out.assign(nf, std::array<double, 6>{});
    for (std::size_t f = 0; f < nf; ++f) {
        for (std::size_t i = 0; i < 6; ++i) {
            const double v = sol->y[42 + i * nf + f];
            if (!std::isfinite(v)) return odl::err(refusal("HARN-F-043", "non-finite sensitivity entry in short_propagate_variational"));
            sens_step_out[f][i] = v;
        }
    }
    return {};
}

[[nodiscard]] odl::Result<void, HarnessError> chain_propagate(
    const dyn::ForceSet& forces,
    const dyn::ParameterSet& params,
    const dyn::ParameterRegistry& registry,
    const std::vector<dyn::ParameterId>& fitted_pids,
    double tol,
    bool with_jacobian,
    odl::frames::GcrsState& state,
    dyn::Mat6& phi,
    std::vector<std::array<double, 6>>& sens,
    const odl::time::Epoch& target) {
    double rem = target.difference(state.epoch()).to_seconds();
    while (std::abs(rem) > 1e-12) {
        const double step = (std::abs(rem) > kMaxPieceS) ? std::copysign(kMaxPieceS, rem) : rem;
        if (std::abs(step) <= kFastStepS) {
            if (!with_jacobian) {
                auto s = short_propagate_state(forces, params, state, step, tol);
                if (!s) return odl::err(s.error());
                state = *s;
            } else {
                odl::frames::GcrsState next_state = state;
                dyn::Mat6 s_phi{};
                std::vector<std::array<double, 6>> s_col;
                auto vr = short_propagate_variational(
                    forces, params, fitted_pids, state, step, tol, next_state, s_phi, s_col);
                if (!vr) return odl::err(vr.error());
                state = next_state;
                dyn::Mat6 nphi{};
                for (std::size_t i = 0; i < 6; ++i) {
                    for (std::size_t j = 0; j < 6; ++j) {
                        double a = 0.0;
                        for (std::size_t l = 0; l < 6; ++l) a += s_phi[i][l] * phi[l][j];
                        nphi[i][j] = a;
                    }
                }
                phi = nphi;
                for (std::size_t f = 0; f < fitted_pids.size(); ++f) {
                    std::array<double, 6> next{};
                    for (std::size_t i = 0; i < 6; ++i) {
                        double a = s_col[f][i];
                        for (std::size_t l = 0; l < 6; ++l) a += s_phi[i][l] * sens[f][l];
                        next[i] = a;
                    }
                    sens[f] = next;
                }
            }
        } else {
            if (!with_jacobian) {
                auto s = dyn::propagate(forces, params, state, step, tol);
                if (!s) return odl::err(passed_on("HARN-F-043", "propagate", s.error()));
                state = *s;
            } else {
                auto s = dyn::propagate_with_sensitivities(forces, params, registry, state, step, tol);
                if (!s) return odl::err(passed_on("HARN-F-043", "propagate_with_sensitivities", s.error()));
                state = s->state;
                dyn::Mat6 nphi{};
                for (std::size_t i = 0; i < 6; ++i) {
                    for (std::size_t j = 0; j < 6; ++j) {
                        double a = 0.0;
                        for (std::size_t l = 0; l < 6; ++l) a += s->phi[i][l] * phi[l][j];
                        nphi[i][j] = a;
                    }
                }
                phi = nphi;
                for (std::size_t f = 0; f < fitted_pids.size(); ++f) {
                    auto col = s->column(registry, fitted_pids[f]);
                    if (!col) return odl::err(passed_on("HARN-F-043", "sensitivity column", col.error()));
                    std::array<double, 6> next{};
                    for (std::size_t i = 0; i < 6; ++i) {
                        double a = (*col)[i];
                        for (std::size_t l = 0; l < 6; ++l) a += s->phi[i][l] * sens[f][l];
                        next[i] = a;
                    }
                    sens[f] = next;
                }
            }
        }
        rem = target.difference(state.epoch()).to_seconds();
    }
    return {};
}

class LocalEmissionTrajectory final : public odl::measmod::Trajectory {
public:
    LocalEmissionTrajectory(const dyn::ForceSet& forces, const dyn::ParameterSet& params,
                            const odl::frames::GcrsState& anchor, double tol)
        : forces_(forces), params_(params), anchor_(anchor), tol_(tol) {}

    [[nodiscard]] odl::Result<odl::frames::GcrsState, odl::measmod::MeasError>
    state_at(const odl::time::Epoch& when) const override {
        const double dt = when.difference(anchor_.epoch()).to_seconds();
        if (std::abs(dt) <= 1e-12) return anchor_;
        if (std::abs(dt) <= kLightTimeTaylorS) {
            if (!anchor_accel_km_s2_.has_value()) {
                auto der = forces_.derivative(anchor_.epoch(), anchor_, params_);
                if (!der) return odl::err(odl::measmod::MeasError{der.error().id, der.error().message});
                anchor_accel_km_s2_ = der->acceleration_km_s2;
            }
            const Vec3 a0 = *anchor_accel_km_s2_;
            const Vec3 pos = anchor_.position() + anchor_.velocity() * dt + a0 * (0.5 * dt * dt);
            const Vec3 vel = anchor_.velocity() + a0 * dt;
            return odl::frames::GcrsState{when, pos, vel};
        }
        if (std::abs(dt) > 0.5) {
            return odl::err(odl::measmod::MeasError{
                "HARN-F-043", "LocalEmissionTrajectory: dt exceeds 0.5 s (" + std::to_string(dt) + ")"});
        }
        auto s = short_propagate_state(forces_, params_, anchor_, dt, tol_);
        if (!s) return odl::err(odl::measmod::MeasError{s.error().id, s.error().message});
        return *s;
    }

private:
    const dyn::ForceSet& forces_;
    const dyn::ParameterSet& params_;
    const odl::frames::GcrsState& anchor_;
    double tol_;
    mutable std::optional<Vec3> anchor_accel_km_s2_;
};

/// Exact Jacobi symmetric eigendecomposition on D^{-1/2} N D^{-1/2}, returning lambda_max / lambda_min.
[[nodiscard]] double scaled_condition_jacobi(const std::vector<double>& normal_matrix, std::size_t n) noexcept {
    if (n == 0 || normal_matrix.size() != n * n) return std::numeric_limits<double>::infinity();
    std::vector<double> inv_sqrt(n, 0.0);
    for (std::size_t i = 0; i < n; ++i) {
        const double diag = normal_matrix[i * n + i];
        if (!(diag > 0.0) || !std::isfinite(diag)) return std::numeric_limits<double>::infinity();
        inv_sqrt[i] = 1.0 / std::sqrt(diag);
    }
    std::vector<double> a(n * n, 0.0);
    for (std::size_t i = 0; i < n; ++i) {
        a[i * n + i] = 1.0;
        for (std::size_t j = i + 1; j < n; ++j) {
            const double avg = 0.5 * (normal_matrix[i * n + j] + normal_matrix[j * n + i]);
            const double val = avg * inv_sqrt[i] * inv_sqrt[j];
            if (!std::isfinite(val)) return std::numeric_limits<double>::infinity();
            a[i * n + j] = val;
            a[j * n + i] = val;
        }
    }

    constexpr std::size_t kMaxSweeps = 120;
    for (std::size_t sweep = 0; sweep < kMaxSweeps; ++sweep) {
        double max_off = 0.0;
        std::size_t p = 0;
        std::size_t q = 0;
        for (std::size_t i = 0; i < n; ++i) {
            for (std::size_t j = i + 1; j < n; ++j) {
                const double mag = std::abs(a[i * n + j]);
                if (mag > max_off) {
                    max_off = mag;
                    p = i;
                    q = j;
                }
            }
        }
        if (max_off <= 1e-15) break;

        const double apq = a[p * n + q];
        const double tau = (a[q * n + q] - a[p * n + p]) / (2.0 * apq);
        const double t = (tau >= 0.0) ? (1.0 / (tau + std::sqrt(1.0 + tau * tau)))
                                      : (-1.0 / (-tau + std::sqrt(1.0 + tau * tau)));
        const double c = 1.0 / std::sqrt(1.0 + t * t);
        const double s = t * c;

        const double app = a[p * n + p];
        const double aqq = a[q * n + q];
        a[p * n + p] = app - t * apq;
        a[q * n + q] = aqq + t * apq;
        a[p * n + q] = 0.0;
        a[q * n + p] = 0.0;

        for (std::size_t k = 0; k < n; ++k) {
            if (k == p || k == q) continue;
            const double akp = a[k * n + p];
            const double akq = a[k * n + q];
            a[k * n + p] = c * akp - s * akq;
            a[p * n + k] = a[k * n + p];
            a[k * n + q] = s * akp + c * akq;
            a[q * n + k] = a[k * n + q];
        }
    }

    double lam_min = a[0];
    double lam_max = a[0];
    for (std::size_t i = 1; i < n; ++i) {
        const double ev = a[i * n + i];
        if (ev < lam_min) lam_min = ev;
        if (ev > lam_max) lam_max = ev;
    }
    if (!(lam_min > 0.0) || !std::isfinite(lam_min) || !std::isfinite(lam_max)) {
        return std::numeric_limits<double>::infinity();
    }
    return lam_max / lam_min;
}

[[nodiscard]] const char* reduction_label(odl::measmod::AngleReduction red) noexcept {
    switch (red) {
        case odl::measmod::AngleReduction::Astrometric: return "astrometric";
        case odl::measmod::AngleReduction::Geometric: return "geometric";
        case odl::measmod::AngleReduction::ApparentRefracted: return "apparent-refracted";
    }
    return "unknown";
}

}  // namespace

struct OpticalWorld::Impl {
    std::optional<odl::time::LeapTable> leaps;
    std::optional<odl::eph::Ephemeris> ephemeris;
    std::optional<odl::thirdbody::GravitationalParameters> gm;
    std::optional<odl::gravity::GravityModel> model;
    std::optional<odl::eop::EopSeries> c04;
    std::optional<odl::tides::OceanTide> fes;
    std::optional<odl::atmosphere::SpaceWeatherTable> sw_table;
};

OpticalWorld::OpticalWorld() : impl_(std::make_unique<Impl>()) {}
OpticalWorld::~OpticalWorld() = default;

const odl::time::LeapTable& OpticalWorld::leaps() const noexcept {
    return *impl_->leaps;
}

odl::Result<std::unique_ptr<OpticalWorld>, HarnessError> OpticalWorld::load(const OpticalWorldPaths& p) {
    std::unique_ptr<OpticalWorld> w(new OpticalWorld());
    Impl& m = *w->impl_;

    auto leap_text = slurp_file(p.leap_seconds);
    if (!leap_text) return odl::err(leap_text.error());
    auto leaps = odl::time::LeapTable::parse(*leap_text, odl::time::LeapProvenance{"IERS Leap_Second.dat", "", ""});
    if (!leaps) return odl::err(passed_on("HARN-F-040", "leap seconds", leaps.error()));
    m.leaps = std::move(*leaps);

    auto eph = odl::eph::Ephemeris::open({p.de440s}, {});
    if (!eph) return odl::err(passed_on("HARN-F-040", "ephemeris", eph.error()));
    m.ephemeris = std::move(*eph);

    auto gm = odl::thirdbody::GravitationalParameters::load(p.gm, p.cache_root);
    if (!gm) return odl::err(passed_on("HARN-F-040", "gravitational parameters", gm.error()));
    m.gm = std::move(*gm);

    auto model = odl::gravity::GravityModel::load(p.egm2008, p.cache_root, odl::gravity::ScalingParameters::egm2008_tt_compatible());
    if (!model) return odl::err(passed_on("HARN-F-040", "EGM2008", model.error()));
    m.model = std::move(*model);

    auto c04_text = slurp_file(p.c04);
    if (!c04_text) return odl::err(c04_text.error());
    auto c04 = odl::eop::EopSeries::load_c04(*c04_text, odl::eop::EopProvenance{"eop-c04-20", "", "", ""}, *m.leaps);
    if (!c04) return odl::err(passed_on("HARN-F-040", "C04", c04.error()));
    m.c04 = std::move(*c04);

    auto fes = odl::tides::OceanTide::load(p.fes2004, p.cache_root);
    if (!fes) return odl::err(passed_on("HARN-F-040", "FES2004", fes.error()));
    m.fes = std::move(*fes);

    auto gfz_text = slurp_file(p.gfz);
    if (!gfz_text) return odl::err(gfz_text.error());
    const std::vector<std::string> declared_cols{
        "YYYY", "MM", "DD", "Kp1", "Kp2", "Kp3", "Kp4", "Kp5", "Kp6", "Kp7", "Kp8",
        "ap1", "ap2", "ap3", "ap4", "ap5", "ap6", "ap7", "ap8", "Ap", "F10.7obs", "F10.7adj", "D"};
    auto sw = odl::atmosphere::SpaceWeatherTable::load(*gfz_text, "gfz-kp-ap-f107", p.gfz_sha256, declared_cols);
    if (!sw) return odl::err(passed_on("HARN-F-040", "GFZ SpaceWeather", sw.error()));

    auto drao_text = slurp_file(p.drao);
    if (!drao_text) return odl::err(drao_text.error());
    auto ver = sw->verify_against_issuer(*drao_text);
    if (!ver) return odl::err(passed_on("HARN-F-040", "DRAO verification", ver.error()));
    m.sw_table = std::move(*sw);

    return w;
}

odl::Vec3 geodetic_to_itrs_wgs84_m(const odl::measmod::Geodetic& g) noexcept {
    constexpr double kA = 6378137.0;
    constexpr double kInvF = 298.257223563;
    constexpr double kF = 1.0 / kInvF;
    constexpr double kE2 = kF * (2.0 - kF);
    const double s = std::sin(g.latitude_rad);
    const double c = std::cos(g.latitude_rad);
    const double n = kA / std::sqrt(1.0 - kE2 * s * s);
    const double r_xy = (n + g.height_m) * c;
    return odl::Vec3{
        r_xy * std::cos(g.longitude_rad),
        r_xy * std::sin(g.longitude_rad),
        (n * (1.0 - kE2) + g.height_m) * s};
}

odl::Result<odl::measmod::OpticalRegistry, HarnessError> make_leiden_4353_registry() {
    odl::measmod::OpticalRegistry reg;
    const std::string citation =
        "Dr. Marco Langbroek, SatTrackCam Leiden, SeeSat-L 2024-08-29 "
        "(https://www.satobs.org/seesat/Aug-2024/0175.html, "
        "sha256 2a950db84a5f784edf89ea457d23320ca53de27e32cb168233017235757a9676)";
    auto ar = reg.add(
        odl::measmod::OpticalStationNumber{4353},
        52.15412 * kDegToRad,
        4.49081 * kDegToRad,
        0.0,
        citation);
    if (!ar) return odl::err(passed_on("HARN-F-040", "add station 4353", ar.error()));
    return reg;
}

odl::Result<OpticalObservationSet, HarnessError> read_acs3_iod_observations(
    const OpticalWorld& world,
    std::string_view iod_text,
    const odl::measmod::OpticalRegistry& sites,
    odl::measmod::AngleReduction reduction,
    std::string_view designation_prefix) {
    const auto& leaps = *world.impl().leaps;
    OpticalObservationSet out;

    std::size_t pos = 0;
    while (pos < iod_text.size()) {
        std::size_t end = iod_text.find('\n', pos);
        if (end == std::string_view::npos) end = iod_text.size();
        std::string_view line = iod_text.substr(pos, end - pos);
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        pos = (end < iod_text.size()) ? end + 1 : end;

        if (line.empty()) continue;
        if (!designation_prefix.empty() && line.rfind(designation_prefix, 0) != 0) continue;

        ++out.matching_lines;
        auto iod = odl::io::read_iod(line);
        if (!iod) return odl::err(passed_on("HARN-F-041", "read_iod", iod.error()));
        auto rt_str = odl::io::write_iod(*iod);
        if (!rt_str) return odl::err(passed_on("HARN-F-041", "write_iod", rt_str.error()));
        auto rt = odl::io::read_iod(*rt_str);
        if (!rt || !(*rt == *iod)) {
            return odl::err(refusal("HARN-F-041", "IOD write/read round-trip mismatch on line " + std::string(line)));
        }

        auto angle = odl::measmod::angle_observation(
            *iod, sites, reduction, std::nullopt, std::nullopt, leaps);
        if (!angle) return odl::err(angle.error());

        auto t_unc = odl::io::decode_iod_time_uncertainty(*iod);
        if (!t_unc) return odl::err(passed_on("HARN-F-041", "time uncertainty", t_unc.error()));
        auto p_unc = odl::io::decode_iod_position_uncertainty(*iod);
        if (!p_unc) return odl::err(passed_on("HARN-F-041", "position uncertainty", p_unc.error()));

        out.observations.push_back(OpticalObservationRecord{
            std::move(*angle),
            std::move(*iod),
            *t_unc,
            *p_unc,
            iod->visual_magnitude});
    }

    if (out.observations.empty()) {
        return odl::err(refusal("HARN-F-041", "no matching IOD observations found"));
    }

    std::sort(out.observations.begin(), out.observations.end(),
              [](const OpticalObservationRecord& a, const OpticalObservationRecord& b) {
                  return a.angle.epoch.difference(b.angle.epoch).to_seconds() < 0.0;
              });

    for (std::size_t i = 1; i < out.observations.size(); ++i) {
        const double dt = out.observations[i].angle.epoch.difference(out.observations[i - 1].angle.epoch).to_seconds();
        if (!(dt > 0.0)) {
            return odl::err(refusal("HARN-F-041", "non-increasing observation epoch at index " + std::to_string(i)));
        }
    }
    return out;
}

odl::Result<std::array<double, 6>, HarnessError> horizons_seed_state(
    const OpticalWorld& world,
    std::string_view horizons_text,
    const odl::time::Epoch& t0) {
    const auto& leaps = *world.impl().leaps;
    auto eph = odl::io::read_horizons(horizons_text);
    if (!eph) return odl::err(passed_on("HARN-F-042", "read_horizons", eph.error()));
    if (eph->states.empty()) {
        return odl::err(refusal("HARN-F-042", "empty Horizons ephemeris table"));
    }

    for (const auto& rec : eph->states) {
        auto ts = odl::io::to_time_scale(rec.time_system);
        if (!ts) return odl::err(passed_on("HARN-F-042", "horizons time system", ts.error()));
        auto ep = odl::time::Epoch::from_calendar(*ts, rec.epoch, leaps);
        if (!ep) return odl::err(passed_on("HARN-F-042", "horizons epoch", ep.error()));
        if (std::abs(ep->difference(t0).to_seconds()) <= 1e-6) {
            const Vec3 r_m = odl::metres_from_km(rec.position_km);
            const Vec3 v_m = odl::metres_from_km(rec.velocity_km_s);
            return std::array<double, 6>{r_m.x, r_m.y, r_m.z, v_m.x, v_m.y, v_m.z};
        }
    }
    return odl::err(refusal("HARN-F-042", "Horizons seed epoch t0 not found within 1e-6 s"));
}

namespace {

[[nodiscard]] odl::Result<std::unique_ptr<OpticalBundle>, HarnessError> build_optical_bundle(
    const OpticalWorld& world,
    const OpticalFitOptions& opt) {
    const auto& w = world.impl();
    if (opt.fixed_cd < 0.0 || !std::isfinite(opt.fixed_cd)) {
        return odl::err(refusal("HARN-F-043", "fixed_cd must be finite and non-negative"));
    }
    if (!(opt.area_m2 > 0.0) || !std::isfinite(opt.area_m2) ||
        !(opt.mass_kg > 0.0) || !std::isfinite(opt.mass_kg)) {
        return odl::err(refusal("HARN-F-043", "area_m2 and mass_kg must be finite and positive"));
    }

    auto b = std::make_unique<OpticalBundle>();
    b->has_drag = (opt.fixed_cd > 0.0);
    if (b->has_drag) {
        b->cd_pid = b->registry.declare({dyn::ParameterKind::drag_coefficient, "1", "c_d", "satellite"});
    }
    b->srp_pid = b->registry.declare({dyn::ParameterKind::srp_scale, "1", "srp_scale", "satellite"});
    if (opt.model == OpticalModelKind::State6Srp) {
        b->fitted_pids.push_back(*b->srp_pid);
    }

    b->set = std::make_unique<dyn::ForceSet>(b->registry);
    const auto eo = odl::forcemodel::EarthOrientation::from_series(*w.c04, odl::eop::EopPolicy{}, *w.leaps);

    auto dg = odl::gravity::Degree::of(opt.gravity_degree);
    auto og = odl::gravity::Order::of(opt.gravity_degree);
    if (!dg || !og) return odl::err(refusal("HARN-F-043", "invalid gravity degree"));
    odl::forcemodel::GravityOptions go;
    go.extrapolate_secular = true;
    auto gr = b->set->add(std::make_shared<MemoizedForce>(
        std::make_shared<odl::forcemodel::Gravity>(*w.model, eo, *dg, *og, go)));
    if (!gr) return odl::err(passed_on("HARN-F-043", "Gravity", gr.error()));

    auto tb = odl::forcemodel::third_bodies({odl::eph::Body::Sun, odl::eph::Body::Moon}, *w.ephemeris, *w.gm, *w.leaps);
    if (!tb) return odl::err(passed_on("HARN-F-043", "third bodies", tb.error()));
    for (auto& f : *tb) {
        auto ar = b->set->add(std::make_shared<MemoizedForce>(f));
        if (!ar) return odl::err(passed_on("HARN-F-043", "third body", ar.error()));
    }

    odl::forcemodel::TidesOptions to;
    to.ocean = &*w.fes;
    to.ocean_degree = opt.ocean_tide_degree;
    to.extrapolate_secular = true;
    auto tr = b->set->add(std::make_shared<MemoizedForce>(
        std::make_shared<odl::forcemodel::Tides>(*w.model, eo, *w.ephemeris, *w.leaps, to)));
    if (!tr) return odl::err(passed_on("HARN-F-043", "Tides", tr.error()));

    for (auto term : {odl::relativity::Term::Schwarzschild, odl::relativity::Term::LenseThirring, odl::relativity::Term::DeSitter}) {
        auto rr = b->set->add(std::make_shared<MemoizedForce>(
            std::make_shared<odl::forcemodel::Relativity>(
                term, *w.ephemeris, *w.leaps, odl::relativity::PpnParameters::general_relativity())));
        if (!rr) return odl::err(passed_on("HARN-F-043", "Relativity", rr.error()));
    }

    auto area = odl::macromodel::cited(opt.area_m2, "ACS3 12U CubeSat bus cross-section (pre-deployment)");
    auto ab = odl::macromodel::cited(1.0, "cannonball C_R,cb = 1.0");
    auto sp = odl::macromodel::cited(0.0, "cannonball absorber");
    auto df = odl::macromodel::cited(0.0, "cannonball absorber");
    auto mass = odl::macromodel::cited(opt.mass_kg, "ACS3 spacecraft mass");
    auto com = odl::macromodel::cited(Vec3{0.0, 0.0, 0.0}, "cannonball CoM");
    if (!area || !ab || !sp || !df || !mass || !com) {
        return odl::err(refusal("HARN-F-043", "invalid cannonball macromodel parameter"));
    }
    odl::macromodel::MacromodelBuilder mb;
    mb.add_surface(odl::macromodel::SphericalSurface{*area, *ab, *sp, *df, std::nullopt});
    mb.set_mass(*mass).set_centre_of_mass(*com);
    auto mm = std::move(mb).build();
    if (!mm) return odl::err(passed_on("HARN-F-043", "MacromodelBuilder", mm.error()));

    auto srp = std::make_shared<odl::srp::Srp>(*mm, *w.ephemeris, *w.leaps);
    auto scaled = odl::forcemodel::ScaledForce::create(srp, *b->srp_pid, b->registry);
    if (!scaled) return odl::err(passed_on("HARN-F-043", "ScaledForce", scaled.error()));
    auto sr = b->set->add(std::make_shared<MemoizedForce>(*scaled));
    if (!sr) return odl::err(passed_on("HARN-F-043", "ScaledForce add", sr.error()));

    if (b->has_drag) {
        auto dr = b->set->add(std::make_shared<MemoizedForce>(
            std::make_shared<TimeVaryingDrag>(
                *b->cd_pid, opt.area_m2, opt.mass_kg, *w.sw_table, eo, true)));
        if (!dr) return odl::err(passed_on("HARN-F-043", "TimeVaryingDrag", dr.error()));
    }
    return b;
}

[[nodiscard]] odl::Result<OpticalModelEvaluation, HarnessError> evaluate_with_bundle(
    const OpticalWorld::Impl& w,
    const OpticalBundle& b,
    const OpticalObservationSet& obs,
    const odl::time::Epoch& t0,
    const std::vector<double>& theta,
    const OpticalFitOptions& opt,
    bool with_jacobian) {
    const std::size_t n_obs = obs.observations.size();
    const std::size_t nf = b.fitted_pids.size();
    const std::size_t np = 6 + nf;
    if (theta.size() != np) {
        return odl::err(refusal("HARN-F-043", "parameter vector size mismatch"));
    }
    for (double v : theta) {
        if (!std::isfinite(v)) {
            return odl::err(refusal("HARN-F-043", "non-finite parameter in trial state"));
        }
    }
    const double r_norm_m = std::sqrt(theta[0] * theta[0] + theta[1] * theta[1] + theta[2] * theta[2]);
    const double v_norm_m_s = std::sqrt(theta[3] * theta[3] + theta[4] * theta[4] + theta[5] * theta[5]);
    if (r_norm_m < 6.45e6 || r_norm_m > 1.0e9 || v_norm_m_s > 1.0e6) {
        return odl::err(refusal("HARN-F-043", "trial state outside physical Earth-orbit domain"));
    }

    dyn::ParameterSet params{b.registry};
    if (b.has_drag) {
        auto ok = params.set(*b.cd_pid, opt.fixed_cd);
        if (!ok) return odl::err(passed_on("HARN-F-043", "set fixed_cd", ok.error()));
    }
    const double srp_val = (opt.model == OpticalModelKind::State6Srp) ? theta[6] : opt.start_srp_scale;
    auto ok_srp = params.set(*b.srp_pid, srp_val);
    if (!ok_srp) return odl::err(passed_on("HARN-F-043", "set srp_scale", ok_srp.error()));

    const odl::frames::GcrsState st0{
        t0, odl::km_from_metres(Vec3{theta[0], theta[1], theta[2]}),
        odl::km_from_metres(Vec3{theta[3], theta[4], theta[5]})};

    struct DenseGridNode {
        double s = 0.0;
        odl::frames::GcrsState state;
        Vec3 accel_km_s2;
        dyn::Mat6 phi{};
        dyn::Mat6 dphi{};
        std::vector<std::array<double, 6>> sens;
        std::vector<std::array<double, 6>> dsens;
    };

    auto compose_var = [&](const dyn::Mat6& s_phi,
                           const std::vector<std::array<double, 6>>& s_col,
                           dyn::Mat6& phi,
                           std::vector<std::array<double, 6>>& sens) {
        dyn::Mat6 nphi{};
        for (std::size_t i = 0; i < 6; ++i) {
            for (std::size_t j = 0; j < 6; ++j) {
                double a = 0.0;
                for (std::size_t l = 0; l < 6; ++l) a += s_phi[i][l] * phi[l][j];
                nphi[i][j] = a;
            }
        }
        phi = nphi;
        for (std::size_t f = 0; f < nf; ++f) {
            std::array<double, 6> next{};
            for (std::size_t i = 0; i < 6; ++i) {
                double a = s_col[f][i];
                for (std::size_t l = 0; l < 6; ++l) a += s_phi[i][l] * sens[f][l];
                next[i] = a;
            }
            sens[f] = next;
        }
    };

    auto fill_node_derivatives = [&](DenseGridNode& node) -> odl::Result<void, HarnessError> {
        auto der = b.set->derivative(node.state.epoch(), node.state, params);
        if (!der) return odl::err(passed_on("HARN-F-043", "grid node derivative", der.error()));
        node.accel_km_s2 = der->acceleration_km_s2;
        if (!with_jacobian) return {};

        auto jac = b.set->jacobians(node.state.epoch(), node.state, params);
        if (!jac) return odl::err(passed_on("HARN-F-043", "grid node jacobians", jac.error()));
        double a_mat[6][6]{};
        for (std::size_t i = 0; i < 3; ++i) a_mat[i][i + 3] = 1.0;
        for (std::size_t i = 0; i < 3; ++i) {
            for (std::size_t c = 0; c < 3; ++c) {
                a_mat[i + 3][c] = jac->da_dr.r[i][c];
                a_mat[i + 3][c + 3] = jac->da_dv.r[i][c];
            }
        }
        for (std::size_t i = 0; i < 6; ++i) {
            for (std::size_t j = 0; j < 6; ++j) {
                double acc = 0.0;
                for (std::size_t l = 0; l < 6; ++l) acc += a_mat[i][l] * node.phi[l][j];
                node.dphi[i][j] = acc;
            }
        }
        node.dsens.assign(nf, std::array<double, 6>{});
        for (std::size_t f = 0; f < nf; ++f) {
            auto col_m = jac->da_dp.column(b.fitted_pids[f]);
            if (!col_m) return odl::err(passed_on("HARN-F-043", "grid da_dp column", col_m.error()));
            const Vec3 b_km = odl::state_accel_km_s2_from_m_s2(*col_m);
            const double b_vec[6] = {0.0, 0.0, 0.0, b_km.x, b_km.y, b_km.z};
            for (std::size_t i = 0; i < 6; ++i) {
                double acc = b_vec[i];
                for (std::size_t l = 0; l < 6; ++l) acc += a_mat[i][l] * node.sens[f][l];
                node.dsens[f][i] = acc;
            }
        }
        return {};
    };

    class DenseHermiteTrajectory final : public odl::measmod::Trajectory {
    public:
        DenseHermiteTrajectory(const odl::time::Epoch& t0_in, const std::vector<DenseGridNode>& nodes_in)
            : t0_(t0_in), nodes_(nodes_in) {}

        [[nodiscard]] odl::Result<std::size_t, HarnessError> locate_cell(double s_req) const {
            if (nodes_.size() < 2) {
                return odl::err(refusal("HARN-F-043", "DenseHermiteTrajectory requires >= 2 nodes"));
            }
            if (s_req < nodes_.front().s - 1e-9 || s_req > nodes_.back().s + 1e-9) {
                return odl::err(refusal("HARN-F-043", "DenseHermiteTrajectory epoch outside grid"));
            }
            auto it = std::upper_bound(
                nodes_.begin(), nodes_.end(), s_req,
                [](double val, const DenseGridNode& nd) { return val < nd.s; });
            std::size_t m = (it == nodes_.begin())
                                ? 0
                                : static_cast<std::size_t>(std::distance(nodes_.begin(), it) - 1);
            if (m + 1 >= nodes_.size()) m = nodes_.size() - 2;
            return m;
        }

        [[nodiscard]] odl::Result<odl::frames::GcrsState, odl::measmod::MeasError>
        state_at(const odl::time::Epoch& when) const override {
            const double s_req = when.difference(t0_).to_seconds();
            auto cell = locate_cell(s_req);
            if (!cell) return odl::err(odl::measmod::MeasError{cell.error().id, cell.error().message});
            const auto& n0 = nodes_[*cell];
            const auto& n1 = nodes_[*cell + 1];
            const double h = n1.s - n0.s;
            const double u = std::clamp((s_req - n0.s) / h, 0.0, 1.0);

            const auto eval_axis = [h, u](double r0, double v0, double a0,
                                          double r1, double v1, double a1) -> std::pair<double, double> {
                const double c0 = r0;
                const double c1 = h * v0;
                const double c2 = 0.5 * h * h * a0;
                const double d0 = r1 - c0 - c1 - c2;
                const double d1 = h * v1 - c1 - 2.0 * c2;
                const double d2 = h * h * a1 - 2.0 * c2;
                const double c3 = 10.0 * d0 - 4.0 * d1 + 0.5 * d2;
                const double c4 = -15.0 * d0 + 7.0 * d1 - d2;
                const double c5 = 6.0 * d0 - 3.0 * d1 + 0.5 * d2;
                const double r = c0 + u * (c1 + u * (c2 + u * (c3 + u * (c4 + u * c5))));
                const double v = (c1 + u * (2.0 * c2 + u * (3.0 * c3 + u * (4.0 * c4 + u * 5.0 * c5)))) / h;
                return {r, v};
            };

            const auto [rx, vx] = eval_axis(n0.state.position().x, n0.state.velocity().x, n0.accel_km_s2.x,
                                            n1.state.position().x, n1.state.velocity().x, n1.accel_km_s2.x);
            const auto [ry, vy] = eval_axis(n0.state.position().y, n0.state.velocity().y, n0.accel_km_s2.y,
                                            n1.state.position().y, n1.state.velocity().y, n1.accel_km_s2.y);
            const auto [rz, vz] = eval_axis(n0.state.position().z, n0.state.velocity().z, n0.accel_km_s2.z,
                                            n1.state.position().z, n1.state.velocity().z, n1.accel_km_s2.z);
            return odl::frames::GcrsState{when, Vec3{rx, ry, rz}, Vec3{vx, vy, vz}};
        }

        [[nodiscard]] odl::Result<void, HarnessError> eval_variational(
            const odl::time::Epoch& when,
            dyn::Mat6& phi_out,
            std::vector<std::array<double, 6>>& sens_out) const {
            const double s_req = when.difference(t0_).to_seconds();
            auto cell = locate_cell(s_req);
            if (!cell) return odl::err(cell.error());
            const auto& n0 = nodes_[*cell];
            const auto& n1 = nodes_[*cell + 1];
            const double h = n1.s - n0.s;
            const double u = std::clamp((s_req - n0.s) / h, 0.0, 1.0);
            const double om_u = 1.0 - u;
            const double h00 = (1.0 + 2.0 * u) * om_u * om_u;
            const double h10 = u * om_u * om_u;
            const double h01 = u * u * (3.0 - 2.0 * u);
            const double h11 = u * u * (u - 1.0);

            for (std::size_t i = 0; i < 6; ++i) {
                for (std::size_t j = 0; j < 6; ++j) {
                    phi_out[i][j] = h00 * n0.phi[i][j] + h10 * h * n0.dphi[i][j] +
                                    h01 * n1.phi[i][j] + h11 * h * n1.dphi[i][j];
                }
            }
            const std::size_t nf_local = n0.sens.size();
            sens_out.assign(nf_local, std::array<double, 6>{});
            for (std::size_t f = 0; f < nf_local; ++f) {
                for (std::size_t i = 0; i < 6; ++i) {
                    sens_out[f][i] = h00 * n0.sens[f][i] + h10 * h * n0.dsens[f][i] +
                                     h01 * n1.sens[f][i] + h11 * h * n1.dsens[f][i];
                }
            }
            return {};
        }

    private:
        const odl::time::Epoch& t0_;
        const std::vector<DenseGridNode>& nodes_;
    };

    const double t_first = obs.observations.front().angle.epoch.difference(t0).to_seconds();
    const double t_last = obs.observations.back().angle.epoch.difference(t0).to_seconds();
    const double s_lo = std::min(0.0, t_first) - kDensePassPadS;
    const double s_hi = std::max(0.0, t_last) + kDensePassPadS;
    const bool use_dense = (n_obs > 1) && ((s_hi - s_lo) <= kDensePassMaxSpanS);

    std::vector<DenseGridNode> nodes;
    std::vector<odl::frames::GcrsState> states;
    std::vector<dyn::Mat6> phis;
    std::vector<std::vector<std::array<double, 6>>> senses;

    if (use_dense) {
        DenseGridNode node0{0.0, st0, Vec3{}, dyn::identity6(), dyn::Mat6{},
                            std::vector<std::array<double, 6>>(nf, std::array<double, 6>{}), {}};
        auto d0_res = fill_node_derivatives(node0);
        if (!d0_res) return odl::err(d0_res.error());

        std::vector<DenseGridNode> back_nodes;
        {
            double cur_s = 0.0;
            odl::frames::GcrsState st = st0;
            dyn::Mat6 phi = dyn::identity6();
            std::vector<std::array<double, 6>> sens(nf, std::array<double, 6>{});
            while (cur_s > s_lo + 1e-12) {
                const double step = -std::min(kDenseGridStepS, cur_s - s_lo);
                if (!with_jacobian) {
                    auto sr = short_propagate_state(*b.set, params, st, step, opt.integrator_tolerance);
                    if (!sr) return odl::err(sr.error());
                    st = *sr;
                } else {
                    odl::frames::GcrsState next_st = st;
                    dyn::Mat6 s_phi{};
                    std::vector<std::array<double, 6>> s_col;
                    auto vr = short_propagate_variational(
                        *b.set, params, b.fitted_pids, st, step, opt.integrator_tolerance, next_st, s_phi, s_col);
                    if (!vr) return odl::err(vr.error());
                    st = next_st;
                    compose_var(s_phi, s_col, phi, sens);
                }
                cur_s += step;
                DenseGridNode nd{cur_s, st, Vec3{}, phi, dyn::Mat6{}, sens, {}};
                auto dr = fill_node_derivatives(nd);
                if (!dr) return odl::err(dr.error());
                back_nodes.push_back(std::move(nd));
            }
        }
        std::reverse(back_nodes.begin(), back_nodes.end());
        nodes = std::move(back_nodes);
        nodes.push_back(node0);

        {
            double cur_s = 0.0;
            odl::frames::GcrsState st = st0;
            dyn::Mat6 phi = dyn::identity6();
            std::vector<std::array<double, 6>> sens(nf, std::array<double, 6>{});
            while (cur_s < s_hi - 1e-12) {
                const double step = std::min(kDenseGridStepS, s_hi - cur_s);
                if (!with_jacobian) {
                    auto sr = short_propagate_state(*b.set, params, st, step, opt.integrator_tolerance);
                    if (!sr) return odl::err(sr.error());
                    st = *sr;
                } else {
                    odl::frames::GcrsState next_st = st;
                    dyn::Mat6 s_phi{};
                    std::vector<std::array<double, 6>> s_col;
                    auto vr = short_propagate_variational(
                        *b.set, params, b.fitted_pids, st, step, opt.integrator_tolerance, next_st, s_phi, s_col);
                    if (!vr) return odl::err(vr.error());
                    st = next_st;
                    compose_var(s_phi, s_col, phi, sens);
                }
                cur_s += step;
                DenseGridNode nd{cur_s, st, Vec3{}, phi, dyn::Mat6{}, sens, {}};
                auto dr = fill_node_derivatives(nd);
                if (!dr) return odl::err(dr.error());
                nodes.push_back(std::move(nd));
            }
        }
    } else {
        states.assign(n_obs, st0);
        phis.assign(n_obs, dyn::identity6());
        senses.assign(n_obs, std::vector<std::array<double, 6>>(nf, std::array<double, 6>{}));

        std::size_t split = 0;
        while (split < n_obs && obs.observations[split].angle.epoch.difference(t0).to_seconds() < 0.0) ++split;

        {
            odl::frames::GcrsState st = st0;
            dyn::Mat6 phi = dyn::identity6();
            std::vector<std::array<double, 6>> sens(nf, std::array<double, 6>{});
            for (std::size_t k = split; k-- > 0;) {
                auto cr = chain_propagate(*b.set, params, b.registry, b.fitted_pids,
                                          opt.integrator_tolerance, with_jacobian,
                                          st, phi, sens, obs.observations[k].angle.epoch);
                if (!cr) return odl::err(cr.error());
                states[k] = st;
                if (with_jacobian) {
                    phis[k] = phi;
                    senses[k] = sens;
                }
            }
        }

        {
            odl::frames::GcrsState st = st0;
            dyn::Mat6 phi = dyn::identity6();
            std::vector<std::array<double, 6>> sens(nf, std::array<double, 6>{});
            for (std::size_t k = split; k < n_obs; ++k) {
                auto cr = chain_propagate(*b.set, params, b.registry, b.fitted_pids,
                                          opt.integrator_tolerance, with_jacobian,
                                          st, phi, sens, obs.observations[k].angle.epoch);
                if (!cr) return odl::err(cr.error());
                states[k] = st;
                if (with_jacobian) {
                    phis[k] = phi;
                    senses[k] = sens;
                }
            }
        }
    }

    std::optional<DenseHermiteTrajectory> dense_traj;
    if (use_dense) dense_traj.emplace(t0, nodes);

    OpticalModelEvaluation ev;
    ev.residuals_rad.resize(2 * n_obs);
    ev.per_observation.reserve(n_obs);
    if (with_jacobian) ev.jacobian.assign(2 * n_obs * np, 0.0);

    const odl::measmod::EopEarthOrientation mm_eo(*w.c04, odl::eop::EopPolicy{}, *w.leaps);
    const odl::measmod::EphemerisEarthMotion mm_em(*w.ephemeris, *w.leaps);

    double ss_ra = 0.0;
    double ss_dec = 0.0;
    double ss_total = 0.0;
    double sum_aberr = 0.0;

    for (std::size_t k = 0; k < n_obs; ++k) {
        const auto& rec = obs.observations[k];
        const auto& ang = rec.angle;
        const odl::measmod::EarthFixedStation station(
            geodetic_to_itrs_wgs84_m(ang.site.location), ang.site.location, mm_eo);

        std::optional<LocalEmissionTrajectory> local_traj;
        const odl::measmod::Trajectory* traj_ptr = nullptr;
        if (use_dense) {
            traj_ptr = &*dense_traj;
        } else {
            local_traj.emplace(*b.set, params, states[k], opt.integrator_tolerance);
            traj_ptr = &*local_traj;
        }

        auto mr = odl::measmod::model_radec(ang, station, *traj_ptr, mm_em);
        if (!mr) return odl::err(passed_on("HARN-F-043", "model_radec", mr.error()));

        const double cos_b = std::cos(ang.b_rad);
        const double dr_rad = mr->residual_ra_rad() * cos_b;
        const double dd_rad = mr->residual_dec_rad();
        ev.residuals_rad[2 * k] = dr_rad;
        ev.residuals_rad[2 * k + 1] = dd_rad;

        const double dr_arcsec = dr_rad * kRadToArcsec;
        const double dd_arcsec = dd_rad * kRadToArcsec;
        const double psi_arcsec = std::hypot(dr_arcsec, dd_arcsec);
        const double aberr_arcsec = mr->applied().aberration_shift_rad * kRadToArcsec;

        ss_ra += dr_arcsec * dr_arcsec;
        ss_dec += dd_arcsec * dd_arcsec;
        ss_total += psi_arcsec * psi_arcsec;
        sum_aberr += aberr_arcsec;
        if (psi_arcsec > ev.max_psi_arcsec) ev.max_psi_arcsec = psi_arcsec;

        odl::frames::GcrsState st_e = st0;
        dyn::Mat6 phi_e{};
        std::vector<std::array<double, 6>> sens_e;
        if (use_dense) {
            auto emit_st = dense_traj->state_at(mr->emission_tt());
            if (!emit_st) return odl::err(passed_on("HARN-F-043", "dense emission state", emit_st.error()));
            st_e = *emit_st;
            if (with_jacobian) {
                auto evr = dense_traj->eval_variational(mr->emission_tt(), phi_e, sens_e);
                if (!evr) return odl::err(evr.error());
            }
        } else {
            st_e = states[k];
            phi_e = phis[k];
            sens_e = senses[k];
            const double dt_e = mr->emission_tt().difference(st_e.epoch()).to_seconds();
            if (std::abs(dt_e) <= 1e-12) {
                // st_e, phi_e, sens_e already at emission_tt
            } else if (!with_jacobian) {
                auto st_emit = local_traj->state_at(mr->emission_tt());
                if (!st_emit) return odl::err(passed_on("HARN-F-043", "emission state", st_emit.error()));
                st_e = *st_emit;
            } else if (std::abs(dt_e) <= kLightTimeTaylorS) {
                auto der = b.set->derivative(st_e.epoch(), st_e, params);
                if (!der) return odl::err(passed_on("HARN-F-043", "emission derivative", der.error()));
                auto jac = b.set->jacobians(st_e.epoch(), st_e, params);
                if (!jac) return odl::err(passed_on("HARN-F-043", "emission jacobians", jac.error()));
                const double dt2_half = 0.5 * dt_e * dt_e;
                st_e = odl::frames::GcrsState{
                    mr->emission_tt(),
                    st_e.position() + der->velocity_km_s * dt_e + der->acceleration_km_s2 * dt2_half,
                    st_e.velocity() + der->acceleration_km_s2 * dt_e};

                double a_mat[6][6]{};
                for (std::size_t i = 0; i < 3; ++i) a_mat[i][i + 3] = 1.0;
                for (std::size_t i = 0; i < 3; ++i) {
                    for (std::size_t c = 0; c < 3; ++c) {
                        a_mat[i + 3][c] = jac->da_dr.r[i][c];
                        a_mat[i + 3][c + 3] = jac->da_dv.r[i][c];
                    }
                }
                double a2_mat[6][6]{};
                double m_mat[6][6]{};
                double g_mat[6][6]{};
                for (std::size_t i = 0; i < 6; ++i) {
                    for (std::size_t j = 0; j < 6; ++j) {
                        double acc = 0.0;
                        for (std::size_t l = 0; l < 6; ++l) acc += a_mat[i][l] * a_mat[l][j];
                        a2_mat[i][j] = acc;
                        m_mat[i][j] = ((i == j) ? 1.0 : 0.0) + a_mat[i][j] * dt_e + dt2_half * a2_mat[i][j];
                        g_mat[i][j] = ((i == j) ? dt_e : 0.0) + dt2_half * a_mat[i][j];
                    }
                }

                dyn::Mat6 next_phi{};
                for (std::size_t i = 0; i < 6; ++i) {
                    for (std::size_t j = 0; j < 6; ++j) {
                        double acc = 0.0;
                        for (std::size_t l = 0; l < 6; ++l) acc += m_mat[i][l] * phi_e[l][j];
                        next_phi[i][j] = acc;
                    }
                }
                phi_e = next_phi;

                for (std::size_t f = 0; f < nf; ++f) {
                    auto col_m = jac->da_dp.column(b.fitted_pids[f]);
                    if (!col_m) return odl::err(passed_on("HARN-F-043", "emission da_dp column", col_m.error()));
                    const Vec3 b_km = odl::state_accel_km_s2_from_m_s2(*col_m);
                    const double b_vec[6] = {0.0, 0.0, 0.0, b_km.x, b_km.y, b_km.z};
                    std::array<double, 6> next_s{};
                    for (std::size_t i = 0; i < 6; ++i) {
                        double acc = 0.0;
                        for (std::size_t l = 0; l < 6; ++l) {
                            acc += m_mat[i][l] * sens_e[f][l] + g_mat[i][l] * b_vec[l];
                        }
                        next_s[i] = acc;
                    }
                    sens_e[f] = next_s;
                }
            } else {
                auto cr = chain_propagate(*b.set, params, b.registry, b.fitted_pids,
                                          opt.integrator_tolerance, with_jacobian,
                                          st_e, phi_e, sens_e, mr->emission_tt());
                if (!cr) return odl::err(cr.error());
            }
        }

        auto sun = w.ephemeris->geocentric_state(odl::eph::Body::Sun, mr->emission_tt(), *w.leaps);
        if (!sun) return odl::err(passed_on("HARN-F-043", "sun ephemeris", sun.error()));
        auto sh = odl::shadow::conical(
            odl::frames::Position<odl::frames::Frame::GCRS>{odl::metres_from_km(sun->position())},
            odl::frames::Position<odl::frames::Frame::GCRS>{odl::metres_from_km(st_e.position())});
        if (!sh) return odl::err(passed_on("HARN-F-043", "conical shadow", sh.error()));
        if (sh->fraction < ev.min_shadow_nu) ev.min_shadow_nu = sh->fraction;

        auto stn_kin = station.at(ang.epoch);
        if (!stn_kin) return odl::err(passed_on("HARN-F-043", "station kinematics", stn_kin.error()));

        const Vec3 los = odl::metres_from_km(st_e.position()) - stn_kin->position_m;
        const double los_norm = std::sqrt(los.x * los.x + los.y * los.y + los.z * los.z);
        const Vec3 u_los = (los_norm > 0.0)
                               ? Vec3{los.x / los_norm, los.y / los_norm, los.z / los_norm}
                               : Vec3{1.0, 0.0, 0.0};

        ev.per_observation.push_back(OpticalObservationResidual{
            ang.epoch,
            ang.site.number.value,
            dr_arcsec,
            dd_arcsec,
            psi_arcsec,
            aberr_arcsec,
            mr->applied().light_time_s,
            mr->applied().range_m,
            sh->fraction,
            u_los});

        if (!with_jacobian) continue;

        const auto& p_ra = mr->partials().d[0];
        const auto& p_dec = mr->partials().d[1];
        for (std::size_t j = 0; j < 6; ++j) {
            double dot_ra = 0.0;
            double dot_dec = 0.0;
            for (std::size_t i = 0; i < 6; ++i) {
                dot_ra += p_ra[i] * phi_e[i][j];
                dot_dec += p_dec[i] * phi_e[i][j];
            }
            ev.jacobian[(2 * k) * np + j] = cos_b * dot_ra;
            ev.jacobian[(2 * k + 1) * np + j] = dot_dec;
        }
        for (std::size_t f = 0; f < nf; ++f) {
            const Vec3 dr_m = odl::metres_from_km(Vec3{sens_e[f][0], sens_e[f][1], sens_e[f][2]});
            const Vec3 dv_m = odl::metres_from_km(Vec3{sens_e[f][3], sens_e[f][4], sens_e[f][5]});
            const double dot_ra = p_ra[0] * dr_m.x + p_ra[1] * dr_m.y + p_ra[2] * dr_m.z +
                                  p_ra[3] * dv_m.x + p_ra[4] * dv_m.y + p_ra[5] * dv_m.z;
            const double dot_dec = p_dec[0] * dr_m.x + p_dec[1] * dr_m.y + p_dec[2] * dr_m.z +
                                   p_dec[3] * dv_m.x + p_dec[4] * dv_m.y + p_dec[5] * dv_m.z;
            ev.jacobian[(2 * k) * np + 6 + f] = cos_b * dot_ra;
            ev.jacobian[(2 * k + 1) * np + 6 + f] = dot_dec;
        }
    }

    const double fn = static_cast<double>(n_obs);
    ev.rms_ra_cos_dec_arcsec = std::sqrt(ss_ra / fn);
    ev.rms_dec_arcsec = std::sqrt(ss_dec / fn);
    ev.rms_2d_arcsec = std::sqrt(ss_total / fn);
    ev.rms_1d_arcsec = std::sqrt(ss_total / (2.0 * fn));
    ev.mean_aberration_shift_arcsec = sum_aberr / fn;
    return ev;
}

void analyze_normal_system(
    const std::vector<std::string>& pnames,
    const OpticalModelEvaluation& ev,
    std::string& cov_status_out,
    double& cond_est_out,
    double& cond_upper_out,
    double& cond_jacobi_out,
    double& sigma_los_out,
    double& sigma_trans_out,
    double& sigma_r_out,
    double& sigma_v_out) {
    const std::size_t n_rows = ev.residuals_rad.size();
    const std::size_t np = pnames.size();
    cond_est_out = 0.0;
    cond_upper_out = 0.0;
    cond_jacobi_out = 0.0;
    sigma_los_out = 0.0;
    sigma_trans_out = 0.0;
    sigma_r_out = 0.0;
    sigma_v_out = 0.0;

    auto neq = est::NormalEquations::create(pnames);
    if (!neq) {
        cov_status_out = std::string(neq.error().id) + ": " + neq.error().message;
        return;
    }
    for (std::size_t row_idx = 0; row_idx < n_rows; ++row_idx) {
        const std::span<const double> row(ev.jacobian.data() + row_idx * np, np);
        auto ar = neq->add(row, ev.residuals_rad[row_idx], 1.0);
        if (!ar) {
            cov_status_out = std::string(ar.error().id) + ": " + ar.error().message;
            return;
        }
    }

    auto formed = neq->formed_system();
    if (formed) {
        cond_jacobi_out = scaled_condition_jacobi(formed->matrix, np);
    } else {
        cond_jacobi_out = std::numeric_limits<double>::infinity();
    }

    auto sol = neq->solve();
    if (!sol) {
        cov_status_out = "refused:" + std::string(sol.error().id);
        const double ne_cond = sol.error().condition.condition_estimate;
        cond_est_out = (ne_cond > 0.0) ? ne_cond : cond_jacobi_out;
        return;
    }

    const double ne_cond = sol->condition.condition_estimate;
    cond_upper_out = sol->condition.condition_upper;
    cond_est_out = (ne_cond > 0.0) ? ne_cond : cond_jacobi_out;
    cov_status_out = "ok";

    std::vector<std::string> force_names;
    for (std::size_t j = 6; j < np; ++j) force_names.push_back(pnames[j]);
    auto layout = est::JointParameterLayout::create(
        std::array<std::string, 6>{"x", "y", "z", "vx", "vy", "vz"}, force_names);
    if (!layout) {
        cov_status_out = "refused:" + std::string(layout.error().id);
        return;
    }
    auto jcov = est::joint_covariance(*sol, *layout);
    if (!jcov) {
        cov_status_out = "refused:" + std::string(jcov.error().id);
        return;
    }
    if (jcov->scaled.has_value()) {
        const auto& cov = *jcov->scaled;
        Vec3 u_sum{};
        for (const auto& po : ev.per_observation) {
            u_sum = u_sum + po.los_unit_gcrs;
        }
        const double u_len = std::sqrt(u_sum.x * u_sum.x + u_sum.y * u_sum.y + u_sum.z * u_sum.z);
        const Vec3 u_los = (u_len > 0.0)
                               ? Vec3{u_sum.x / u_len, u_sum.y / u_len, u_sum.z / u_len}
                               : Vec3{1.0, 0.0, 0.0};
        const double u_arr[3] = {u_los.x, u_los.y, u_los.z};
        double var_los = 0.0;
        for (std::size_t i = 0; i < 3; ++i) {
            for (std::size_t j = 0; j < 3; ++j) {
                var_los += u_arr[i] * cov[i * np + j] * u_arr[j];
            }
        }
        const double tr_rr = cov[0 * np + 0] + cov[1 * np + 1] + cov[2 * np + 2];
        const double tr_vv = cov[3 * np + 3] + cov[4 * np + 4] + cov[5 * np + 5];
        sigma_los_out = std::sqrt(std::max(0.0, var_los));
        sigma_trans_out = std::sqrt(std::max(0.0, tr_rr - var_los));
        sigma_r_out = std::sqrt(std::max(0.0, tr_rr));
        sigma_v_out = std::sqrt(std::max(0.0, tr_vv));
    }
}

}  // namespace

odl::Result<OpticalModelEvaluation, HarnessError> evaluate_optical_model(
    const OpticalWorld& world,
    const OpticalObservationSet& obs,
    const odl::time::Epoch& t0,
    const std::vector<double>& theta,
    const OpticalFitOptions& options,
    bool with_jacobian) {
    if (obs.observations.empty()) return odl::err(refusal("HARN-F-041", "empty observation set"));
    auto bundle = build_optical_bundle(world, options);
    if (!bundle) return odl::err(bundle.error());
    return evaluate_with_bundle(world.impl(), **bundle, obs, t0, theta, options, with_jacobian);
}

odl::Result<OpticalFitResult, HarnessError> fit_optical_campaign(
    const OpticalWorld& world,
    const OpticalObservationSet& obs,
    const odl::time::Epoch& t0,
    const std::array<double, 6>& start_state_m,
    const OpticalFitOptions& options) {
    if (obs.observations.empty()) return odl::err(refusal("HARN-F-041", "empty observation set"));
    if (!(options.lm_tau > 0.0) || !std::isfinite(options.lm_tau) ||
        !(options.lm_step_tolerance >= 0.0) || !std::isfinite(options.lm_step_tolerance) ||
        !(options.lm_gradient_cosine > 0.0) || !std::isfinite(options.lm_gradient_cosine)) {
        return odl::err(refusal("HARN-F-043", "invalid LM tau, step_tolerance, or gradient_cosine"));
    }

    auto bundle = build_optical_bundle(world, options);
    if (!bundle) return odl::err(bundle.error());
    const OpticalBundle& b = **bundle;
    const OpticalWorld::Impl& w = world.impl();

    std::vector<double> theta0(start_state_m.begin(), start_state_m.end());
    std::vector<std::string> pnames{"x", "y", "z", "vx", "vy", "vz"};
    if (options.model == OpticalModelKind::State6Srp) {
        theta0.push_back(options.start_srp_scale);
        pnames.push_back("srp_scale");
    }

    const std::size_t n_obs = obs.observations.size();
    const std::size_t n_rows = 2 * n_obs;
    const std::size_t np = theta0.size();

    std::optional<std::vector<double>> last_x;
    std::optional<OpticalModelEvaluation> last_ev;
    bool last_has_jac = false;
    std::optional<std::vector<double>> acc_x;
    std::optional<OpticalModelEvaluation> acc_ev;
    bool has_start_eval = false;
    std::optional<OpticalModelEvaluation> start_ev;
    double rms_2d_start = 0.0;
    double rms_1d_start = 0.0;

    auto model_fn = [&](std::span<const double> x, bool need_jac) -> odl::Result<est::LmEvaluation, est::EstimationRefusal> {
        const std::vector<double> tv(x.begin(), x.end());
        const OpticalModelEvaluation* ev_ptr = nullptr;
        if (last_x.has_value() && *last_x == tv && (!need_jac || last_has_jac)) {
            ev_ptr = &*last_ev;
        } else if (acc_x.has_value() && *acc_x == tv) {
            ev_ptr = &*acc_ev;
        } else {
            auto ev = evaluate_with_bundle(w, b, obs, t0, tv, options, /*with_jacobian=*/need_jac);
            if (!ev) {
                return odl::err(est::EstimationRefusal("EST-F-305", ev.error().message));
            }
            last_x = tv;
            last_ev = std::move(*ev);
            last_has_jac = need_jac;
            ev_ptr = &*last_ev;
        }
        if (!has_start_eval && tv == theta0) {
            rms_2d_start = ev_ptr->rms_2d_arcsec;
            rms_1d_start = ev_ptr->rms_1d_arcsec;
            has_start_eval = true;
            if (need_jac) start_ev = *ev_ptr;
        }
        if (need_jac) {
            acc_x = tv;
            acc_ev = *ev_ptr;
        }
        return est::LmEvaluation{
            ev_ptr->residuals_rad,
            need_jac ? ev_ptr->jacobian : std::vector<double>{},
            std::nullopt};
    };

    est::LmOptions lm_opt;
    lm_opt.tau = options.lm_tau;
    lm_opt.gradient_cosine = options.lm_gradient_cosine;
    lm_opt.step_tolerance = options.lm_step_tolerance;
    lm_opt.max_iterations = options.max_iterations;
    const est::LmResult lm = est::levenberg_marquardt(pnames, theta0, model_fn, lm_opt);

    if (!start_ev.has_value()) {
        auto ev0 = evaluate_with_bundle(w, b, obs, t0, theta0, options, true);
        if (!ev0) return odl::err(ev0.error());
        start_ev = std::move(*ev0);
        rms_2d_start = start_ev->rms_2d_arcsec;
        rms_1d_start = start_ev->rms_1d_arcsec;
        has_start_eval = true;
    }

    OpticalModelEvaluation evf_owned;
    const OpticalModelEvaluation* evf_ptr = nullptr;
    if (acc_x.has_value() && *acc_x == lm.x) {
        evf_ptr = &*acc_ev;
    } else if (last_x.has_value() && *last_x == lm.x) {
        evf_ptr = &*last_ev;
    } else {
        auto evf = evaluate_with_bundle(w, b, obs, t0, lm.x, options, true);
        if (!evf) return odl::err(evf.error());
        evf_owned = std::move(*evf);
        evf_ptr = &evf_owned;
    }
    const OpticalModelEvaluation& evf = *evf_ptr;

    OpticalFitResult out;
    out.model = (options.model == OpticalModelKind::State6) ? "state6" : "state6-srp";
    out.reduction = reduction_label(options.reduction);
    out.status = std::string(est::to_string(lm.status));
    out.converged = (lm.status == est::LmStatus::converged_gradient ||
                     lm.status == est::LmStatus::converged_residual ||
                     lm.status == est::LmStatus::converged_step);
    out.message = lm.message;
    out.gradient_cosine = lm.cosine;
    out.passes = lm.iterations;
    out.accepted = lm.accepted_steps;
    out.rejected = lm.rejected_steps;
    out.observations = n_obs;
    out.scalar_rows = n_rows;
    out.parameters = np;
    out.degrees_of_freedom = static_cast<std::ptrdiff_t>(n_rows) - static_cast<std::ptrdiff_t>(np);
    out.parameter_names = pnames;
    out.theta_start = std::move(theta0);
    out.theta_hat = lm.x;
    out.rms_2d_start_arcsec = rms_2d_start;
    out.rms_1d_start_arcsec = rms_1d_start;
    out.rms_2d_arcsec = evf.rms_2d_arcsec;
    out.rms_1d_arcsec = evf.rms_1d_arcsec;
    out.rms_nu_arcsec = (out.degrees_of_freedom > 0)
                            ? evf.rms_2d_arcsec * std::sqrt(static_cast<double>(n_obs) / static_cast<double>(out.degrees_of_freedom))
                            : 0.0;
    out.rms_ra_cos_dec_arcsec = evf.rms_ra_cos_dec_arcsec;
    out.rms_dec_arcsec = evf.rms_dec_arcsec;
    out.max_psi_arcsec = evf.max_psi_arcsec;
    out.mean_aberration_shift_arcsec = evf.mean_aberration_shift_arcsec;
    out.min_shadow_nu = evf.min_shadow_nu;
    out.srp_scale = (options.model == OpticalModelKind::State6Srp) ? lm.x[6] : options.start_srp_scale;
    out.per_observation = evf.per_observation;

    double cond_upper_start = 0.0;
    double sigma_r_start = 0.0;
    double sigma_v_start = 0.0;
    analyze_normal_system(
        pnames, *start_ev,
        out.covariance_status_start, out.condition_estimate_start, cond_upper_start,
        out.condition_estimate_jacobi_start, out.sigma_los_start_m, out.sigma_transverse_start_m,
        sigma_r_start, sigma_v_start);

    analyze_normal_system(
        pnames, evf,
        out.covariance_status, out.condition_estimate, out.ne_condition_upper,
        out.condition_estimate_jacobi, out.sigma_los_m, out.sigma_transverse_m,
        out.sigma_r_m, out.sigma_v_m_s);
    return out;
}

}  // namespace odl::harness
