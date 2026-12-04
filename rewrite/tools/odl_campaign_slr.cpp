// odl_campaign_slr.cpp — L8 step 2 CLI for LightSail-2 SLR orbit fits and sweeps.

#include <odl/harness/slr_campaign.hpp>
#include <odl/time/epoch.hpp>
#include <odl/time/leap_table.hpp>

#include <cmath>
#include <cstdio>
#include <cstdlib>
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
    std::cerr << "usage: odl_campaign_slr --mode cluster4d|cluster9d|all|sweep "
              << "--model srp-only|joint --crd <path>... --cpf <path> "
              << "--c04 <path> --leap <path> --de440s <path> --gm <path> "
              << "--egm2008 <path> --fes2004 <path> --slrf2020 <path> "
              << "--slrecc <path> --psd <path> --gfz <path> --drao <path> "
              << "--cache-root <path> [--gravity-degree N] [--ocean-tide-degree N] [--tol val] [--tau val] [--step-tol val] [--fixed-cd val] [--out path]\n";
}

struct CliArgs {
    std::string mode = "cluster4d";
    std::string model = "srp-only";
    std::vector<std::string> crds;
    std::string cpf;
    odl::harness::SlrWorldPaths world;
    int gravity_degree = 36;
    int ocean_tide_degree = 12;
    double tol = 1e-9;
    double tau = 1e-8;
    double step_tol = 1e-8;
    double fixed_cd = 1.1;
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
        if (flag == "--mode") { if (!next(a.mode)) return false; }
        else if (flag == "--model") { if (!next(a.model)) return false; }
        else if (flag == "--crd") {
            std::string p;
            if (!next(p)) return false;
            a.crds.push_back(std::move(p));
        }
        else if (flag == "--cpf") { if (!next(a.cpf)) return false; }
        else if (flag == "--c04") { if (!next(a.world.c04)) return false; }
        else if (flag == "--leap") { if (!next(a.world.leap_seconds)) return false; }
        else if (flag == "--de440s") { if (!next(a.world.de440s)) return false; }
        else if (flag == "--gm") { if (!next(a.world.gm)) return false; }
        else if (flag == "--egm2008") { if (!next(a.world.egm2008)) return false; }
        else if (flag == "--fes2004") { if (!next(a.world.fes2004)) return false; }
        else if (flag == "--slrf2020") { if (!next(a.world.slrf2020)) return false; }
        else if (flag == "--slrecc") { if (!next(a.world.slrecc)) return false; }
        else if (flag == "--psd") { if (!next(a.world.psd)) return false; }
        else if (flag == "--gfz") { if (!next(a.world.gfz)) return false; }
        else if (flag == "--drao") { if (!next(a.world.drao)) return false; }
        else if (flag == "--cache-root") { if (!next(a.world.cache_root)) return false; }
        else if (flag == "--out") { if (!next(a.out_path)) return false; }
        else if (flag == "--gravity-degree") {
            std::string s;
            if (!next(s)) return false;
            try { a.gravity_degree = std::stoi(s); } catch (...) { return false; }
        } else if (flag == "--ocean-tide-degree") {
            std::string s;
            if (!next(s)) return false;
            try { a.ocean_tide_degree = std::stoi(s); } catch (...) { return false; }
        } else if (flag == "--tol") {
            std::string s;
            if (!next(s)) return false;
            try { a.tol = std::stod(s); } catch (...) { return false; }
        } else if (flag == "--tau") {
            std::string s;
            if (!next(s)) return false;
            try { a.tau = std::stod(s); } catch (...) { return false; }
        } else if (flag == "--step-tol") {
            std::string s;
            if (!next(s)) return false;
            try { a.step_tol = std::stod(s); } catch (...) { return false; }
        } else if (flag == "--fixed-cd") {
            std::string s;
            if (!next(s)) return false;
            try { a.fixed_cd = std::stod(s); } catch (...) { return false; }
        } else {
            return false;
        }
    }
    if (a.mode != "cluster4d" && a.mode != "cluster9d" && a.mode != "all" && a.mode != "sweep") return false;
    if (a.model != "srp-only" && a.model != "joint") return false;
    if (a.fixed_cd < 0.0 || !std::isfinite(a.fixed_cd)) return false;
    if (a.gravity_degree < 2 || a.ocean_tide_degree < 0) return false;
    if (!(a.tol > 0.0) || !std::isfinite(a.tol)) return false;
    if (!(a.tau > 0.0) || !std::isfinite(a.tau)) return false;
    if (!(a.step_tol >= 0.0) || !std::isfinite(a.step_tol)) return false;
    if (a.crds.empty() || a.cpf.empty() || a.world.c04.empty() || a.world.leap_seconds.empty() ||
        a.world.de440s.empty() || a.world.gm.empty() || a.world.egm2008.empty() ||
        a.world.fes2004.empty() || a.world.slrf2020.empty() || a.world.slrecc.empty() ||
        a.world.psd.empty() || a.world.gfz.empty() || a.world.drao.empty() ||
        a.world.cache_root.empty()) {
        return false;
    }
    return true;
}

