// optical_campaign_tests.cpp — L8 step 3 (`HARN-A-030..033`): ACS3 SeeSat-L IOD observations, Horizons seed, aberration check, Jacobian FD, and live fit.

#include "harness_fixture.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <odl/core/units.hpp>
#include <odl/harness/optical_campaign.hpp>
#include <odl/io/iod.hpp>
#include <odl/measmod/angles.hpp>
#include <odl/measmod/registry.hpp>
#include <odl/time/epoch.hpp>
#include <odl/time/leap_table.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

using namespace odl::harness;
using Catch::Matchers::WithinAbs;

namespace {

constexpr double kDegToRad = 0.0174532925199432957692;
constexpr double kRadToArcsec = 206264.8062470963551565;

odl::time::Epoch epoch_of(const odl::time::LeapTable& leaps,
                          odl::time::TimeScale scale,
                          int y, int mo, int d, int h, int mi, double s) {
    auto ep = odl::time::Epoch::from_calendar(scale, odl::time::Calendar{y, mo, d, h, mi, s}, leaps);
    REQUIRE(ep.has_value());
    return *ep;
}

}  // namespace

TEST_CASE("HARN-A-030  ACS3 74-line IOD parse, round-trip, Leiden 4353 registry, and measmod refusals",
          "[harness][optical][iod]") {
    const OpticalWorld& w = hfx::optical_world();

    auto reg = make_leiden_4353_registry();
    REQUIRE(reg.has_value());
    CHECK(reg->size() == 1);
    auto s4353 = reg->site(odl::measmod::OpticalStationNumber{4353});
    REQUIRE(s4353.has_value());
    CHECK_THAT(s4353->location.latitude_rad, WithinAbs(52.15412 * kDegToRad, 1e-12));
    CHECK_THAT(s4353->location.longitude_rad, WithinAbs(4.49081 * kDegToRad, 1e-12));
    CHECK_THAT(s4353->location.height_m, WithinAbs(0.0, 1e-12));
    CHECK(s4353->citation.find("0175.html") != std::string::npos);
    CHECK(s4353->citation.find("2a950db84a5f784edf89ea457d23320ca53de27e32cb168233017235757a9676") != std::string::npos);

    const odl::Vec3 r4353 = geodetic_to_itrs_wgs84_m(s4353->location);
    CHECK_THAT(r4353.x, WithinAbs(3909393.713855, 1e-2));
    CHECK_THAT(r4353.y, WithinAbs(307045.031797, 1e-2));
    CHECK_THAT(r4353.z, WithinAbs(5013342.982580, 1e-2));
    const odl::Vec3 rpole = geodetic_to_itrs_wgs84_m(odl::measmod::Geodetic{90.0 * kDegToRad, 0.0, 0.0});
    CHECK_THAT(rpole.x, WithinAbs(0.0, 1e-2));
    CHECK_THAT(rpole.y, WithinAbs(0.0, 1e-2));
    CHECK_THAT(rpole.z, WithinAbs(6356752.314245, 1e-2));

    const std::string iod_text = hfx::slurp(ODL_H_ACS3_IOD_20240503);
    auto obs = read_acs3_iod_observations(
        w, iod_text, *reg, odl::measmod::AngleReduction::Astrometric);
    REQUIRE(obs.has_value());
    CHECK(obs->matching_lines == 74);
    REQUIRE(obs->observations.size() == 74);

    for (std::size_t i = 0; i < obs->observations.size(); ++i) {
        const auto& rec = obs->observations[i];
        auto written = odl::io::write_iod(rec.iod);
        REQUIRE(written.has_value());
        auto reparsed = odl::io::read_iod(*written);
        REQUIRE(reparsed.has_value());
        CHECK(*reparsed == rec.iod);
        CHECK(rec.angle.site.number.value == 4353);
        REQUIRE(rec.time_uncertainty_s.has_value());
        CHECK_THAT(*rec.time_uncertainty_s, WithinAbs(0.05, 1e-12));
        REQUIRE(rec.pos_uncertainty_rad.has_value());
        CHECK_THAT(*rec.pos_uncertainty_rad * kRadToArcsec, WithinAbs(36.0, 1e-9));
        REQUIRE(rec.visual_magnitude.has_value());
        CHECK(*rec.visual_magnitude >= 7.5);
        CHECK(*rec.visual_magnitude <= 11.4);
        if (i > 0) {
            CHECK(rec.angle.epoch.difference(obs->observations[i - 1].angle.epoch).to_seconds() > 0.0);
        }
    }

    const double span_s = obs->observations.back().angle.epoch.difference(
        obs->observations.front().angle.epoch).to_seconds();
    CHECK_THAT(span_s, WithinAbs(4.439, 0.002));  // NOT-A-UNIT-CROSSING: pass arc span tolerance 2 ms

    // Refusal 1: unknown station 9999 -> MEAS-F-005
    odl::measmod::OpticalRegistry reg_other;
    REQUIRE(reg_other.add(odl::measmod::OpticalStationNumber{9999}, 0.0, 0.0, 0.0, "test site 9999").has_value());
    auto r_unk = read_acs3_iod_observations(
        w, iod_text, reg_other, odl::measmod::AngleReduction::Astrometric);
    REQUIRE_FALSE(r_unk.has_value());
    CHECK(r_unk.error().id == "MEAS-F-005");

    // Refusal 2: blank citation -> MEAS-F-006
    odl::measmod::OpticalRegistry reg_blank;
    auto r_blank = reg_blank.add(odl::measmod::OpticalStationNumber{4353}, 0.0, 0.0, 0.0, "   ");
    REQUIRE_FALSE(r_blank.has_value());
    CHECK(r_blank.error().id == "MEAS-F-006");

    // Refusal 3: ApparentRefracted on RaDec -> MEAS-F-015
    auto r_app = read_acs3_iod_observations(
        w, iod_text, *reg, odl::measmod::AngleReduction::ApparentRefracted);
    REQUIRE_FALSE(r_app.has_value());
    CHECK(r_app.error().id == "MEAS-F-015");
}

