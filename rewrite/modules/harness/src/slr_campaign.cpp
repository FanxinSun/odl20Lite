#include <odl/harness/slr_campaign.hpp>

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
#include <odl/io/cpf.hpp>
#include <odl/io/crd.hpp>
#include <odl/io/sinex.hpp>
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
#include <optional>
#include <sstream>

namespace odl::harness {

namespace dyn = odl::dyn;
namespace est = odl::estimation;

namespace {

constexpr double kMaxPieceS = 86400.0;
constexpr double kRadToDeg = 57.2957795130823208768;

[[nodiscard]] HarnessError refusal(std::string_view id, std::string text) {
    return HarnessError{id, std::move(text)};
}

template <class E>
[[nodiscard]] HarnessError passed_on(std::string_view id, const char* what, const E& e) {
    return HarnessError{id, std::string(what) + ": " + std::string(e.id) + " " + std::string(e.message)};
}

[[nodiscard]] odl::Result<std::string, HarnessError> slurp_file(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return odl::err(refusal("HARN-F-020", "cannot read " + path));
    std::ostringstream os;
    os << f.rdbuf();
    return os.str();
}

}  // namespace

struct SlrWorld::Impl {
    std::optional<odl::time::LeapTable> leaps;
    std::optional<odl::eph::Ephemeris> ephemeris;
    std::optional<odl::thirdbody::GravitationalParameters> gm;
    std::optional<odl::gravity::GravityModel> model;
    std::optional<odl::eop::EopSeries> c04;
    std::optional<odl::tides::OceanTide> fes;
    std::optional<odl::measmod::SlrRegistry> registry;
    std::optional<odl::atmosphere::SpaceWeatherTable> sw_table;
};

SlrWorld::SlrWorld() : impl_(std::make_unique<Impl>()) {}
SlrWorld::~SlrWorld() = default;

odl::Result<std::unique_ptr<SlrWorld>, HarnessError> SlrWorld::load(const SlrWorldPaths& p) {
    std::unique_ptr<SlrWorld> w(new SlrWorld());
    Impl& m = *w->impl_;

    auto leap_text = slurp_file(p.leap_seconds);
    if (!leap_text) return odl::err(leap_text.error());
    auto leaps = odl::time::LeapTable::parse(*leap_text, odl::time::LeapProvenance{"IERS Leap_Second.dat", "", ""});
    if (!leaps) return odl::err(passed_on("HARN-F-020", "leap seconds", leaps.error()));
    m.leaps = std::move(*leaps);

    auto eph = odl::eph::Ephemeris::open({p.de440s}, {});
    if (!eph) return odl::err(passed_on("HARN-F-020", "ephemeris", eph.error()));
    m.ephemeris = std::move(*eph);

    auto gm = odl::thirdbody::GravitationalParameters::load(p.gm, p.cache_root);
    if (!gm) return odl::err(passed_on("HARN-F-020", "gravitational parameters", gm.error()));
    m.gm = std::move(*gm);

    auto model = odl::gravity::GravityModel::load(p.egm2008, p.cache_root, odl::gravity::ScalingParameters::egm2008_tt_compatible());
    if (!model) return odl::err(passed_on("HARN-F-020", "EGM2008", model.error()));
    m.model = std::move(*model);

    auto c04_text = slurp_file(p.c04);
    if (!c04_text) return odl::err(c04_text.error());
    auto c04 = odl::eop::EopSeries::load_c04(*c04_text, odl::eop::EopProvenance{"eop-c04-20", "", "", ""}, *m.leaps);
    if (!c04) return odl::err(passed_on("HARN-F-020", "C04", c04.error()));
    m.c04 = std::move(*c04);

    auto fes = odl::tides::OceanTide::load(p.fes2004, p.cache_root);
    if (!fes) return odl::err(passed_on("HARN-F-020", "FES2004", fes.error()));
    m.fes = std::move(*fes);

    auto slrf_text = slurp_file(p.slrf2020);
    if (!slrf_text) return odl::err(slrf_text.error());
    auto slrf = odl::io::read_sinex(*slrf_text);
    if (!slrf) return odl::err(passed_on("HARN-F-020", "SLRF2020", slrf.error()));

    auto ecc_text = slurp_file(p.slrecc);
    if (!ecc_text) return odl::err(ecc_text.error());
    auto ecc = odl::io::read_sinex(*ecc_text);
    if (!ecc) return odl::err(passed_on("HARN-F-020", "slrecc", ecc.error()));

    auto psd_text = slurp_file(p.psd);
    if (!psd_text) return odl::err(psd_text.error());

    auto reg = odl::measmod::SlrRegistry::build(
        *slrf, *ecc, *psd_text, *m.leaps,
        odl::measmod::RegistrySources{p.slrf_sha256, p.ecc_sha256, p.psd_sha256});
    if (!reg) return odl::err(passed_on("HARN-F-020", "SlrRegistry", reg.error()));
    m.registry = std::move(*reg);

    auto gfz_text = slurp_file(p.gfz);
    if (!gfz_text) return odl::err(gfz_text.error());
    const std::vector<std::string> declared_cols{
        "YYYY", "MM", "DD", "Kp1", "Kp2", "Kp3", "Kp4", "Kp5", "Kp6", "Kp7", "Kp8",
        "ap1", "ap2", "ap3", "ap4", "ap5", "ap6", "ap7", "ap8", "Ap", "F10.7obs", "F10.7adj", "D"};
    auto sw = odl::atmosphere::SpaceWeatherTable::load(*gfz_text, "gfz-kp-ap-f107", p.gfz_sha256, declared_cols);
    if (!sw) return odl::err(passed_on("HARN-F-020", "GFZ SpaceWeather", sw.error()));

    auto drao_text = slurp_file(p.drao);
    if (!drao_text) return odl::err(drao_text.error());
    auto ver = sw->verify_against_issuer(*drao_text);
    if (!ver) return odl::err(passed_on("HARN-F-020", "DRAO verification", ver.error()));
    m.sw_table = std::move(*sw);

    return w;
}

odl::Result<SlrObservationSet, HarnessError> read_lightsail2_observations(
    const SlrWorld& world,
    const std::vector<std::string>& crd_texts,
    std::optional<std::pair<odl::time::Epoch, odl::time::Epoch>> window) {
    const SlrWorld::Impl& w = world.impl();
    auto com = odl::measmod::SphericalCentreOfMass::make(
        1903629L, 0.0,
        "LightSail-2 3U bus (10x10x30 cm); effective zero CoM, unmodelled body-frame offset <= 0.15 m vs ~57 m fit RMS; no sail attitude model per PLAN.md 3.9");
    if (!com) return odl::err(passed_on("HARN-F-030", "SphericalCentreOfMass", com.error()));

    SlrObservationSet out;
    std::vector<odl::measmod::RangeObservation> all_obs;
    const odl::measmod::RangeBuildOptions opts{odl::measmod::SiteOptions{false}};

    for (const auto& text : crd_texts) {
        auto passes = odl::io::read_crd_passes(text);
        if (!passes) return odl::err(passed_on("HARN-F-030", "read_crd_passes", passes.error()));
        out.total_passes += passes->size();
        for (const auto& pass : *passes) {
            auto built = odl::measmod::range_observations(pass, *w.registry, *w.leaps, *com, opts);
            if (!built) return odl::err(built.error());
            for (const auto& o : *built) {
                if (o.site.post_seismic_override_used) out.any_post_seismic_override = true;
                all_obs.push_back(o);
            }
        }
    }

    std::sort(all_obs.begin(), all_obs.end(), [](const auto& a, const auto& b) {
        return a.epoch.difference(b.epoch).to_seconds() < 0.0;
    });
    out.total_observations = all_obs.size();

    if (window.has_value()) {
        for (const auto& o : all_obs) {
            if (o.epoch.difference(window->first).to_seconds() >= 0.0 &&
                o.epoch.difference(window->second).to_seconds() <= 0.0) {
                out.observations.push_back(o);
            }
        }
    } else {
        out.observations = std::move(all_obs);
    }

    out.kept_observations = out.observations.size();
    if (out.kept_observations == 0) {
        return odl::err(refusal("HARN-F-030", "no SLR observations remain after filtering"));
    }
    return out;
}

odl::Result<std::array<double, 6>, HarnessError> cpf_seed_state(
    const SlrWorld& world,
    std::string_view cpf_text,
    const odl::time::Epoch& t0) {
    const SlrWorld::Impl& w = world.impl();
    auto cpf = odl::io::read_cpf(cpf_text);
    if (!cpf) return odl::err(passed_on("HARN-F-033", "read_cpf", cpf.error()));
    if (cpf->header2.reference_frame != 0) {
        return odl::err(refusal("HARN-F-033", "CPF reference_frame is not ITRS (0)"));
    }
    if (cpf->header2.table_step_s <= 0) {
        return odl::err(refusal("HARN-F-033", "CPF table_step_s must be positive"));
    }
    if (cpf->positions.size() < 9) {
        return odl::err(refusal("HARN-F-033", "CPF has fewer than 9 position records"));
    }

    std::vector<odl::time::Epoch> epochs;
    epochs.reserve(cpf->positions.size());
    for (const auto& r : cpf->positions) {
        auto ep = odl::time::Epoch::from_two_part_jd(
            odl::time::TimeScale::UTC, 2400000.5 + static_cast<double>(r.mjd), 0.0, *w.leaps);
        if (!ep) return odl::err(passed_on("HARN-F-033", "CPF epoch", ep.error()));
        epochs.push_back(ep->add(odl::time::Duration::from_seconds(r.seconds_of_day)));
    }

    std::optional<std::size_t> idx;
    for (std::size_t i = 0; i < epochs.size(); ++i) {
        // NOT-A-UNIT-CROSSING: CPF epoch match tolerance in seconds
        if (std::abs(epochs[i].difference(t0).to_seconds()) <= 1e-3) {
            idx = i;
            break;
        }
    }
    if (!idx.has_value() || *idx < 4 || *idx + 4 >= epochs.size()) {
        return odl::err(refusal("HARN-F-033", "CPF does not bracket t0 with >= 4 samples on each side"));
    }

    const double step_s = static_cast<double>(cpf->header2.table_step_s);
    for (std::size_t k = *idx - 4; k < *idx + 4; ++k) {
        const double dt = epochs[k + 1].difference(epochs[k]).to_seconds();
        // NOT-A-UNIT-CROSSING: CPF epoch match tolerance in seconds
        if (std::abs(dt - step_s) > 1e-3) {
            return odl::err(refusal("HARN-F-033", "CPF sample spacing around t0 is non-uniform"));
        }
    }

    static const double wgt[9] = {
        1.0 / 280.0, -4.0 / 105.0, 1.0 / 5.0, -4.0 / 5.0, 0.0, 4.0 / 5.0, -1.0 / 5.0, 4.0 / 105.0, -1.0 / 280.0};
    Vec3 v_itrs{0.0, 0.0, 0.0};
    for (std::size_t i = 0; i < 9; ++i) {
        const auto& p = cpf->positions[*idx - 4 + i];
        v_itrs.x += wgt[i] * p.x_m;
        v_itrs.y += wgt[i] * p.y_m;
        v_itrs.z += wgt[i] * p.z_m;
    }
    v_itrs = (1.0 / step_s) * v_itrs;
    const auto& p0 = cpf->positions[*idx];
    const Vec3 r_itrs{p0.x_m, p0.y_m, p0.z_m};

    auto c04_rec = w.c04->at(t0, odl::eop::EopPolicy{});
    if (!c04_rec) return odl::err(passed_on("HARN-F-033", "EOP at t0", c04_rec.error()));
    const odl::frames::ItrsState itrs{t0, odl::km_from_metres(r_itrs), odl::km_from_metres(v_itrs)};
    auto gcrs = odl::frames::to_gcrs(itrs, *c04_rec, *w.leaps);
    if (!gcrs) return odl::err(passed_on("HARN-F-033", "to_gcrs", gcrs.error()));
    const Vec3 r_m = odl::metres_from_km(gcrs->position());
    const Vec3 v_m = odl::metres_from_km(gcrs->velocity());
    return std::array<double, 6>{r_m.x, r_m.y, r_m.z, v_m.x, v_m.y, v_m.z};
}

namespace {

struct SlrBundle {
    dyn::ParameterRegistry registry;
    std::vector<dyn::ParameterId> fitted_pids;
    std::optional<dyn::ParameterId> cd_pid;
    std::optional<dyn::ParameterId> srp_pid;
    std::unique_ptr<dyn::ForceSet> set;
    bool has_drag = false;
};

[[nodiscard]] odl::Result<std::unique_ptr<SlrBundle>, HarnessError> build_slr_bundle(
    const SlrWorld::Impl& w, const SlrFitOptions& opt) {
    if (opt.fixed_cd < 0.0) {
        return odl::err(refusal("HARN-F-031", "fixed_cd must be non-negative"));
    }
    auto b = std::make_unique<SlrBundle>();
    const bool enable_drag = (opt.model == SlrModelKind::Joint) || (opt.fixed_cd > 0.0);
    b->has_drag = enable_drag;
    if (enable_drag) {
        b->cd_pid = b->registry.declare({dyn::ParameterKind::drag_coefficient, "1", "c_d", "satellite"});
        if (opt.model == SlrModelKind::Joint) b->fitted_pids.push_back(*b->cd_pid);
    }
    b->srp_pid = b->registry.declare({dyn::ParameterKind::srp_scale, "1", "srp_scale", "satellite"});
    b->fitted_pids.push_back(*b->srp_pid);

    b->set = std::make_unique<dyn::ForceSet>(b->registry);
    const auto eo = odl::forcemodel::EarthOrientation::from_series(*w.c04, odl::eop::EopPolicy{}, *w.leaps);

    auto dg = odl::gravity::Degree::of(opt.gravity_degree);
    auto og = odl::gravity::Order::of(opt.gravity_degree);
    if (!dg || !og) return odl::err(refusal("HARN-F-022", "invalid gravity degree"));
    odl::forcemodel::GravityOptions go;
    go.extrapolate_secular = true;
    auto gr = b->set->add(std::make_shared<MemoizedForce>(
        std::make_shared<odl::forcemodel::Gravity>(*w.model, eo, *dg, *og, go)));
    if (!gr) return odl::err(passed_on("HARN-F-022", "Gravity", gr.error()));

    auto tb = odl::forcemodel::third_bodies({odl::eph::Body::Sun, odl::eph::Body::Moon}, *w.ephemeris, *w.gm, *w.leaps);
    if (!tb) return odl::err(passed_on("HARN-F-022", "third bodies", tb.error()));
    for (auto& f : *tb) {
        auto ar = b->set->add(std::make_shared<MemoizedForce>(f));
        if (!ar) return odl::err(passed_on("HARN-F-022", "third body", ar.error()));
    }

    odl::forcemodel::TidesOptions to;
    to.ocean = &*w.fes;
    to.ocean_degree = opt.ocean_tide_degree;
    to.extrapolate_secular = true;
    auto tr = b->set->add(std::make_shared<MemoizedForce>(
        std::make_shared<odl::forcemodel::Tides>(*w.model, eo, *w.ephemeris, *w.leaps, to)));
    if (!tr) return odl::err(passed_on("HARN-F-022", "Tides", tr.error()));

    for (auto term : {odl::relativity::Term::Schwarzschild, odl::relativity::Term::LenseThirring, odl::relativity::Term::DeSitter}) {
        auto rr = b->set->add(std::make_shared<MemoizedForce>(
            std::make_shared<odl::forcemodel::Relativity>(
                term, *w.ephemeris, *w.leaps, odl::relativity::PpnParameters::general_relativity())));
        if (!rr) return odl::err(passed_on("HARN-F-022", "Relativity", rr.error()));
    }

    auto area = odl::macromodel::cited(opt.area_m2, "LightSail-2 sail area (32.0 m^2)");
    auto ab = odl::macromodel::cited(1.0, "cannonball C_R,cb = 1.0");
    auto sp = odl::macromodel::cited(0.0, "cannonball absorber");
    auto df = odl::macromodel::cited(0.0, "cannonball absorber");
    auto mass = odl::macromodel::cited(opt.mass_kg, "LightSail-2 spacecraft mass (4.93 kg)");
    auto com = odl::macromodel::cited(Vec3{0.0, 0.0, 0.0}, "cannonball CoM");
    if (!area || !ab || !sp || !df || !mass || !com) {
        return odl::err(refusal("HARN-F-021", "invalid cannonball parameter"));
    }
    odl::macromodel::MacromodelBuilder mb;
    mb.add_surface(odl::macromodel::SphericalSurface{*area, *ab, *sp, *df, std::nullopt});
    mb.set_mass(*mass).set_centre_of_mass(*com);
    auto mm = std::move(mb).build();
    if (!mm) return odl::err(passed_on("HARN-F-021", "MacromodelBuilder", mm.error()));

    auto srp = std::make_shared<odl::srp::Srp>(*mm, *w.ephemeris, *w.leaps);
    auto scaled = odl::forcemodel::ScaledForce::create(srp, *b->srp_pid, b->registry);
    if (!scaled) return odl::err(passed_on("HARN-F-022", "ScaledForce", scaled.error()));
    auto sr = b->set->add(std::make_shared<MemoizedForce>(*scaled));
    if (!sr) return odl::err(passed_on("HARN-F-022", "ScaledForce add", sr.error()));

    if (enable_drag) {
        auto dr = b->set->add(std::make_shared<MemoizedForce>(
            std::make_shared<TimeVaryingDrag>(
                *b->cd_pid, opt.area_m2, opt.mass_kg, *w.sw_table, eo, true)));
        if (!dr) return odl::err(passed_on("HARN-F-022", "TimeVaryingDrag", dr.error()));
    }
    return b;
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
        if (!with_jacobian) {
            auto s = dyn::propagate(forces, params, state, step, tol);
            if (!s) return odl::err(passed_on("HARN-F-032", "propagate", s.error()));
            state = *s;
        } else {
            auto s = dyn::propagate_with_sensitivities(forces, params, registry, state, step, tol);
            if (!s) return odl::err(passed_on("HARN-F-032", "propagate_with_sensitivities", s.error()));
            state = s->state;
            dyn::Mat6 nphi{};
            for (std::size_t i = 0; i < 6; ++i)
                for (std::size_t j = 0; j < 6; ++j) {
                    double a = 0.0;
                    for (std::size_t l = 0; l < 6; ++l) a += s->phi[i][l] * phi[l][j];
                    nphi[i][j] = a;
                }
            phi = nphi;
            for (std::size_t f = 0; f < fitted_pids.size(); ++f) {
                auto col = s->column(registry, fitted_pids[f]);
                if (!col) return odl::err(passed_on("HARN-F-032", "sensitivity column", col.error()));
                std::array<double, 6> next{};
                for (std::size_t i = 0; i < 6; ++i) {
                    double a = (*col)[i];
                    for (std::size_t l = 0; l < 6; ++l) a += s->phi[i][l] * sens[f][l];
                    next[i] = a;
                }
                sens[f] = next;
            }
        }
        rem = target.difference(state.epoch()).to_seconds();
    }
    return {};
}

class LocalBounceTrajectory final : public odl::measmod::Trajectory {
public:
    LocalBounceTrajectory(const dyn::ForceSet& forces, const dyn::ParameterSet& params,
                          const odl::frames::GcrsState& anchor, double tol)
        : forces_(forces), params_(params), anchor_(anchor), tol_(tol) {}

