// odl_campaign_optical.cpp — L8 step 3 CLI for ACS3 sparse single-site optical angles campaign.

#include <odl/harness/optical_campaign.hpp>
#include <odl/time/epoch.hpp>

#include <cmath>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <optional>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace {

std::optional<std::string> slurp(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return std::nullopt;
    std::ostringstream os;
    os << f.rdbuf();
    return os.str();
}

void print_usage() {
    std::cerr << "usage: odl_campaign_optical --iod <path> --horizons <path> "
              << "--c04 <path> --leap <path> --de440s <path> --gm <path> "
              << "--egm2008 <path> --fes2004 <path> --gfz <path> --drao <path> "
              << "--cache-root <path> [--reduction astrometric|geometric|both] "
              << "[--model state6|state6-srp] [--gravity-degree N] [--ocean-tide-degree N] "
              << "[--area m2] [--mass kg] [--fixed-cd val] [--tol val] [--tau val] "
              << "[--step-tol val] [--grad-cos val] [--out path]\n";
}

bool parse_strict_int(const std::string& s, int& out) {
    if (s.empty()) return false;
    try {
        std::size_t idx = 0;
        const int v = std::stoi(s, &idx);
        if (idx != s.size()) return false;
        out = v;
        return true;
    } catch (...) {
        return false;
    }
}

bool parse_strict_double(const std::string& s, double& out) {
    if (s.empty()) return false;
    try {
        std::size_t idx = 0;
        const double v = std::stod(s, &idx);
        if (idx != s.size()) return false;
        out = v;
        return true;
    } catch (...) {
        return false;
    }
}

struct CliArgs {
    std::string iod;
    std::string horizons;
    odl::harness::OpticalWorldPaths world;
    std::string reduction = "both";
    std::string model = "state6";
    int gravity_degree = 36;
    int ocean_tide_degree = 12;
    double area_m2 = 0.06;
    double mass_kg = 16.0;
    double fixed_cd = 2.2;
    double tol = 1e-12;
    double tau = 1e-8;
    double step_tol = 1e-8;
    double grad_cos = 1e-6;
    std::string out_path;
};

bool parse_args(int argc, char** argv, CliArgs& a) {
    for (int i = 1; i < argc; ++i) {
        const std::string flag = argv[i];
        auto next = [&](std::string& dst) -> bool {
            if (i + 1 >= argc) return false;
            dst = argv[++i];
            return true;
        };
        if (flag == "--iod") { if (!next(a.iod)) return false; }
        else if (flag == "--horizons") { if (!next(a.horizons)) return false; }
        else if (flag == "--c04") { if (!next(a.world.c04)) return false; }
        else if (flag == "--leap") { if (!next(a.world.leap_seconds)) return false; }
        else if (flag == "--de440s") { if (!next(a.world.de440s)) return false; }
        else if (flag == "--gm") { if (!next(a.world.gm)) return false; }
        else if (flag == "--egm2008") { if (!next(a.world.egm2008)) return false; }
        else if (flag == "--fes2004") { if (!next(a.world.fes2004)) return false; }
        else if (flag == "--gfz") { if (!next(a.world.gfz)) return false; }
        else if (flag == "--drao") { if (!next(a.world.drao)) return false; }
        else if (flag == "--cache-root") { if (!next(a.world.cache_root)) return false; }
        else if (flag == "--reduction") { if (!next(a.reduction)) return false; }
        else if (flag == "--model") { if (!next(a.model)) return false; }
        else if (flag == "--out") { if (!next(a.out_path)) return false; }
        else if (flag == "--gravity-degree") {
            std::string s;
            if (!next(s) || !parse_strict_int(s, a.gravity_degree)) return false;
        } else if (flag == "--ocean-tide-degree") {
            std::string s;
            if (!next(s) || !parse_strict_int(s, a.ocean_tide_degree)) return false;
        } else if (flag == "--area") {
            std::string s;
            if (!next(s) || !parse_strict_double(s, a.area_m2)) return false;
        } else if (flag == "--mass") {
            std::string s;
            if (!next(s) || !parse_strict_double(s, a.mass_kg)) return false;
        } else if (flag == "--fixed-cd") {
            std::string s;
            if (!next(s) || !parse_strict_double(s, a.fixed_cd)) return false;
        } else if (flag == "--tol") {
            std::string s;
            if (!next(s) || !parse_strict_double(s, a.tol)) return false;
        } else if (flag == "--tau") {
            std::string s;
            if (!next(s) || !parse_strict_double(s, a.tau)) return false;
        } else if (flag == "--step-tol") {
            std::string s;
            if (!next(s) || !parse_strict_double(s, a.step_tol)) return false;
        } else if (flag == "--grad-cos") {
            std::string s;
            if (!next(s) || !parse_strict_double(s, a.grad_cos)) return false;
        } else {
            return false;
        }
    }

    if (a.reduction != "astrometric" && a.reduction != "geometric" && a.reduction != "both") return false;
    if (a.model != "state6" && a.model != "state6-srp") return false;
    if (a.gravity_degree < 2 || a.ocean_tide_degree < 0) return false;
    if (!(a.area_m2 > 0.0) || !std::isfinite(a.area_m2)) return false;
    if (!(a.mass_kg > 0.0) || !std::isfinite(a.mass_kg)) return false;
    if (a.fixed_cd < 0.0 || !std::isfinite(a.fixed_cd)) return false;
    if (!(a.tol > 0.0) || !std::isfinite(a.tol)) return false;
    if (!(a.tau > 0.0) || !std::isfinite(a.tau)) return false;
    if (!(a.step_tol >= 0.0) || !std::isfinite(a.step_tol)) return false;
    if (!(a.grad_cos > 0.0) || !std::isfinite(a.grad_cos)) return false;
    if (a.iod.empty() || a.horizons.empty() || a.world.c04.empty() || a.world.leap_seconds.empty() ||
        a.world.de440s.empty() || a.world.gm.empty() || a.world.egm2008.empty() ||
        a.world.fes2004.empty() || a.world.gfz.empty() || a.world.drao.empty() ||
        a.world.cache_root.empty()) {
        return false;
    }
    return true;
}

