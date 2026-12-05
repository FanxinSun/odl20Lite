#pragma once
// odl/harness/optical_campaign.hpp — L8 step 3: Optical angles (ACS3 sparse single-site campaign).

#include <odl/core/result.hpp>
#include <odl/core/vec3.hpp>
#include <odl/harness/statistics.hpp>
#include <odl/io/iod.hpp>
#include <odl/measmod/angles.hpp>
#include <odl/measmod/registry.hpp>
#include <odl/time/epoch.hpp>
#include <odl/time/leap_table.hpp>

#include <array>
#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace odl::harness {

struct OpticalWorldPaths {
    std::string leap_seconds;
    std::string de440s;
    std::string gm;
    std::string egm2008;
    std::string fes2004;
    std::string c04;
    std::string gfz;
    std::string drao;
    std::string cache_root;
    std::string gfz_sha256;
};

class OpticalWorld {
public:
    ~OpticalWorld();
    OpticalWorld(const OpticalWorld&) = delete;
    OpticalWorld& operator=(const OpticalWorld&) = delete;

    [[nodiscard]] static odl::Result<std::unique_ptr<OpticalWorld>, HarnessError> load(const OpticalWorldPaths& paths);

    [[nodiscard]] const odl::time::LeapTable& leaps() const noexcept;

    struct Impl;
    [[nodiscard]] const Impl& impl() const noexcept { return *impl_; }

private:
    OpticalWorld();
    std::unique_ptr<Impl> impl_;
};

[[nodiscard]] odl::Vec3 geodetic_to_itrs_wgs84_m(const odl::measmod::Geodetic& geodetic) noexcept;

[[nodiscard]] odl::Result<odl::measmod::OpticalRegistry, HarnessError> make_leiden_4353_registry();

struct OpticalObservationRecord {
    odl::measmod::AngleObservation angle;
    odl::io::IodObservation iod;
    std::optional<double> time_uncertainty_s;
    std::optional<double> pos_uncertainty_rad;
    std::optional<double> visual_magnitude;
};

struct OpticalObservationSet {
    std::vector<OpticalObservationRecord> observations;
    std::size_t matching_lines = 0;
};

[[nodiscard]] odl::Result<OpticalObservationSet, HarnessError> read_acs3_iod_observations(
    const OpticalWorld& world,
    std::string_view iod_text,
    const odl::measmod::OpticalRegistry& sites,
    odl::measmod::AngleReduction reduction,
    std::string_view designation_prefix = "59588 24 077B");

[[nodiscard]] odl::Result<std::array<double, 6>, HarnessError> horizons_seed_state(
    const OpticalWorld& world,
    std::string_view horizons_text,
    const odl::time::Epoch& t0);

enum class OpticalModelKind { State6, State6Srp };

struct OpticalFitOptions {
    OpticalModelKind model = OpticalModelKind::State6;
    odl::measmod::AngleReduction reduction = odl::measmod::AngleReduction::Astrometric;
    int gravity_degree = 36;
    int ocean_tide_degree = 12;
    double area_m2 = 0.06;
    double mass_kg = 16.0;
    double fixed_cd = 2.2;
    double start_srp_scale = 1.0;
    double integrator_tolerance = 1e-12;
    double lm_tau = 1e-8;
    double lm_step_tolerance = 1e-8;
    /// 100x stricter than LmOptions::stalled_cosine (1e-4), cleanly above the sqrt(cond) * eps_mach (~1e-8) float64 floor of the 4.44 s single-site optical normal matrix.
    double lm_gradient_cosine = 1e-6;
    std::size_t max_iterations = 100;
};

struct OpticalObservationResidual {
    odl::time::Epoch epoch;
    int station_number = 0;
    double d_ra_cos_dec_arcsec = 0.0;
    double d_dec_arcsec = 0.0;
    double psi_arcsec = 0.0;
    double aberration_shift_arcsec = 0.0;
    double light_time_s = 0.0;
    double range_m = 0.0;
    double min_shadow_nu = 1.0;
    odl::Vec3 los_unit_gcrs;
};

struct OpticalModelEvaluation {
    std::vector<double> residuals_rad;  ///< size 2*N: [d_ra*cos(dec_obs), d_dec], observed - modelled
    std::vector<double> jacobian;       ///< row-major (2*N) x p: +d(modelled)/d(theta)
    double rms_2d_arcsec = 0.0;
    double rms_1d_arcsec = 0.0;
    double rms_ra_cos_dec_arcsec = 0.0;
    double rms_dec_arcsec = 0.0;
    double max_psi_arcsec = 0.0;
    double mean_aberration_shift_arcsec = 0.0;
    double min_shadow_nu = 1.0;
    std::vector<OpticalObservationResidual> per_observation;
};

[[nodiscard]] odl::Result<OpticalModelEvaluation, HarnessError> evaluate_optical_model(
    const OpticalWorld& world,
    const OpticalObservationSet& obs,
    const odl::time::Epoch& t0,
    const std::vector<double>& theta,
    const OpticalFitOptions& options,
    bool with_jacobian);

struct OpticalFitResult {
    std::string model;
    std::string reduction;
    std::string status;
    bool converged = false;
    std::string message;
    double gradient_cosine = 0.0;
    std::size_t passes = 0;
    std::size_t accepted = 0;
    std::size_t rejected = 0;
    std::size_t observations = 0;
    std::size_t scalar_rows = 0;
    std::size_t parameters = 0;
    std::ptrdiff_t degrees_of_freedom = 0;
    std::vector<std::string> parameter_names;
    std::vector<double> theta_start;
    std::vector<double> theta_hat;
    double rms_2d_start_arcsec = 0.0;
    double rms_1d_start_arcsec = 0.0;
    double rms_2d_arcsec = 0.0;
    double rms_1d_arcsec = 0.0;
    double rms_nu_arcsec = 0.0;
    double rms_ra_cos_dec_arcsec = 0.0;
    double rms_dec_arcsec = 0.0;
    double max_psi_arcsec = 0.0;
    double mean_aberration_shift_arcsec = 0.0;
    double min_shadow_nu = 1.0;
    double srp_scale = 0.0;
    std::string covariance_status_start;
    double condition_estimate_start = 0.0;
    double condition_estimate_jacobi_start = 0.0;
    double sigma_los_start_m = 0.0;
    double sigma_transverse_start_m = 0.0;
    std::string covariance_status;
    double condition_estimate = 0.0;
    double ne_condition_upper = 0.0;
    double condition_estimate_jacobi = 0.0;
    double sigma_los_m = 0.0;
    double sigma_transverse_m = 0.0;
    double sigma_r_m = 0.0;
    double sigma_v_m_s = 0.0;
    std::vector<OpticalObservationResidual> per_observation;

    [[nodiscard]] double start_over_end() const noexcept {
        return (rms_2d_arcsec > 0.0) ? (rms_2d_start_arcsec / rms_2d_arcsec) : 0.0;
    }
};

[[nodiscard]] odl::Result<OpticalFitResult, HarnessError> fit_optical_campaign(
    const OpticalWorld& world,
    const OpticalObservationSet& obs,
    const odl::time::Epoch& t0,
    const std::array<double, 6>& start_state_m,
    const OpticalFitOptions& options);

}  // namespace odl::harness