TEST_CASE("HARN-A-031  Horizons ACS3 seed and Astrometric vs Geometric annual-aberration comparison",
          "[harness][optical][aberration]") {
    const OpticalWorld& w = hfx::optical_world();
    auto reg = make_leiden_4353_registry();
    REQUIRE(reg.has_value());

    const auto t0 = epoch_of(w.leaps(), odl::time::TimeScale::TDB, 2024, 5, 3, 22, 13, 0.0);
    const std::string hz_text = hfx::slurp(ODL_H_ACS3_HORIZONS_20240503);
    auto seed = horizons_seed_state(w, hz_text, t0);
    REQUIRE(seed.has_value());

    // Exact match to Horizons 22:13:00.0000 TDB record converted via metres_from_km
    CHECK_THAT((*seed)[0], WithinAbs(odl::metres_from_km(-4.385269018502820E+03), 1e-6));
    CHECK_THAT((*seed)[2], WithinAbs(odl::metres_from_km(5.861443088902184E+03), 1e-6));

    // Refusal when requested epoch is outside table
    const auto t_oob = epoch_of(w.leaps(), odl::time::TimeScale::TDB, 2024, 5, 3, 22, 20, 0.0);
    auto r_oob = horizons_seed_state(w, hz_text, t_oob);
    REQUIRE_FALSE(r_oob.has_value());
    CHECK(r_oob.error().id == "HARN-F-042");

    const std::string iod_text = hfx::slurp(ODL_H_ACS3_IOD_20240503);
    auto obs_astro = read_acs3_iod_observations(
        w, iod_text, *reg, odl::measmod::AngleReduction::Astrometric);
    auto obs_geom = read_acs3_iod_observations(
        w, iod_text, *reg, odl::measmod::AngleReduction::Geometric);
    REQUIRE(obs_astro.has_value());
    REQUIRE(obs_geom.has_value());
    CHECK(obs_astro->observations[0].angle.reduction == odl::measmod::AngleReduction::Astrometric);
    CHECK(obs_geom->observations[0].angle.reduction == odl::measmod::AngleReduction::Geometric);

    const std::vector<double> theta0(seed->begin(), seed->end());
    OpticalFitOptions opt_astro;
    opt_astro.model = OpticalModelKind::State6;
    opt_astro.reduction = odl::measmod::AngleReduction::Astrometric;

    OpticalFitOptions opt_geom = opt_astro;
    opt_geom.reduction = odl::measmod::AngleReduction::Geometric;

    auto ev_astro = evaluate_optical_model(w, *obs_astro, t0, theta0, opt_astro, false);
    auto ev_geom = evaluate_optical_model(w, *obs_geom, t0, theta0, opt_geom, false);
    REQUIRE(ev_astro.has_value());
    REQUIRE(ev_geom.has_value());

    CHECK(ev_astro->mean_aberration_shift_arcsec >= 5.0);
    CHECK(ev_astro->mean_aberration_shift_arcsec <= 22.0);
    CHECK_THAT(ev_geom->mean_aberration_shift_arcsec, WithinAbs(0.0, 1e-12));
    CHECK(ev_astro->rms_2d_arcsec < 500.0);
    CHECK(ev_astro->rms_2d_arcsec < ev_geom->rms_2d_arcsec);

    std::printf(
        "\n[HARN-A-031 pre-fit] astrometric_RMS_2D=%.4f arcsec geometric_RMS_2D=%.4f arcsec "
        "mean_aberr_shift=%.4f arcsec (geom=%.4f)\n",
        ev_astro->rms_2d_arcsec, ev_geom->rms_2d_arcsec,
        ev_astro->mean_aberration_shift_arcsec, ev_geom->mean_aberration_shift_arcsec);
    std::fflush(stdout);
}