std::string format_fit(const std::string& label, const odl::harness::OpticalFitOptions& opt, const odl::harness::OpticalFitResult& r) {
    std::ostringstream os;
    os << "[" << label << "] model=" << r.model
       << " reduction=" << r.reduction
       << " deg=" << opt.gravity_degree << " odeg=" << opt.ocean_tide_degree
       << " area=" << opt.area_m2 << " mass=" << opt.mass_kg << " fixed_cd=" << opt.fixed_cd
       << " tol=" << opt.integrator_tolerance
       << " status=" << r.status
       << " cos=" << r.gradient_cosine
       << " converged=" << (r.converged ? "yes" : "no")
       << " passes=" << r.passes << " (acc=" << r.accepted << " rej=" << r.rejected << ")"
       << " N=" << r.observations << " rows=" << r.scalar_rows << " p=" << r.parameters << " nu=" << r.degrees_of_freedom << "\n";
    os.setf(std::ios::fixed);
    os.precision(6);
    os << "  RMS_2D_start=" << r.rms_2d_start_arcsec << " arcsec"
       << " RMS_1D_start=" << r.rms_1d_start_arcsec << " arcsec"
       << " RMS_2D=" << r.rms_2d_arcsec << " arcsec (O-01=26.140000 arcsec)"
       << " RMS_1D=" << r.rms_1d_arcsec << " arcsec"
       << " RMS_nu=" << r.rms_nu_arcsec << " arcsec"
       << " start/end=" << r.start_over_end() << "\n";
    os << "  RMS_ra_cos_dec=" << r.rms_ra_cos_dec_arcsec << " arcsec"
       << " RMS_dec=" << r.rms_dec_arcsec << " arcsec"
       << " max_psi=" << r.max_psi_arcsec << " arcsec"
       << " mean_aberr_shift=" << r.mean_aberration_shift_arcsec << " arcsec"
       << " srp_scale=" << r.srp_scale
       << " min_shadow_nu=" << r.min_shadow_nu << "\n";
    os.unsetf(std::ios::floatfield);
    os.precision(6);
    os << "  seed_cov=" << r.covariance_status_start
       << " cond_start=" << r.condition_estimate_start
       << " cond_jacobi_start=" << r.condition_estimate_jacobi_start
       << " sigma_los_start_m=" << r.sigma_los_start_m
       << " sigma_trans_start_m=" << r.sigma_transverse_start_m << "\n";
    os << "  cov=" << r.covariance_status
       << " cond_est=" << r.condition_estimate
       << " cond_upper=" << r.ne_condition_upper
       << " cond_jacobi=" << r.condition_estimate_jacobi
       << " sigma_los_m=" << r.sigma_los_m
       << " sigma_transverse_m=" << r.sigma_transverse_m
       << " sigma_r_m=" << r.sigma_r_m
       << " sigma_v_m_s=" << r.sigma_v_m_s << "\n";
    return os.str();
}

