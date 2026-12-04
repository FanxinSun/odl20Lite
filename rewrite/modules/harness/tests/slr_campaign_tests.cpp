// slr_campaign_tests.cpp — L8 step 2 (`HARN-A-020..023`): TimeVaryingDrag, LightSail-2 observations/CPF seed, Jacobian FD, and live cluster4d fit.

#include "harness_fixture.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <odl/atmosphere/space_weather.hpp>
#include <odl/core/units.hpp>
#include <odl/drag/drag.hpp>
#include <odl/dynamics/parameter.hpp>
#include <odl/eop/series.hpp>
#include <odl/forcemodel/earth_orientation.hpp>
#include <odl/harness/memoized_force.hpp>
#include <odl/harness/slr_campaign.hpp>
#include <odl/harness/time_varying_drag.hpp>
#include <odl/io/crd.hpp>
#include <odl/time/epoch.hpp>
#include <odl/time/leap_table.hpp>

#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

using namespace odl::harness;
using Catch::Matchers::WithinAbs;

namespace {

odl::time::Epoch utc_epoch(const odl::time::LeapTable& leaps,
                           int y, int mo, int d, int h, int mi, double s) {
    auto ep = odl::time::Epoch::from_calendar(
        odl::time::TimeScale::UTC, odl::time::Calendar{y, mo, d, h, mi, s}, leaps);
    REQUIRE(ep.has_value());
    return *ep;
}

}  // namespace