    [[nodiscard]] odl::Result<odl::frames::GcrsState, odl::measmod::MeasError>
    state_at(const odl::time::Epoch& when) const override {
        const double dt = when.difference(anchor_.epoch()).to_seconds();
        if (std::abs(dt) <= 1e-12) return anchor_;
        if (std::abs(dt) > 0.25) {
            return odl::err(odl::measmod::MeasError{
                "HARN-F-032", "LocalBounceTrajectory: dt exceeds 0.25 s (" + std::to_string(dt) + ")"});
        }
        auto s = dyn::propagate(forces_, params_, anchor_, dt, tol_);
        if (!s) return odl::err(odl::measmod::MeasError{s.error().id, s.error().message});
        return *s;
    }

private:
    const dyn::ForceSet& forces_;
    const dyn::ParameterSet& params_;
    const odl::frames::GcrsState& anchor_;
    double tol_;
};

[[nodiscard]] odl::Result<SlrModelEvaluation, HarnessError> evaluate_with_bundle(
    const SlrWorld::Impl& w,
    const SlrBundle& b,
    const SlrObservationSet& obs,
    const odl::time::Epoch& t0,
    const std::vector<double>& theta,
    const SlrFitOptions& opt,
    bool with_jacobian) {
    const std::size_t n_obs = obs.observations.size();
    const std::size_t nf = b.fitted_pids.size();
    const std::size_t np = 6 + nf;
    if (theta.size() != np) {
        return odl::err(refusal("HARN-F-031", "parameter vector size mismatch"));
    }

    dyn::ParameterSet params{b.registry};
    if (opt.model == SlrModelKind::SrpOnly) {
        if (b.has_drag) {
            auto ok = params.set(*b.cd_pid, opt.fixed_cd);
            if (!ok) return odl::err(passed_on("HARN-F-031", "set fixed_cd", ok.error()));
        }
        auto ok = params.set(*b.srp_pid, theta[6]);
        if (!ok) return odl::err(passed_on("HARN-F-031", "set srp_scale", ok.error()));
    } else {
        auto ok1 = params.set(*b.cd_pid, theta[6]);
        if (!ok1) return odl::err(passed_on("HARN-F-031", "set c_d", ok1.error()));
        auto ok2 = params.set(*b.srp_pid, theta[7]);
        if (!ok2) return odl::err(passed_on("HARN-F-031", "set srp_scale", ok2.error()));
    }

    const odl::frames::GcrsState st0{
        t0, odl::km_from_metres(Vec3{theta[0], theta[1], theta[2]}),
        odl::km_from_metres(Vec3{theta[3], theta[4], theta[5]})};

    std::vector<odl::frames::GcrsState> states(n_obs, st0);
    std::vector<dyn::Mat6> phis(n_obs, dyn::identity6());
    std::vector<std::vector<std::array<double, 6>>> senses(
        n_obs, std::vector<std::array<double, 6>>(nf, std::array<double, 6>{}));

    // Find split index where obs[k].epoch >= t0.
    std::size_t split = 0;
    while (split < n_obs && obs.observations[split].epoch.difference(t0).to_seconds() < 0.0) ++split;

    // Backward from t0: split-1 down to 0
    {
        odl::frames::GcrsState st = st0;
        dyn::Mat6 phi = dyn::identity6();
        std::vector<std::array<double, 6>> sens(nf, std::array<double, 6>{});
        for (std::size_t k = split; k-- > 0;) {
            auto cr = chain_propagate(*b.set, params, b.registry, b.fitted_pids,
                                      opt.integrator_tolerance, with_jacobian,
                                      st, phi, sens, obs.observations[k].epoch);
            if (!cr) return odl::err(cr.error());
            states[k] = st;
            if (with_jacobian) {
                phis[k] = phi;
                senses[k] = sens;
            }
        }
    }

    // Forward from t0: split up to n_obs-1
    {
        odl::frames::GcrsState st = st0;
        dyn::Mat6 phi = dyn::identity6();
        std::vector<std::array<double, 6>> sens(nf, std::array<double, 6>{});
        for (std::size_t k = split; k < n_obs; ++k) {
            auto cr = chain_propagate(*b.set, params, b.registry, b.fitted_pids,
                                      opt.integrator_tolerance, with_jacobian,
                                      st, phi, sens, obs.observations[k].epoch);
            if (!cr) return odl::err(cr.error());
            states[k] = st;
            if (with_jacobian) {
                phis[k] = phi;
                senses[k] = sens;
            }
        }
    }

    SlrModelEvaluation ev;
    ev.residuals_m.resize(n_obs);
    ev.observed_m.resize(n_obs);
    ev.modelled_m.resize(n_obs);
    ev.elevation_deg.resize(n_obs);
    if (with_jacobian) ev.jacobian.assign(n_obs * np, 0.0);

    const odl::measmod::EopEarthOrientation mm_eo(*w.c04, odl::eop::EopPolicy{}, *w.leaps);
    for (std::size_t k = 0; k < n_obs; ++k) {
        const auto& ob = obs.observations[k];
        const LocalBounceTrajectory traj(*b.set, params, states[k], opt.integrator_tolerance);
        const odl::measmod::EarthFixedStation station(ob.site.srp_itrs_m, ob.site.srp_geodetic, mm_eo);
        auto mr = odl::measmod::model_range(ob, station, traj);
        if (!mr) return odl::err(passed_on("HARN-F-032", "model_range", mr.error()));

        ev.residuals_m[k] = mr->residual_m();
        ev.observed_m[k] = mr->observed_range_m();
        ev.modelled_m[k] = mr->range_m();
        ev.elevation_deg[k] = mr->applied().up.elevation_rad * kRadToDeg;

        auto sun = w.ephemeris->geocentric_state(odl::eph::Body::Sun, mr->bounce_tt(), *w.leaps);
        if (!sun) return odl::err(passed_on("HARN-F-032", "sun ephemeris", sun.error()));
        auto sh = odl::shadow::conical(
            odl::frames::Position<odl::frames::Frame::GCRS>{odl::metres_from_km(sun->position())},
            odl::frames::Position<odl::frames::Frame::GCRS>{odl::metres_from_km(states[k].position())});
        if (!sh) return odl::err(passed_on("HARN-F-032", "conical shadow", sh.error()));
        if (sh->fraction < ev.min_shadow_nu) ev.min_shadow_nu = sh->fraction;

        if (!with_jacobian) continue;

        odl::frames::GcrsState st_b = states[k];
        dyn::Mat6 phi_b = phis[k];
        std::vector<std::array<double, 6>> sens_b = senses[k];
        const double dt_b = mr->bounce_tt().difference(st_b.epoch()).to_seconds();
        if (std::abs(dt_b) > 1e-12) {
            auto cr = chain_propagate(*b.set, params, b.registry, b.fitted_pids,
                                      opt.integrator_tolerance, true,
                                      st_b, phi_b, sens_b, mr->bounce_tt());
            if (!cr) return odl::err(cr.error());
        }

        const auto& p = mr->partials().d[0];
        for (std::size_t j = 0; j < 6; ++j) {
            double dot = 0.0;
            for (std::size_t i = 0; i < 6; ++i) dot += p[i] * phi_b[i][j];
            ev.jacobian[k * np + j] = dot;
        }
        for (std::size_t f = 0; f < nf; ++f) {
            const Vec3 dr_m = odl::metres_from_km(Vec3{sens_b[f][0], sens_b[f][1], sens_b[f][2]});
            const Vec3 dv_m = odl::metres_from_km(Vec3{sens_b[f][3], sens_b[f][4], sens_b[f][5]});
            const double dot = p[0] * dr_m.x + p[1] * dr_m.y + p[2] * dr_m.z +
                               p[3] * dv_m.x + p[4] * dv_m.y + p[5] * dv_m.z;
            ev.jacobian[k * np + 6 + f] = dot;
        }
    }
    return ev;
}

}  // namespace