TEST_CASE("HARN-A-032  Full nonlinear optical Jacobian central FD check (State6 on 6-obs subset + State6Srp sensitivity)",
          "[harness][optical][jacobian]") {
    const OpticalWorld& w = hfx::optical_world();
    auto reg = make_leiden_4353_registry();
    REQUIRE(reg.has_value());

    const auto t0 = epoch_of(w.leaps(), odl::time::TimeScale::TDB, 2024, 5, 3, 22, 13, 0.0);
    auto seed = horizons_seed_state(w, hfx::slurp(ODL_H_ACS3_HORIZONS_20240503), t0);
    REQUIRE(seed.has_value());

    auto full_obs = read_acs3_iod_observations(
        w, hfx::slurp(ODL_H_ACS3_IOD_20240503), *reg, odl::measmod::AngleReduction::Astrometric);
    REQUIRE(full_obs.has_value());
    REQUIRE(full_obs->observations.size() == 74);

    // 1. State6 analytic vs central FD across 6 observations spanning the full 4.44 s pass
    OpticalObservationSet subset;
    for (std::size_t idx : {0u, 14u, 28u, 42u, 56u, 73u}) {
        subset.observations.push_back(full_obs->observations[idx]);
    }
    subset.matching_lines = subset.observations.size();

    const std::vector<double> theta6(seed->begin(), seed->end());
    OpticalFitOptions opt6;
    opt6.model = OpticalModelKind::State6;
    opt6.reduction = odl::measmod::AngleReduction::Astrometric;

    auto ev6 = evaluate_optical_model(w, subset, t0, theta6, opt6, true);
    REQUIRE(ev6.has_value());

    const double steps6[6] = {10.0, 10.0, 10.0, 1.0, 1.0, 1.0};
    double max_rel_state = 0.0;
    for (std::size_t j = 0; j < 6; ++j) {
        std::vector<double> tp = theta6;
        std::vector<double> tm = theta6;
        tp[j] += steps6[j];
        tm[j] -= steps6[j];
        auto ep = evaluate_optical_model(w, subset, t0, tp, opt6, false);
        auto em = evaluate_optical_model(w, subset, t0, tm, opt6, false);
        REQUIRE(ep.has_value());
        REQUIRE(em.has_value());
        for (std::size_t r = 0; r < ep->residuals_rad.size(); ++r) {
            // residual = observed - modelled => d(modelled)/d(theta) = -(res_p - res_m) / (2h)
            const double fd = -(ep->residuals_rad[r] - em->residuals_rad[r]) / (2.0 * steps6[j]);
            const double an = ev6->jacobian[r * 6 + j];
            if (std::abs(fd) > 1e-11 || std::abs(an) > 1e-11) {
                const double rel = std::abs(an - fd) / std::max(std::abs(fd), 1e-12);
                if (rel > max_rel_state) max_rel_state = rel;
                INFO("row=" << r << " col=" << j << " an=" << an << " fd=" << fd << " rel=" << rel);
                CHECK(rel <= 1e-5);
            }
        }
    }

    // 2. State6Srp 7th column sensitivity S(t_e) check on a 10-minute sunlit forward arc
    // Construct a synthetic UTC observation at t_syn = 2024-05-03 22:23:00.000 UTC (~10 min forward of t0, sunlit over May Arctic cap)
    OpticalObservationSet syn;
    auto rec0 = full_obs->observations[0];
    const auto t_syn = epoch_of(w.leaps(), odl::time::TimeScale::UTC, 2024, 5, 3, 22, 23, 0.0);
    rec0.angle.epoch = t_syn;
    syn.observations.push_back(rec0);
    syn.matching_lines = 1;

    std::vector<double> theta7(seed->begin(), seed->end());
    theta7.push_back(1.0);
    OpticalFitOptions opt7;
    opt7.model = OpticalModelKind::State6Srp;
    opt7.reduction = odl::measmod::AngleReduction::Astrometric;
    opt7.area_m2 = 80.0;
    opt7.mass_kg = 16.0;
    opt7.fixed_cd = 0.0;

    auto ev7 = evaluate_optical_model(w, syn, t0, theta7, opt7, true);
    REQUIRE(ev7.has_value());
    REQUIRE(ev7->min_shadow_nu > 0.5);

    const double h_srp = 0.1;
    std::vector<double> tp7 = theta7;
    std::vector<double> tm7 = theta7;
    tp7[6] += h_srp;
    tm7[6] -= h_srp;
    auto ep7 = evaluate_optical_model(w, syn, t0, tp7, opt7, false);
    auto em7 = evaluate_optical_model(w, syn, t0, tm7, opt7, false);
    REQUIRE(ep7.has_value());
    REQUIRE(em7.has_value());

    double max_srp_col = 0.0;
    double max_rel_srp = 0.0;
    for (std::size_t r = 0; r < 2; ++r) {
        const double fd = -(ep7->residuals_rad[r] - em7->residuals_rad[r]) / (2.0 * h_srp);
        const double an = ev7->jacobian[r * 7 + 6];
        max_srp_col = std::max(max_srp_col, std::abs(an));
        if (std::abs(fd) > 1e-11 || std::abs(an) > 1e-11) {
            const double rel = std::abs(an - fd) / std::max(std::abs(fd), 1e-12);
            if (rel > max_rel_srp) max_rel_srp = rel;
            INFO("srp row=" << r << " an=" << an << " fd=" << fd << " rel=" << rel);
            CHECK(rel <= 1e-4);
        }
    }
    CHECK(max_srp_col > 1e-8);

    std::printf(
        "\n[HARN-A-032 jacobian] state6_max_rel=%.3e state6srp_col6_max=%.3e srp_max_rel=%.3e shadow_nu=%.4f\n",
        max_rel_state, max_srp_col, max_rel_srp, ev7->min_shadow_nu);
    std::fflush(stdout);
}