TEST_CASE("HARN-A-020  TimeVaryingDrag: per-epoch EOP + verified storm density, unverified refusal, zero-c_d safety, and FD Jacobians",
          "[harness][slr][drag]") {
    auto leaps = odl::time::LeapTable::parse(
        hfx::slurp(ODL_H_LEAP_SECOND_FILE), odl::time::LeapProvenance{"IERS", "", ""});
    REQUIRE(leaps.has_value());
    auto c04 = odl::eop::EopSeries::load_c04(
        hfx::slurp(ODL_H_C04_FILE), odl::eop::EopProvenance{"eop-c04-20", "", "", ""}, *leaps);
    REQUIRE(c04.has_value());
    const std::vector<std::string> cols{
        "YYYY", "MM", "DD", "Kp1", "Kp2", "Kp3", "Kp4", "Kp5", "Kp6", "Kp7", "Kp8",
        "ap1", "ap2", "ap3", "ap4", "ap5", "ap6", "ap7", "ap8", "Ap", "F10.7obs", "F10.7adj", "D"};

    auto sw_unverified = odl::atmosphere::SpaceWeatherTable::load(
        hfx::slurp(ODL_H_GFZ_FILE), "gfz-kp-ap-f107", "", cols);
    REQUIRE(sw_unverified.has_value());

    auto sw_verified = odl::atmosphere::SpaceWeatherTable::load(
        hfx::slurp(ODL_H_GFZ_FILE), "gfz-kp-ap-f107", "", cols);
    REQUIRE(sw_verified.has_value());
    REQUIRE(sw_verified->verify_against_issuer(hfx::slurp(ODL_H_DRAO_FILE)).has_value());

    odl::dyn::ParameterRegistry reg;
    const auto cd_id = reg.declare({odl::dyn::ParameterKind::drag_coefficient, "1", "c_d", "satellite"});
    const auto eo = odl::forcemodel::EarthOrientation::from_series(*c04, odl::eop::EopPolicy{}, *leaps);

    const odl::frames::Position<odl::frames::Frame::GCRS> r_m{
        odl::metres_from_km(odl::Vec3{7000.0, 1000.0, 500.0})};
    const odl::Vec3 v_m_s{-1000.0, 7400.0, 1200.0};
    const auto t_storm = utc_epoch(*leaps, 2019, 8, 31, 21, 48, 0.0);
    const auto t_quiet = utc_epoch(*leaps, 2019, 9, 3, 21, 48, 0.0);

    // Unverified table with require_verified=true must refuse.
    TimeVaryingDrag drag_unver(cd_id, 32.0, 4.93, *sw_unverified, eo, true);
    odl::dyn::ParameterSet params{reg};
    REQUIRE(params.set(cd_id, 2.2).has_value());
    auto ev_unver = drag_unver.accel(t_storm, r_m, v_m_s, params, reg);
    REQUIRE_FALSE(ev_unver.has_value());
    CHECK((ev_unver.error().id == "ATMO-F-015" || ev_unver.error().id == "DRAG-F-001"));

    // Verified table: storm day (Ap=38) vs quiet day (Ap=8) produces distinct drag acceleration.
    TimeVaryingDrag drag_ver(cd_id, 32.0, 4.93, *sw_verified, eo, true);
    auto ev_storm = drag_ver.accel(t_storm, r_m, v_m_s, params, reg);
    auto ev_quiet = drag_ver.accel(t_quiet, r_m, v_m_s, params, reg);
    REQUIRE(ev_storm.has_value());
    REQUIRE(ev_quiet.has_value());
    const double mag_storm = ev_storm->acceleration.norm_m_per_s2();
    const double mag_quiet = ev_quiet->acceleration.norm_m_per_s2();
    CHECK(mag_storm > 0.0);
    CHECK(mag_quiet > 0.0);
    CHECK(mag_storm > mag_quiet);

    // Zero-c_d safety: finite zero accel, non-zero da/dc_d.
    odl::dyn::ParameterSet p0{reg};
    REQUIRE(p0.set(cd_id, 0.0).has_value());
    auto ev0 = drag_ver.accel(t_storm, r_m, v_m_s, p0, reg);
    REQUIRE(ev0.has_value());
    CHECK(ev0->acceleration.norm_m_per_s2() == 0.0);
    auto da_dcd0 = ev0->d_parameters.column(cd_id);
    REQUIRE(da_dcd0.has_value());
    CHECK(da_dcd0->norm() > 0.0);

    // Central FD check of da/dr, da/dv, da/dc_d at t_storm.
    const double h_r_m = 1.0;
    const odl::Mat3 da_dr = ev_storm->d_state.d_position();
    REQUIRE(ev_storm->d_state.d_velocity().has_value());
    const odl::Mat3 da_dv = *ev_storm->d_state.d_velocity();
    for (std::size_t j = 0; j < 3; ++j) {
        odl::Vec3 rp = r_m.metres(), rm = r_m.metres();
        if (j == 0) { rp.x += h_r_m; rm.x -= h_r_m; }
        if (j == 1) { rp.y += h_r_m; rm.y -= h_r_m; }
        if (j == 2) { rp.z += h_r_m; rm.z -= h_r_m; }
        auto ap = drag_ver.accel(t_storm, odl::frames::Position<odl::frames::Frame::GCRS>{rp}, v_m_s, params, reg);
        auto am = drag_ver.accel(t_storm, odl::frames::Position<odl::frames::Frame::GCRS>{rm}, v_m_s, params, reg);
        REQUIRE(ap.has_value());
        REQUIRE(am.has_value());
        const odl::Vec3 fd = (1.0 / (2.0 * h_r_m)) * (ap->acceleration.metres_per_second_squared() -
                                                       am->acceleration.metres_per_second_squared());
        CHECK_THAT(da_dr.r[0][j], WithinAbs(fd.x, 1e-11));
        CHECK_THAT(da_dr.r[1][j], WithinAbs(fd.y, 1e-11));
        CHECK_THAT(da_dr.r[2][j], WithinAbs(fd.z, 1e-11));
    }
    const double h_v = 1e-2;
    for (std::size_t j = 0; j < 3; ++j) {
        odl::Vec3 vp = v_m_s, vm = v_m_s;
        if (j == 0) { vp.x += h_v; vm.x -= h_v; }
        if (j == 1) { vp.y += h_v; vm.y -= h_v; }
        if (j == 2) { vp.z += h_v; vm.z -= h_v; }
        auto ap = drag_ver.accel(t_storm, r_m, vp, params, reg);
        auto am = drag_ver.accel(t_storm, r_m, vm, params, reg);
        REQUIRE(ap.has_value());
        REQUIRE(am.has_value());
        const odl::Vec3 fd = (1.0 / (2.0 * h_v)) * (ap->acceleration.metres_per_second_squared() -
                                                     am->acceleration.metres_per_second_squared());
        CHECK_THAT(da_dv.r[0][j], WithinAbs(fd.x, 1e-11));
        CHECK_THAT(da_dv.r[1][j], WithinAbs(fd.y, 1e-11));
        CHECK_THAT(da_dv.r[2][j], WithinAbs(fd.z, 1e-11));
    }
    odl::dyn::ParameterSet pp{reg}, pm{reg};
    REQUIRE(pp.set(cd_id, 2.2 + 1e-3).has_value());
    REQUIRE(pm.set(cd_id, 2.2 - 1e-3).has_value());
    auto ap_c = drag_ver.accel(t_storm, r_m, v_m_s, pp, reg);
    auto am_c = drag_ver.accel(t_storm, r_m, v_m_s, pm, reg);
    REQUIRE(ap_c.has_value());
    REQUIRE(am_c.has_value());
    const odl::Vec3 fd_c = (1.0 / 2e-3) * (ap_c->acceleration.metres_per_second_squared() -
                                           am_c->acceleration.metres_per_second_squared());
    auto da_dcd = ev_storm->d_parameters.column(cd_id);
    REQUIRE(da_dcd.has_value());
    CHECK_THAT(da_dcd->x, WithinAbs(fd_c.x, 1e-12));
    CHECK_THAT(da_dcd->y, WithinAbs(fd_c.y, 1e-12));
    CHECK_THAT(da_dcd->z, WithinAbs(fd_c.z, 1e-12));

    // Direct cross-check against odl::drag::Drag::accel at t_storm and t_quiet (<= 1e-13 rel + exact provenance).
    for (const auto& [tc, day, ev_tv] : std::vector<std::tuple<odl::time::Epoch, odl::atmosphere::Day, odl::dyn::ForceEvaluation>>{
             {t_storm, odl::atmosphere::Day{2019, 8, 31}, *ev_storm},
             {t_quiet, odl::atmosphere::Day{2019, 9, 3}, *ev_quiet}}) {
        auto eop_r = c04->at(tc, odl::eop::EopPolicy{});
        auto sw_s = sw_verified->sample(day, true);
        REQUIRE(eop_r.has_value());
        REQUIRE(sw_s.has_value());
        odl::drag::Drag ref_drag(cd_id, 32.0, 4.93, *sw_s, *eop_r, *leaps, true);
        auto ev_ref = ref_drag.accel(tc, r_m, v_m_s, params, reg);
        REQUIRE(ev_ref.has_value());

        const double a_norm = std::max(1e-30, ev_ref->acceleration.norm_m_per_s2());
        const double diff_a = (ev_tv.acceleration.metres_per_second_squared() -
                               ev_ref->acceleration.metres_per_second_squared()).norm();
        CHECK(diff_a <= 1e-13 * a_norm);

        const odl::Mat3 dr_tv = ev_tv.d_state.d_position();
        const odl::Mat3 dr_rf = ev_ref->d_state.d_position();
        const odl::Mat3 dv_tv = *ev_tv.d_state.d_velocity();
        const odl::Mat3 dv_rf = *ev_ref->d_state.d_velocity();
        for (std::size_t i = 0; i < 3; ++i) {
            for (std::size_t j = 0; j < 3; ++j) {
                CHECK(std::abs(dr_tv.r[i][j] - dr_rf.r[i][j]) <= 1e-12 * std::max(1e-30, std::abs(dr_rf.r[i][j])));
                CHECK(std::abs(dv_tv.r[i][j] - dv_rf.r[i][j]) <= 1e-13 * std::max(1e-30, std::abs(dv_rf.r[i][j])));
            }
        }
        auto dp_tv = ev_tv.d_parameters.column(cd_id);
        auto dp_rf = ev_ref->d_parameters.column(cd_id);
        REQUIRE(dp_tv.has_value());
        REQUIRE(dp_rf.has_value());
        CHECK((*dp_tv - *dp_rf).norm() <= 1e-13 * std::max(1e-30, dp_rf->norm()));
        REQUIRE(ev_tv.provenance.has_value());
        REQUIRE(ev_ref->provenance.has_value());
        CHECK(ev_tv.provenance->source_id == ev_ref->provenance->source_id);
        CHECK(ev_tv.provenance->source_sha256 == ev_ref->provenance->source_sha256);
        CHECK(ev_tv.provenance->verified_against_issuer == ev_ref->provenance->verified_against_issuer);
    }

    // MemoizedForce unit test: 0-ULP cache hit on identical inputs, miss on t/r/v/c_d change, never caches errors.
    class CountingForce final : public odl::dyn::Force {
    public:
        explicit CountingForce(odl::dyn::ParameterId pid) : pid_(pid), consumes_{pid} {}
        mutable int calls = 0;
        mutable bool fail_next = false;
        [[nodiscard]] odl::dyn::ForceId id() const override { return odl::dyn::ForceId{"cnt"}; }
        [[nodiscard]] const std::vector<odl::dyn::ParameterId>& consumes() const override { return consumes_; }
        [[nodiscard]] odl::Result<odl::dyn::ForceEvaluation, odl::dyn::DynError>
        accel(const odl::time::Epoch&, const odl::frames::Position<odl::frames::Frame::GCRS>& r,
              const odl::Vec3&, const odl::dyn::ParameterSet& p, const odl::dyn::ParameterRegistry& rg) const override {
            ++calls;
            if (fail_next) {
                fail_next = false;
                return odl::err(odl::dyn::DynError{"TEST-F-001", "forced error"});
            }
            auto v = p.value(pid_);
            if (!v) return odl::err(v.error());
            odl::dyn::ParameterJacobian dp(rg);
            REQUIRE(dp.set_column(pid_, r.metres()).has_value());
            return odl::dyn::ForceEvaluation{
                odl::frames::Acceleration<odl::frames::Frame::GCRS>{(*v) * r.metres()},
                odl::dyn::StateJacobian::with_velocity(odl::Mat3::identity(), odl::Mat3{}),
                std::move(dp), std::nullopt};
        }
    private:
        odl::dyn::ParameterId pid_;
        std::vector<odl::dyn::ParameterId> consumes_;
    };
    auto raw = std::make_shared<CountingForce>(cd_id);
    MemoizedForce mem(raw);
    auto m1 = mem.accel(t_storm, r_m, v_m_s, params, reg);
    auto m2 = mem.accel(t_storm, r_m, v_m_s, params, reg);
    REQUIRE(m1.has_value());
    REQUIRE(m2.has_value());
    CHECK(raw->calls == 1);
    CHECK(m1->acceleration.metres_per_second_squared().x == m2->acceleration.metres_per_second_squared().x);
    CHECK(m1->acceleration.metres_per_second_squared().y == m2->acceleration.metres_per_second_squared().y);
    CHECK(m1->acceleration.metres_per_second_squared().z == m2->acceleration.metres_per_second_squared().z);
    CHECK(mem.accel(t_quiet, r_m, v_m_s, params, reg).has_value());
    CHECK(raw->calls == 2);
    const odl::frames::Position<odl::frames::Frame::GCRS> r_m2{r_m.metres() + odl::Vec3{1.0, 0.0, 0.0}};
    CHECK(mem.accel(t_quiet, r_m2, v_m_s, params, reg).has_value());
    CHECK(raw->calls == 3);
    CHECK(mem.accel(t_quiet, r_m2, v_m_s + odl::Vec3{0.0, 1.0, 0.0}, params, reg).has_value());
    CHECK(raw->calls == 4);
    CHECK(mem.accel(t_quiet, r_m2, v_m_s + odl::Vec3{0.0, 1.0, 0.0}, p0, reg).has_value());
    CHECK(raw->calls == 5);
    raw->fail_next = true;
    CHECK_FALSE(mem.accel(t_storm, r_m2, v_m_s, p0, reg).has_value());
    CHECK(raw->calls == 6);
    CHECK(mem.accel(t_storm, r_m2, v_m_s, p0, reg).has_value());
    CHECK(raw->calls == 7);
}