odl::Result<SlrModelEvaluation, HarnessError> evaluate_slr_model(
    const SlrWorld& world,
    const SlrObservationSet& obs,
    const odl::time::Epoch& t0,
    const std::vector<double>& theta,
    const SlrFitOptions& options,
    bool with_jacobian) {
    if (obs.observations.empty()) return odl::err(refusal("HARN-F-030", "empty observation set"));
    auto bundle = build_slr_bundle(world.impl(), options);
    if (!bundle) return odl::err(bundle.error());
    return evaluate_with_bundle(world.impl(), **bundle, obs, t0, theta, options, with_jacobian);
}

odl::Result<SlrFitResult, HarnessError> fit_slr_campaign(
    const SlrWorld& world,
    const SlrObservationSet& obs,
    const odl::time::Epoch& t0,
    const std::array<double, 6>& start_state_m,
    const SlrFitOptions& options) {
    if (obs.observations.empty()) return odl::err(refusal("HARN-F-030", "empty observation set"));
    if (!(options.lm_tau > 0.0) || !std::isfinite(options.lm_tau) ||
        !(options.lm_step_tolerance >= 0.0) || !std::isfinite(options.lm_step_tolerance)) {
        return odl::err(refusal("HARN-F-031", "invalid LM tau or step_tolerance"));
    }
    auto bundle = build_slr_bundle(world.impl(), options);
    if (!bundle) return odl::err(bundle.error());
    const SlrBundle& b = **bundle;
    const SlrWorld::Impl& w = world.impl();

    std::vector<double> theta0(start_state_m.begin(), start_state_m.end());
    std::vector<std::string> pnames{"x", "y", "z", "vx", "vy", "vz"};
    if (options.model == SlrModelKind::SrpOnly) {
        theta0.push_back(options.start_srp_scale);
        pnames.push_back("srp_scale");
    } else {
        theta0.push_back(options.start_cd);
        theta0.push_back(options.start_srp_scale);
        pnames.push_back("c_d");
        pnames.push_back("srp_scale");
    }

    const std::size_t n_obs = obs.observations.size();
    const std::size_t np = theta0.size();

    std::optional<std::vector<double>> last_x;
    std::optional<SlrModelEvaluation> last_ev;
    std::optional<std::vector<double>> acc_x;
    std::optional<SlrModelEvaluation> acc_ev;
    bool has_ss0 = false;
    double ss0 = 0.0;

    auto model_fn = [&](std::span<const double> x, bool need_jac) -> odl::Result<est::LmEvaluation, est::EstimationRefusal> {
        const std::vector<double> tv(x.begin(), x.end());
        const SlrModelEvaluation* ev_ptr = nullptr;
        if (last_x.has_value() && *last_x == tv) {
            ev_ptr = &*last_ev;
        } else if (acc_x.has_value() && *acc_x == tv) {
            ev_ptr = &*acc_ev;
        } else {
            auto ev = evaluate_with_bundle(w, b, obs, t0, tv, options, /*with_jacobian=*/true);
            if (!ev) {
                return odl::err(est::EstimationRefusal("EST-F-305", ev.error().message));
            }
            last_x = tv;
            last_ev = std::move(*ev);
            ev_ptr = &*last_ev;
        }
        if (!has_ss0 && tv == theta0) {
            double s = 0.0;
            for (double r : ev_ptr->residuals_m) s += r * r;
            ss0 = s;
            has_ss0 = true;
        }
        if (need_jac) {
            acc_x = tv;
            acc_ev = *ev_ptr;
        }
        return est::LmEvaluation{
            ev_ptr->residuals_m,
            need_jac ? ev_ptr->jacobian : std::vector<double>{},
            std::nullopt};
    };

    est::LmOptions lm_opt;
    lm_opt.tau = options.lm_tau;
    lm_opt.step_tolerance = options.lm_step_tolerance;
    lm_opt.max_iterations = options.max_iterations;
    const est::LmResult lm = est::levenberg_marquardt(pnames, theta0, model_fn, lm_opt);

    if (!has_ss0) {
        auto ev0 = evaluate_with_bundle(w, b, obs, t0, theta0, options, false);
        if (!ev0) return odl::err(ev0.error());
        for (double r : ev0->residuals_m) ss0 += r * r;
        has_ss0 = true;
    }

    SlrModelEvaluation evf_owned;
    const SlrModelEvaluation* evf_ptr = nullptr;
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
    const SlrModelEvaluation& evf = *evf_ptr;

    double ss_end = 0.0;
    double sum_r = 0.0;
    double max_abs = 0.0;
    for (double r : evf.residuals_m) {
        ss_end += r * r;
        sum_r += r;
        if (std::abs(r) > max_abs) max_abs = std::abs(r);
    }

    SlrFitResult out;
    out.model = (options.model == SlrModelKind::SrpOnly) ? "srp-only" : "joint";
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
    out.parameters = np;
    out.degrees_of_freedom = static_cast<std::ptrdiff_t>(n_obs) - static_cast<std::ptrdiff_t>(np);
    out.parameter_names = pnames;
    out.theta_start = std::move(theta0);
    out.theta_hat = lm.x;
    out.rms_n_start_m = std::sqrt(ss0 / static_cast<double>(n_obs));
    out.rms_n_m = std::sqrt(ss_end / static_cast<double>(n_obs));
    out.rms_nu_m = (out.degrees_of_freedom > 0)
                       ? std::sqrt(ss_end / static_cast<double>(out.degrees_of_freedom))
                       : 0.0;
    out.mean_r_m = sum_r / static_cast<double>(n_obs);
    out.max_abs_r_m = max_abs;
    out.min_shadow_nu = evf.min_shadow_nu;

    const double nominal_acr = options.area_m2 / options.mass_kg;
    if (options.model == SlrModelKind::SrpOnly) {
        out.srp_scale = lm.x[6];
        out.a_cr_over_m = out.srp_scale * nominal_acr;
        out.cd_eff = options.fixed_cd;
        out.cd_a_over_m = out.cd_eff * nominal_acr;
    } else {
        out.cd_eff = lm.x[6];
        out.srp_scale = lm.x[7];
        out.a_cr_over_m = out.srp_scale * nominal_acr;
        out.cd_a_over_m = out.cd_eff * nominal_acr;
    }

    for (std::size_t k = 0; k < n_obs; ++k) {
        out.per_observation.push_back(SlrObservationResidual{
            obs.observations[k].epoch,
            obs.observations[k].site.sod.sod(),
            evf.elevation_deg[k],
            evf.observed_m[k],
            evf.modelled_m[k],
            evf.residuals_m[k],
            obs.observations[k].meteorology.held});
    }

    auto neq = est::NormalEquations::create(pnames);
    if (!neq) {
        out.covariance_status = std::string(neq.error().id) + ": " + neq.error().message;
        return out;
    }
    for (std::size_t k = 0; k < n_obs; ++k) {
        const std::span<const double> row(evf.jacobian.data() + k * np, np);
        auto ar = neq->add(row, evf.residuals_m[k], 1.0);
        if (!ar) {
            out.covariance_status = std::string(ar.error().id) + ": " + ar.error().message;
            return out;
        }
    }
    auto sol = neq->solve();
    if (!sol) {
        out.covariance_status = std::string(sol.error().id) + ": " + sol.error().message;
        out.condition_estimate = sol.error().condition.condition_estimate;
        return out;
    }
    out.condition_estimate = sol->condition.condition_estimate;
    out.covariance_status = "ok";

    std::vector<std::string> force_names;
    for (std::size_t j = 6; j < np; ++j) force_names.push_back(pnames[j]);
    auto layout = est::JointParameterLayout::create(
        std::array<std::string, 6>{"x", "y", "z", "vx", "vy", "vz"}, force_names);
    if (layout) {
        auto jcov = est::joint_covariance(*sol, *layout);
        if (!jcov) {
            out.covariance_status = std::string(jcov.error().id) + ": " + jcov.error().message;
        }
    }

    if (options.model == SlrModelKind::Joint) {
        out.correlation_cd_srp = sol->correlation(6, 7);
        auto ell = est::two_parameter_ellipse(
            *sol, "c_d", "srp_scale", est::ConfidenceMode::estimated_sigma0, 0.95);
        if (ell) {
            out.ellipse_semi_major = ell->semi_major;
            out.ellipse_semi_minor = ell->semi_minor;
            out.ellipse_angle_rad = ell->angle;
        } else {
            out.covariance_status = std::string(ell.error().id) + ": " + ell.error().message;
        }
    }
    return out;
}

}  // namespace odl::harness
