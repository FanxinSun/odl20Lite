#pragma once
// odl/harness/slr_campaign.hpp — L8 step 2: Laser ranging (LightSail-2 SLR campaign).

#include <odl/core/result.hpp>
#include <odl/core/vec3.hpp>
#include <odl/harness/statistics.hpp>
#include <odl/measmod/range.hpp>
#include <odl/time/epoch.hpp>

#include <array>
#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace odl::harness {

struct SlrWorldPaths {
    std::string leap_seconds;
    std::string de440s;
    std::string gm;
    std::string egm2008;
    std::string fes2004;
    std::string c04;
    std::string cache_root;
    std::string slrf2020;
    std::string slrecc;
    std::string psd;
    std::string gfz;
    std::string drao;
    std::string slrf_sha256;
    std::string ecc_sha256;
    std::string psd_sha256;
    std::string gfz_sha256;
};

class SlrWorld {
public:
    ~SlrWorld();
    SlrWorld(const SlrWorld&) = delete;
    SlrWorld& operator=(const SlrWorld&) = delete;

    [[nodiscard]] static odl::Result<std::unique_ptr<SlrWorld>, HarnessError> load(const SlrWorldPaths& paths);

    struct Impl;
    [[nodiscard]] const Impl& impl() const noexcept { return *impl_; }

private:
    SlrWorld();
    std::unique_ptr<Impl> impl_;
};

struct SlrObservationSet {
    std::vector<odl::measmod::RangeObservation> observations;
    std::size_t total_passes = 0;
    std::size_t total_observations = 0;
    std::size_t kept_observations = 0;
    bool any_post_seismic_override = false;
};

[[nodiscard]] odl::Result<SlrObservationSet, HarnessError> read_lightsail2_observations(
    const SlrWorld& world,
    const std::vector<std::string>& crd_texts,
    std::optional<std::pair<odl::time::Epoch, odl::time::Epoch>> window = std::nullopt);

[[nodiscard]] odl::Result<std::array<double, 6>, HarnessError> cpf_seed_state(
    const SlrWorld& world,
    std::string_view cpf_text,
    const odl::time::Epoch& t0);

enum class SlrModelKind { SrpOnly, Joint };

struct SlrFitOptions {
    SlrModelKind model = SlrModelKind::SrpOnly;
    int gravity_degree = 36;
    int ocean_tide_degree = 12;
    double fixed_cd = 1.1;
    double start_srp_scale = 0.5;
    double start_cd = 1.1;
    double area_m2 = 32.0;
    double mass_kg = 4.93;
    double integrator_tolerance = 1e-9;
    double lm_tau = 1e-8;
    double lm_step_tolerance = 1e-8;
    std::size_t max_iterations = 100;
};

struct SlrModelEvaluation {
    std::vector<double> residuals_m;      ///< r_i = observed_m - modelled_m
    std::vector<double> jacobian;         ///< row-major N x np (+d(modelled_m)/d(theta))
    double min_shadow_nu = 1.0;
    std::vector<double> observed_m;
    std::vector<double> modelled_m;
    std::vector<double> elevation_deg;
};

[[nodiscard]] odl::Result<SlrModelEvaluation, HarnessError> evaluate_slr_model(
    const SlrWorld& world,
    const SlrObservationSet& obs,
    const odl::time::Epoch& t0,
    const std::vector<double>& theta,
    const SlrFitOptions& options,
    bool with_jacobian);

struct SlrObservationResidual {
    odl::time::Epoch epoch;
    long station_sod = 0;
    double elevation_deg = 0.0;
    double observed_m = 0.0;
    double modelled_m = 0.0;
    double residual_m = 0.0;
    bool met_held = false;
};

struct SlrFitResult {
    std::string model;
    std::string status;
    bool converged = false;
    std::string message;
    double gradient_cosine = 0.0;
    std::size_t passes = 0;
    std::size_t accepted = 0;
    std::size_t rejected = 0;
    std::size_t observations = 0;
    std::size_t parameters = 0;
    std::ptrdiff_t degrees_of_freedom = 0;
    std::vector<std::string> parameter_names;
    std::vector<double> theta_start;
    std::vector<double> theta_hat;
    double rms_n_start_m = 0.0;
    double rms_n_m = 0.0;
    double rms_nu_m = 0.0;
    double mean_r_m = 0.0;
    double max_abs_r_m = 0.0;
    double min_shadow_nu = 1.0;
    double srp_scale = 0.0;
    double a_cr_over_m = 0.0;
    double cd_eff = 0.0;
    double cd_a_over_m = 0.0;
    std::string covariance_status;
    double condition_estimate = 0.0;
    double correlation_cd_srp = 0.0;
    double ellipse_semi_major = 0.0;
    double ellipse_semi_minor = 0.0;
    double ellipse_angle_rad = 0.0;
    std::vector<SlrObservationResidual> per_observation;

    [[nodiscard]] double start_over_end() const noexcept {
        return rms_n_m > 0.0 ? rms_n_start_m / rms_n_m : 0.0;
    }
};

[[nodiscard]] odl::Result<SlrFitResult, HarnessError> fit_slr_campaign(
    const SlrWorld& world,
    const SlrObservationSet& obs,
    const odl::time::Epoch& t0,
    const std::array<double, 6>& start_state_m,
    const SlrFitOptions& options = {});

}  // namespace odl::harness