TEST_CASE("HARN-A-021  LightSail-2 observations, chronological sorting, cluster4d window, CPF seed, and refusals",
          "[harness][slr][real]") {
    const SlrWorld& w = hfx::slr_world();
    const auto leaps = odl::time::LeapTable::parse(
        hfx::slurp(ODL_H_LEAP_SECOND_FILE), odl::time::LeapProvenance{"IERS", "", ""});
    REQUIRE(leaps.has_value());

    const std::vector<std::string> crds{
        hfx::slurp(ODL_H_LS2_NP_201908), hfx::slurp(ODL_H_LS2_NP_201909)};

    auto all = read_lightsail2_observations(w, crds);
    REQUIRE(all.has_value());
    CHECK(all->total_passes == 9);
    CHECK(all->total_observations == 25);
    CHECK(all->kept_observations == 25);
    CHECK_FALSE(all->any_post_seismic_override);
    for (std::size_t i = 1; i < all->observations.size(); ++i) {
        CHECK(all->observations[i].epoch.difference(all->observations[i - 1].epoch).to_seconds() > 0.0);
    }
    for (const auto& ob : all->observations) {
        CHECK(ob.site.sod.sod() == 70900513L);
    }

    const auto win_start = utc_epoch(*leaps, 2019, 8, 31, 0, 0, 0.0);
    const auto win_end = utc_epoch(*leaps, 2019, 9, 4, 0, 0, 0.0);
    auto c4d = read_lightsail2_observations(w, crds, std::make_pair(win_start, win_end));
    REQUIRE(c4d.has_value());
    CHECK(c4d->kept_observations == 15);

    const auto t0 = utc_epoch(*leaps, 2019, 9, 2, 9, 18, 0.0);
    auto seed = cpf_seed_state(w, hfx::slurp(ODL_H_LS2_CPF_190831), t0);
    REQUIRE(seed.has_value());
    const double r_km = odl::km_from_metres(std::sqrt((*seed)[0] * (*seed)[0] + (*seed)[1] * (*seed)[1] + (*seed)[2] * (*seed)[2]));
    const double v_km_s = odl::km_from_metres(std::sqrt((*seed)[3] * (*seed)[3] + (*seed)[4] * (*seed)[4] + (*seed)[5] * (*seed)[5]));
    CHECK(r_km > 7050.0);
    CHECK(r_km < 7150.0);
    CHECK(v_km_s > 7.3);
    CHECK(v_km_s < 7.7);

    // Refusal: wrong ILRS ID in CRD -> MEAS-F-007
    std::string bad_id = hfx::slurp(ODL_H_LS2_NP_201908);
    const std::size_t pos = bad_id.find("1903629");
    REQUIRE(pos != std::string::npos);
    bad_id.replace(pos, 7, "9999999");
    auto r_bad_id = read_lightsail2_observations(w, {bad_id});
    REQUIRE_FALSE(r_bad_id.has_value());
    CHECK(r_bad_id.error().id == "MEAS-F-007");

    // Refusal: CPF out-of-range epoch -> HARN-F-033
    const auto t_oob = utc_epoch(*leaps, 2019, 9, 10, 0, 0, 0.0);
    auto r_oob = cpf_seed_state(w, hfx::slurp(ODL_H_LS2_CPF_190831), t_oob);
    REQUIRE_FALSE(r_oob.has_value());
    CHECK(r_oob.error().id == "HARN-F-033");
}