std::string format_fit(const std::string& label, const odl::harness::SlrFitOptions& opt, const odl::harness::SlrFitResult& r) {
    std::ostringstream os;
    os << "[" << label << "] model=" << r.model
       << " N=" << opt.gravity_degree << " odeg=" << opt.ocean_tide_degree << " tol=" << opt.integrator_tolerance
       << " status=" << r.status
       << " cos=" << r.gradient_cosine
       << " converged=" << (r.converged ? "yes" : "no")
       << " passes=" << r.passes << " (acc=" << r.accepted << " rej=" << r.rejected << ")"
       << " N=" << r.observations << " p=" << r.parameters << " nu=" << r.degrees_of_freedom << "\n";
    os.setf(std::ios::fixed);
    os.precision(6);
    os << "  RMS_N_start=" << r.rms_n_start_m << " m"
       << " RMS_N=" << r.rms_n_m << " m (S-01=57.177 m)"
       << " RMS_nu=" << r.rms_nu_m << " m"
       << " start/end=" << r.start_over_end()
       << " mean_r=" << r.mean_r_m << " m"
       << " max|r|=" << r.max_abs_r_m << " m\n";
    os << "  A*C_R/m=" << r.a_cr_over_m << " m^2/kg (S-02=3.362537 m^2/kg)"
       << " srp_scale=" << r.srp_scale
       << " C_D*A/m=" << r.cd_a_over_m << " m^2/kg (c_d=" << r.cd_eff << ")"
       << " min_shadow_nu=" << r.min_shadow_nu << "\n";
    os << "  cov=" << r.covariance_status
       << " cond_est=" << r.condition_estimate;
    if (r.model == "joint") {
        os << " rho(c_d,srp_scale)=" << r.correlation_cd_srp
           << " ellipse=(" << r.ellipse_semi_major << ", " << r.ellipse_semi_minor
           << ", angle=" << r.ellipse_angle_rad << " rad)";
    }
    os << "\n";
    return os.str();
}

bool meets_cluster4d_joint_criteria(const odl::harness::SlrFitResult& r) {
    return (r.converged || (r.status == "stalled" && r.rms_n_m <= 57.177)) &&
           r.start_over_end() >= 100.0 && r.rms_n_m <= 57.177 &&
           std::isfinite(r.a_cr_over_m) && r.a_cr_over_m > 0.0 &&
           std::isfinite(r.cd_a_over_m) && r.cd_a_over_m > 0.0 &&
           r.covariance_status == "ok" &&
           std::isfinite(r.correlation_cd_srp) && std::abs(r.correlation_cd_srp) < 1.0 &&
           r.ellipse_semi_major > 0.0 && r.ellipse_semi_minor > 0.0;
}

bool meets_cluster4d_srp_criteria(const odl::harness::SlrFitResult& r) {
    return (r.converged || (r.status == "stalled" && r.rms_n_m <= 2.0 * 57.177)) &&
           r.start_over_end() >= 10.0 && r.rms_n_m <= 2.0 * 57.177 &&
           std::isfinite(r.a_cr_over_m) && r.a_cr_over_m > 0.0;
}

}  // namespace