TEST_CASE("HARN-A-033  Live sparse single-site ACS3 Leiden 4353 State6 Astrometric optical fit",
          "[harness][optical][fit]") {
    const OpticalWorld& w = hfx::optical_world();
    auto reg = make_leiden_4353_registry();
    REQUIRE(reg.has_value());

    const auto t0 = epoch_of(w.leaps(), odl::time::TimeScale::TDB, 2024, 5, 3, 22, 13, 0.0);
    auto seed = horizons_seed_state(w, hfx::slurp(ODL_H_ACS3_HORIZONS_20240503), t0);
    REQUIRE(seed.has_value());

    auto obs = read_acs3_iod_observations(
        w, hfx::slurp(ODL_H_ACS3_IOD_20240503), *reg, odl::measmod::AngleReduction::Astrometric);
    REQUIRE(obs.has_value());
    REQUIRE(obs->observations.size() == 74);

    OpticalFitOptions opt;
    opt.model = OpticalModelKind::State6;
    opt.reduction = odl::measmod::AngleReduction::Astrometric;

    auto r = fit_optical_campaign(w, *obs, t0, *seed, opt);
    REQUIRE(r.has_value());

    std::printf(
        "\n[HARN-A-033 astrometric state6] status=%s cos=%.6g passes=%zu (acc=%zu rej=%zu) "
        "N=%zu (rows=%zu) nu=%td RMS_2D_start=%.4f RMS_2D=%.4f (O-01=26.14) RMS_1D=%.4f RMS_nu=%.4f "
        "RMS_ra_cos_dec=%.4f RMS_dec=%.4f max_psi=%.4f aberr_shift=%.4f "
        "cond_start=%.6e sigma_los_start_m=%.2f sigma_trans_start_m=%.2f "
        "cond_est=%.6e cond_jacobi=%.6e cov=%s sigma_los_m=%.2f sigma_transverse_m=%.2f\n",
        r->status.c_str(), r->gradient_cosine, r->passes, r->accepted, r->rejected,
        r->observations, r->scalar_rows, r->degrees_of_freedom,
        r->rms_2d_start_arcsec, r->rms_2d_arcsec, r->rms_1d_arcsec, r->rms_nu_arcsec,
        r->rms_ra_cos_dec_arcsec, r->rms_dec_arcsec, r->max_psi_arcsec,
        r->mean_aberration_shift_arcsec,
        r->condition_estimate_start, r->sigma_los_start_m, r->sigma_transverse_start_m,
        r->condition_estimate, r->condition_estimate_jacobi,
        r->covariance_status.c_str(), r->sigma_los_m, r->sigma_transverse_m);
    std::fflush(stdout);

    CHECK(r->converged);
    CHECK((r->converged || (r->status == "stalled" && r->rms_2d_arcsec <= 26.14)));
    CHECK(r->rms_2d_arcsec <= 26.14);
    CHECK(r->rms_2d_arcsec <= r->rms_2d_start_arcsec);
    CHECK(r->condition_estimate_start >= 1e6);
    CHECK(r->covariance_status_start == "ok");
    CHECK(r->sigma_los_start_m > 10.0 * r->sigma_transverse_start_m);
    CHECK(r->condition_estimate >= 1e6);
    CHECK(r->condition_estimate_jacobi >= 1e6);
    CHECK(r->mean_aberration_shift_arcsec >= 5.0);
    CHECK(r->mean_aberration_shift_arcsec <= 22.0);
}