TEST_CASE("HARN-A-022  Full nonlinear 8-parameter SLR range Jacobian central FD check on 2019-09-03 double-session passes",
          "[harness][slr][jacobian]") {
    const SlrWorld& w = hfx::slr_world();
    const auto leaps = odl::time::LeapTable::parse(
        hfx::slurp(ODL_H_LEAP_SECOND_FILE), odl::time::LeapProvenance{"IERS", "", ""});
    REQUIRE(leaps.has_value());
    const std::vector<std::string> crds{
        hfx::slurp(ODL_H_LS2_NP_201908), hfx::slurp(ODL_H_LS2_NP_201909)};
    const auto win_start = utc_epoch(*leaps, 2019, 9, 3, 0, 0, 0.0);
    const auto win_end = utc_epoch(*leaps, 2019, 9, 4, 0, 0, 0.0);
    auto obs = read_lightsail2_observations(w, crds, std::make_pair(win_start, win_end));
    REQUIRE(obs.has_value());
    REQUIRE(obs->observations.size() == 6);

    const std::string cpf_text = hfx::slurp(ODL_H_LS2_CPF_190831);
    const double steps[8] = {1.0, 1.0, 1.0, 1e-3, 1e-3, 1e-3, 1e-2, 1e-2};
    const double rel_tol[8] = {1e-5, 1e-5, 1e-5, 1e-5, 1e-5, 1e-5, 1e-4, 1e-5};

    struct SubCheck {
        const char* label;
        odl::time::Epoch t0;
        double tol;
    };
    const SubCheck checks[] = {
        {"bidirectional", utc_epoch(*leaps, 2019, 9, 3, 20, 47, 0.0), 1e-12},
        {"sunlit_25m", utc_epoch(*leaps, 2019, 9, 3, 21, 10, 0.0), 1e-12},
    };

    for (const auto& sc : checks) {
        auto seed = cpf_seed_state(w, cpf_text, sc.t0);
        REQUIRE(seed.has_value());
        std::vector<double> theta(seed->begin(), seed->end());
        theta.push_back(1.1);
        theta.push_back(0.5);

        SlrFitOptions opt;
        opt.model = SlrModelKind::Joint;
        opt.gravity_degree = 36;
        opt.ocean_tide_degree = 12;
        opt.integrator_tolerance = sc.tol;

        auto analytic = evaluate_slr_model(w, *obs, sc.t0, theta, opt, true);
        REQUIRE(analytic.has_value());
        REQUIRE(analytic->jacobian.size() == 6 * 8);

        for (std::size_t j = 0; j < 8; ++j) {
            std::vector<double> tp = theta, tm = theta;
            tp[j] += steps[j];
            tm[j] -= steps[j];
            auto ep = evaluate_slr_model(w, *obs, sc.t0, tp, opt, false);
            auto em = evaluate_slr_model(w, *obs, sc.t0, tm, opt, false);
            REQUIRE(ep.has_value());
            REQUIRE(em.has_value());
            for (std::size_t k = 0; k < 6; ++k) {
                const double fd = -(ep->residuals_m[k] - em->residuals_m[k]) / (2.0 * steps[j]);
                const double an = analytic->jacobian[k * 8 + j];
                const double scale = std::max(1.0, std::abs(an));
                INFO("subcheck=" << sc.label << " obs=" << k << " param=" << j << " an=" << an << " fd=" << fd);
                CHECK(std::abs(an - fd) <= rel_tol[j] * scale + 1e-6);
            }
        }
    }
}