int main(int argc, char** argv) {
    CliArgs args;
    if (!parse_args(argc, argv, args)) {
        print_usage();
        return 2;
    }

    auto world = odl::harness::SlrWorld::load(args.world);
    if (!world) {
        std::cerr << "SlrWorld::load failed: " << world.error().id << " " << world.error().message << "\n";
        return 2;
    }

    auto leap_text = slurp(args.world.leap_seconds);
    if (!leap_text) { std::cerr << "cannot read leap_seconds\n"; return 2; }
    auto leaps = odl::time::LeapTable::parse(*leap_text, odl::time::LeapProvenance{"IERS", "", ""});
    if (!leaps) { std::cerr << "invalid leap_seconds\n"; return 2; }

    std::vector<std::string> crd_texts;
    for (const auto& p : args.crds) {
        auto t = slurp(p);
        if (!t) { std::cerr << "cannot read CRD: " << p << "\n"; return 2; }
        crd_texts.push_back(std::move(*t));
    }
    auto cpf_text = slurp(args.cpf);
    if (!cpf_text) { std::cerr << "cannot read CPF: " << args.cpf << "\n"; return 2; }

    const auto t0 = odl::time::Epoch::from_calendar(
        odl::time::TimeScale::UTC, odl::time::Calendar{2019, 9, 2, 9, 18, 0.0}, *leaps);
    if (!t0) { std::cerr << "t0 failed\n"; return 1; }
    auto seed = odl::harness::cpf_seed_state(**world, *cpf_text, *t0);
    if (!seed) {
        std::cerr << "cpf_seed_state failed: " << seed.error().id << " " << seed.error().message << "\n";
        return 2;
    }

    auto win_of = [&](const std::string& m) -> std::optional<std::pair<odl::time::Epoch, odl::time::Epoch>> {
        if (m == "cluster4d") {
            return std::make_pair(
                *odl::time::Epoch::from_calendar(odl::time::TimeScale::UTC, odl::time::Calendar{2019, 8, 31, 0, 0, 0.0}, *leaps),
                *odl::time::Epoch::from_calendar(odl::time::TimeScale::UTC, odl::time::Calendar{2019, 9, 4, 0, 0, 0.0}, *leaps));
        }
        if (m == "cluster9d") {
            return std::make_pair(
                *odl::time::Epoch::from_calendar(odl::time::TimeScale::UTC, odl::time::Calendar{2019, 8, 25, 0, 0, 0.0}, *leaps),
                *odl::time::Epoch::from_calendar(odl::time::TimeScale::UTC, odl::time::Calendar{2019, 9, 4, 0, 0, 0.0}, *leaps));
        }
        return std::nullopt;
    };

    std::ostringstream report;
    bool all_ok = true;

    if (args.mode != "sweep") {
        auto obs = odl::harness::read_lightsail2_observations(**world, crd_texts, win_of(args.mode));
        if (!obs) {
            std::cerr << "read_lightsail2_observations failed: " << obs.error().id << " " << obs.error().message << "\n";
            return 2;
        }
        odl::harness::SlrFitOptions opt;
        opt.model = (args.model == "srp-only") ? odl::harness::SlrModelKind::SrpOnly : odl::harness::SlrModelKind::Joint;
        opt.gravity_degree = args.gravity_degree;
        opt.ocean_tide_degree = args.ocean_tide_degree;
        opt.integrator_tolerance = args.tol;
        opt.lm_tau = args.tau;
        opt.lm_step_tolerance = args.step_tol;
        opt.fixed_cd = args.fixed_cd;
        auto res = odl::harness::fit_slr_campaign(**world, *obs, *t0, *seed, opt);
        if (!res) {
            std::cerr << "fit failed: " << res.error().id << " " << res.error().message << "\n";
            return 1;
        }
        report << format_fit(args.mode, opt, *res);
        if (args.mode == "cluster4d" && opt.model == odl::harness::SlrModelKind::Joint) {
            all_ok = meets_cluster4d_joint_criteria(*res);
        } else if (args.mode == "cluster4d" && opt.model == odl::harness::SlrModelKind::SrpOnly) {
            all_ok = meets_cluster4d_srp_criteria(*res);
        } else {
            all_ok = res->converged || res->status == "stalled";
        }
    } else {
        auto obs4 = odl::harness::read_lightsail2_observations(**world, crd_texts, win_of("cluster4d"));
        auto obs9 = odl::harness::read_lightsail2_observations(**world, crd_texts, win_of("cluster9d"));
        auto obsa = odl::harness::read_lightsail2_observations(**world, crd_texts, std::nullopt);
        if (!obs4 || !obs9 || !obsa) {
            std::cerr << "failed loading sweep windows\n";
            return 2;
        }
        for (double cd : {0.0, 1.1, 2.2}) {
            odl::harness::SlrFitOptions opt;
            opt.model = odl::harness::SlrModelKind::SrpOnly;
            opt.gravity_degree = 36;
            opt.ocean_tide_degree = args.ocean_tide_degree;
            opt.integrator_tolerance = args.tol;
            opt.lm_tau = args.tau;
            opt.lm_step_tolerance = args.step_tol;
            opt.fixed_cd = cd;
            auto r = odl::harness::fit_slr_campaign(**world, *obs4, *t0, *seed, opt);
            if (!r) { std::cerr << "sweep fit failed\n"; return 1; }
            report << format_fit("cluster4d_srp_cd_" + std::to_string(cd), opt, *r);
            if (std::abs(cd - 0.0) < 1e-9 && !meets_cluster4d_srp_criteria(*r)) all_ok = false;
        }
        for (int deg : {36, 70}) {
            odl::harness::SlrFitOptions opt;
            opt.model = odl::harness::SlrModelKind::Joint;
            opt.gravity_degree = deg;
            opt.ocean_tide_degree = args.ocean_tide_degree;
            opt.integrator_tolerance = args.tol;
            opt.lm_tau = args.tau;
            opt.lm_step_tolerance = args.step_tol;
            auto r = odl::harness::fit_slr_campaign(**world, *obs4, *t0, *seed, opt);
            if (!r) { std::cerr << "sweep joint failed\n"; return 1; }
            report << format_fit("cluster4d_joint_N" + std::to_string(deg), opt, *r);
            if (deg == 36 && !meets_cluster4d_joint_criteria(*r)) all_ok = false;
        }
        {
            odl::harness::SlrFitOptions opt;
            opt.model = odl::harness::SlrModelKind::Joint;
            opt.gravity_degree = 36;
            opt.ocean_tide_degree = args.ocean_tide_degree;
            opt.integrator_tolerance = args.tol;
            opt.lm_tau = args.tau;
            opt.lm_step_tolerance = args.step_tol;
            auto r9 = odl::harness::fit_slr_campaign(**world, *obs9, *t0, *seed, opt);
            if (!r9) { std::cerr << "sweep cluster9d failed\n"; return 1; }
            report << format_fit("cluster9d_joint", opt, *r9);
            auto ra = odl::harness::fit_slr_campaign(**world, *obsa, *t0, *seed, opt);
            if (!ra) { std::cerr << "sweep all failed\n"; return 1; }
            report << format_fit("all_joint", opt, *ra);
        }
    }

    const std::string text = report.str();
    std::cout << text;
    if (!args.out_path.empty()) {
        const std::string partial = args.out_path + ".partial";
        {
            std::ofstream out(partial, std::ios::binary | std::ios::trunc);
            if (!out) { std::cerr << "cannot open " << partial << "\n"; return 1; }
            out << text;
            out.flush();
            if (!out.good()) { std::cerr << "write failed " << partial << "\n"; return 1; }
        }
        if (std::rename(partial.c_str(), args.out_path.c_str()) != 0) {
            std::cerr << "rename failed\n";
            return 1;
        }
    }
    return all_ok ? 0 : 1;
}
