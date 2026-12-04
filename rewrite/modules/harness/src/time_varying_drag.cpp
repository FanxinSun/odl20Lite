#include <odl/harness/time_varying_drag.hpp>

#include <odl/atmosphere/atmosphere.hpp>
#include <odl/core/units.hpp>
#include <odl/drag/geodetic.hpp>

#include <array>
#include <cmath>
#include <numbers>
#include <optional>
#include <string>
#include <utility>

namespace odl::harness {
namespace {

int day_of_year(int year, int month, int day) noexcept {
    constexpr int kCumulative[] = {0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334};
    const bool leap = (year % 4 == 0) && (year % 100 != 0 || year % 400 == 0);
    int doy = kCumulative[month - 1] + day;
    if (leap && month > 2) doy += 1;
    return doy;
}

}  // namespace

TimeVaryingDrag::TimeVaryingDrag(odl::dyn::ParameterId c_d_id,
                                 double area_m2,
                                 double mass_kg,
                                 const odl::atmosphere::SpaceWeatherTable& sw_table,
                                 odl::forcemodel::EarthOrientation orientation,
                                 bool require_verified)
    : c_d_id_(c_d_id),
      area_m2_(area_m2),
      mass_kg_(mass_kg),
      sw_table_(&sw_table),
      orientation_(std::move(orientation)),
      require_verified_(require_verified),
      consumes_{c_d_id} {}

odl::dyn::ForceId TimeVaryingDrag::id() const {
    return odl::dyn::ForceId{"drag"};
}

const std::vector<odl::dyn::ParameterId>& TimeVaryingDrag::consumes() const {
    return consumes_;
}

odl::Result<odl::dyn::ForceEvaluation, odl::dyn::DynError>
TimeVaryingDrag::accel(const odl::time::Epoch& t,
                       const odl::frames::Position<odl::frames::Frame::GCRS>& r_m,
                       const odl::Vec3& v_m_per_s,
                       const odl::dyn::ParameterSet& params,
                       const odl::dyn::ParameterRegistry& registry) const {
    auto c_d = params.value(c_d_id_);
    if (!c_d) {
        return odl::err(odl::dyn::DynError{"DRAG-F-006", c_d.error().message});
    }
    if (!std::isfinite(*c_d)) {
        return odl::err(odl::dyn::DynError{"HARN-F-031", "TimeVaryingDrag: c_d is not finite"});
    }
    if (!(mass_kg_ > 0.0) || !(area_m2_ > 0.0)) {
        return odl::err(odl::dyn::DynError{"DRAG-F-002", "TimeVaryingDrag: mass_kg and area_m2 must be positive"});
    }

    auto eo = orientation_.at(t);
    if (!eo) {
        return odl::err(odl::dyn::DynError{eo.error().id, eo.error().message});
    }

    auto cal = t.calendar(odl::time::TimeScale::UTC, orientation_.leaps());
    if (!cal) {
        return odl::err(odl::dyn::DynError{cal.error().id, cal.error().message});
    }

    const odl::atmosphere::Day day{cal->year, cal->month, cal->day};
    odl::Result<odl::atmosphere::SpaceWeather, odl::atmosphere::AtmoError> sw =
        odl::err(odl::atmosphere::AtmoError{"ATMO-F-015", ""});
    {
        std::lock_guard<std::mutex> lock(sw_cache_mutex_);
        auto it = sw_cache_.find(day);
        if (it == sw_cache_.end()) {
            it = sw_cache_.emplace(day, sw_table_->sample(day, require_verified_)).first;
        }
        sw = it->second;
    }
    if (!sw) {
        return odl::err(odl::dyn::DynError{sw.error().id, sw.error().message});
    }
    if (require_verified_ && sw->verification != odl::atmosphere::Verification::verified_against_issuer) {
        return odl::err(odl::dyn::DynError{
            "DRAG-F-001",
            "TimeVaryingDrag: require_verified=true but space-weather sample is unverified"});
    }

    const odl::Vec3 r_gcrs = r_m.metres();
    const odl::Mat3& M = eo->rotation.m;
    const odl::Vec3 r_itrs = M.apply(r_gcrs);
    const odl::Vec3 r_mid = eo->rotation.pre.apply(r_gcrs);
    const odl::Vec3 v_mid = eo->rotation.pre.apply(v_m_per_s) - eo->rotation.omega_rad_s.cross(r_mid);
    const odl::Vec3 v_rel = eo->rotation.post.apply(v_mid);
    const double speed = v_rel.norm();
    if (!(speed > 0.0)) {
        return odl::err(odl::dyn::DynError{"DRAG-F-004", "TimeVaryingDrag: zero relative velocity"});
    }

    const auto geo = odl::drag::itrs_to_geodetic(r_itrs);
    odl::atmosphere::Place place{};
    place.day_of_year = day_of_year(cal->year, cal->month, cal->day);
    place.seconds_of_day = cal->hour * 3600.0 + cal->minute * 60.0 + cal->second;
    place.geodetic_latitude_deg = geo.latitude_rad * 180.0 / std::numbers::pi;
    place.longitude_deg = geo.longitude_rad * 180.0 / std::numbers::pi;
    place.altitude_km = odl::km_from_metres(geo.altitude_m);

    auto rho_res = odl::atmosphere::for_drag(place, *sw);
    if (!rho_res) {
        return odl::err(odl::dyn::DynError{"DRAG-F-005", rho_res.error().message});
    }
    const double rho = rho_res->total_mass_kg_m3;

    const double base_coeff = -0.5 * rho * (area_m2_ / mass_kg_);
    const odl::Vec3 a_per_cd_gcrs = M.transpose().apply((base_coeff * speed) * v_rel);
    const odl::Vec3 a_gcrs = (*c_d) * a_per_cd_gcrs;

    const double coeff = (*c_d) * base_coeff;
    const double vr[3] = {v_rel.x, v_rel.y, v_rel.z};
    odl::Mat3 dadv_itrs{};
    for (std::size_t i = 0; i < 3; ++i) {
        for (std::size_t j = 0; j < 3; ++j) {
            dadv_itrs.r[i][j] = coeff * ((i == j ? speed : 0.0) + vr[i] * vr[j] / speed);
        }
    }
    const odl::Mat3 dadv_gcrs = M.transpose().times(dadv_itrs).times(M);

    odl::Mat3 dadr_itrs{};
    {
        constexpr double kAltStepKm = 0.1;
        constexpr std::array<double, 7> kSpeciesCutoffsKm = {160.0, 200.0, 240.0, 250.0, 300.0, 320.0, 450.0};
        const double base_alt = place.altitude_km;
        bool straddles = false;
        double nearest_cutoff = 0.0;
        for (double c : kSpeciesCutoffsKm) {
            if (std::abs(base_alt - c) <= kAltStepKm) {
                straddles = true;
                nearest_cutoff = c;
                break;
            }
        }
        auto central_difference = [&]() -> std::optional<double> {
            odl::atmosphere::Place up = place, down = place;
            up.altitude_km += kAltStepKm;
            down.altitude_km -= kAltStepKm;
            auto rho_up = odl::atmosphere::for_drag(up, *sw);
            auto rho_down = odl::atmosphere::for_drag(down, *sw);
            if (!rho_up.has_value() || !rho_down.has_value()) return std::nullopt;
            return (rho_up->total_mass_kg_m3 - rho_down->total_mass_kg_m3) /
                   (2.0 * odl::metres_from_km(kAltStepKm));
        };
        auto one_sided_difference = [&](double cutoff) -> std::optional<double> {
            const double sign = (base_alt < cutoff) ? -1.0 : 1.0;
            odl::atmosphere::Place p1 = place, p2 = place;
            p1.altitude_km += sign * kAltStepKm;
            p2.altitude_km += sign * 2.0 * kAltStepKm;
            auto rho_p1 = odl::atmosphere::for_drag(p1, *sw);
            auto rho_p2 = odl::atmosphere::for_drag(p2, *sw);
            if (!rho_p1.has_value() || !rho_p2.has_value()) return std::nullopt;
            return sign * (-3.0 * rho + 4.0 * rho_p1->total_mass_kg_m3 - rho_p2->total_mass_kg_m3) /
                   (2.0 * odl::metres_from_km(kAltStepKm));
        };
        const std::optional<double> slope =
            straddles ? one_sided_difference(nearest_cutoff) : central_difference();

        if (slope.has_value()) {
            const double d_rho_d_alt_m = *slope;
            const double r_norm = r_itrs.norm();
            const odl::Vec3 r_hat = (1.0 / r_norm) * r_itrs;
            const odl::Vec3 a_direction = (-0.5 * (*c_d) * (area_m2_ / mass_kg_) * speed) * v_rel;
            for (std::size_t i = 0; i < 3; ++i) {
                for (std::size_t j = 0; j < 3; ++j) {
                    const double ai = (i == 0 ? a_direction.x : i == 1 ? a_direction.y : a_direction.z);
                    const double rj = (j == 0 ? r_hat.x : j == 1 ? r_hat.y : r_hat.z);
                    dadr_itrs.r[i][j] += ai * d_rho_d_alt_m * rj;
                }
            }
        }
    }
    {
        const odl::Vec3& w = eo->rotation.omega_rad_s;
        odl::Mat3 minus_omega_cross{};
        minus_omega_cross.r[0][1] = w.z;  minus_omega_cross.r[0][2] = -w.y;
        minus_omega_cross.r[1][0] = -w.z; minus_omega_cross.r[1][2] = w.x;
        minus_omega_cross.r[2][0] = w.y;  minus_omega_cross.r[2][1] = -w.x;
        const odl::Mat3 channel2 = dadv_itrs.times(minus_omega_cross);
        for (std::size_t i = 0; i < 3; ++i) {
            for (std::size_t j = 0; j < 3; ++j) {
                dadr_itrs.r[i][j] += channel2.r[i][j];
            }
        }
    }
    const odl::Mat3 dadr_gcrs = M.transpose().times(dadr_itrs).times(M);

    odl::dyn::ParameterJacobian dparam(registry);
    auto set_r = dparam.set_column(c_d_id_, a_per_cd_gcrs);
    if (!set_r) {
        return odl::err(set_r.error());
    }

    odl::dyn::Provenance prov{
        rho_res->record.snapshot_id,
        rho_res->record.snapshot_sha256,
        rho_res->record.verification == odl::atmosphere::Verification::verified_against_issuer};

    return odl::dyn::ForceEvaluation{
        odl::frames::Acceleration<odl::frames::Frame::GCRS>{a_gcrs},
        odl::dyn::StateJacobian::with_velocity(dadr_gcrs, dadv_gcrs),
        std::move(dparam),
        std::move(prov)};
}

}  // namespace odl::harness