bool meets_criteria(const odl::harness::OpticalFitResult& r) {
    const bool clean_stop = r.converged || (r.status == "stalled" && r.rms_2d_arcsec <= 26.14);
    return clean_stop &&
           std::isfinite(r.rms_2d_arcsec) &&
           r.rms_2d_arcsec <= 26.14 &&
           r.rms_2d_arcsec <= r.rms_2d_start_arcsec &&
           r.condition_estimate >= 1e6 &&
           r.condition_estimate_jacobi >= 1e6;
}

}  // namespace

int main(int argc, char** argv) {
    CliArgs args;
    if (!parse_args(argc, argv, args)) {
        print_usage();
        return 2;
    }

    auto world = odl::harness::OpticalWorld::load(args.world);
    if (!world) {
        std::cerr << "OpticalWorld::load failed: " << world.error().id << " " << world.error().message << "\n";
        return 2;
    }

    auto reg = odl::harness::make_leiden_4353_registry();
    if (!reg) {
        std::cerr << "make_leiden_4353_registry failed: " << reg.error().id << " " << reg.error().message << "\n";
        return 2;
    }

    auto iod_text = slurp(args.iod);
    if (!iod_text) {
        std::cerr << "cannot read IOD file: " << args.iod << "\n";
        return 2;
    }
    auto hz_text = slurp(args.horizons);
    if (!hz_text) {
        std::cerr << "cannot read Horizons file: " << args.horizons << "\n";
        return 2;
    }

    const auto t0 = odl::time::Epoch::from_calendar(
        odl::time::TimeScale::TDB, odl::time::Calendar{2024, 5, 3, 22, 13, 0.0}, (*world)->leaps());
    if (!t0) {
        std::cerr << "t0 construction failed\n";
        return 1;
    }

    auto seed = odl::harness::horizons_seed_state(**world, *hz_text, *t0);
    if (!seed) {
        std::cerr << "horizons_seed_state failed: " << seed.error().id << " " << seed.error().message << "\n";
        return 2;
    }

    std::vector<odl::measmod::AngleReduction> reductions;
    if (args.reduction == "astrometric") {
        reductions.push_back(odl::measmod::AngleReduction::Astrometric);
    } else if (args.reduction == "geometric") {
        reductions.push_back(odl::measmod::AngleReduction::Geometric);
    } else {
        reductions.push_back(odl::measmod::AngleReduction::Astrometric);
        reductions.push_back(odl::measmod::AngleReduction::Geometric);
    }

    std::ostringstream report;
    bool all_ok = true;

    for (auto red : reductions) {
        auto obs = odl::harness::read_acs3_iod_observations(**world, *iod_text, *reg, red);
        if (!obs) {
            std::cerr << "read_acs3_iod_observations failed: " << obs.error().id << " " << obs.error().message << "\n";
            return 2;
        }
        odl::harness::OpticalFitOptions opt;
        opt.model = (args.model == "state6") ? odl::harness::OpticalModelKind::State6
                                             : odl::harness::OpticalModelKind::State6Srp;
        opt.reduction = red;
        opt.gravity_degree = args.gravity_degree;
        opt.ocean_tide_degree = args.ocean_tide_degree;
        opt.area_m2 = args.area_m2;
        opt.mass_kg = args.mass_kg;
        opt.fixed_cd = args.fixed_cd;
        opt.integrator_tolerance = args.tol;
        opt.lm_tau = args.tau;
        opt.lm_step_tolerance = args.step_tol;
        opt.lm_gradient_cosine = args.grad_cos;

        auto res = odl::harness::fit_optical_campaign(**world, *obs, *t0, *seed, opt);
        if (!res) {
            std::cerr << "fit_optical_campaign failed: " << res.error().id << " " << res.error().message << "\n";
            return 1;
        }
        report << format_fit(res->reduction + "_" + res->model, opt, *res);
        if (!meets_criteria(*res)) all_ok = false;
    }

    const std::string text = report.str();
    std::cout << text;
    if (!args.out_path.empty()) {
        const std::string partial = args.out_path + ".partial";
        {
            std::ofstream out(partial, std::ios::binary | std::ios::trunc);
            if (!out) {
                std::cerr << "cannot write " << partial << "\n";
                return 1;
            }
            out << text;
            if (!out) {
                std::cerr << "write failed " << partial << "\n";
                return 1;
            }
        }
        if (std::rename(partial.c_str(), args.out_path.c_str()) != 0) {
            std::cerr << "rename failed for " << args.out_path << "\n";
            return 1;
        }
    }
    return all_ok ? 0 : 1;
}