TEST_CASE("HARN-A-023  Live cluster4d LightSail-2 SLR fit (joint 8-param gated)",
          "[harness][slr][real][gate]") {
    const SlrWorld& w = hfx::slr_world();
    const auto leaps = odl::time::LeapTable::parse(
        hfx::slurp(ODL_H_LEAP_SECOND_FILE), odl::time::LeapProvenance{"IERS", "", ""});
    REQUIRE(leaps.has_value());
    const std::vector<std::string> crds{
        hfx::slurp(ODL_H_LS2_NP_201908), hfx::slurp(ODL_H_LS2_NP_201909)};
    const auto win_start = utc_epoch(*leaps, 2019, 8, 31, 0, 0, 0.0);
    const auto win_end = utc_epoch(*leaps, 2019, 9, 4, 0, 0, 0.0);
    auto obs = read_lightsail2_observations(w, crds, std::make_pair(win_start, win_end));
    REQUIRE(obs.has_value());
    REQUIRE(obs->observations.size() == 15);

    const auto t0 = utc_epoch(*leaps, 2019, 9, 2, 9, 18, 0.0);
    auto seed = cpf_seed_state(w, hfx::slurp(ODL_H_LS2_CPF_190831), t0);
    REQUIRE(seed.has_value());

    SlrFitOptions opt;
    opt.model = SlrModelKind::Joint;
    opt.gravity_degree = 36;
    opt.ocean_tide_degree = 12;
    opt.integrator_tolerance = 1e-9;
    opt.lm_tau = 1e-8;
    opt.lm_step_tolerance = 1e-8;
    opt.start_cd = 1.1;
    opt.start_srp_scale = 0.5;
    auto r = fit_slr_campaign(w, *obs, t0, *seed, opt);
    REQUIRE(r.has_value());

    std::printf(
        "\n[HARN-A-023 joint] status=%s cos=%.6g passes=%zu (acc=%zu rej=%zu) N=%zu nu=%td "
        "RMS_N_start=%.3f m RMS_N=%.3f m (S-01=57.177) RMS_nu=%.3f m start/end=%.2f "
        "A*C_R/m=%.6f m^2/kg (S-02=3.362537) C_D*A/m=%.6f m^2/kg (c_d=%.4f) "
        "rho=%.6f cond_est=%.3e cov=%s ellipse=(%.6f, %.6f, %.4f rad) min_nu=%.4f\n",
        r->status.c_str(), r->gradient_cosine, r->passes, r->accepted, r->rejected,
        r->observations, r->degrees_of_freedom,
        r->rms_n_start_m, r->rms_n_m, r->rms_nu_m, r->start_over_end(),
        r->a_cr_over_m, r->cd_a_over_m, r->cd_eff,
        r->correlation_cd_srp, r->condition_estimate, r->covariance_status.c_str(),
        r->ellipse_semi_major, r->ellipse_semi_minor, r->ellipse_angle_rad, r->min_shadow_nu);

    CHECK((r->converged || (r->status == "stalled" && r->rms_n_m <= 57.177)));
    CHECK(r->start_over_end() >= 100.0);
    CHECK(r->rms_n_m <= 57.177);
    CHECK(std::isfinite(r->a_cr_over_m));
    CHECK(r->a_cr_over_m > 0.0);
    CHECK(std::isfinite(r->cd_a_over_m));
    CHECK(r->cd_a_over_m > 0.0);
    CHECK(r->covariance_status == "ok");
    CHECK(std::isfinite(r->correlation_cd_srp));
    CHECK(std::abs(r->correlation_cd_srp) < 1.0);
    CHECK(r->ellipse_semi_major > 0.0);
    CHECK(r->ellipse_semi_minor > 0.0);
}
