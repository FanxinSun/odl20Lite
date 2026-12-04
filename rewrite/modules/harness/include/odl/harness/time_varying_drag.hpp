#pragma once
// odl/harness/time_varying_drag.hpp — L8 step 2: per-epoch EOP + verified SpaceWeather drag force.

#include <odl/atmosphere/space_weather.hpp>
#include <odl/core/result.hpp>
#include <odl/core/vec3.hpp>
#include <odl/dynamics/force.hpp>
#include <odl/dynamics/parameter.hpp>
#include <odl/forcemodel/earth_orientation.hpp>
#include <odl/frames/state.hpp>
#include <odl/time/epoch.hpp>

#include <map>
#include <mutex>
#include <vector>

namespace odl::harness {

/// `odl::dyn::Force` adapter over `odl::drag::Drag` that resolves `EarthOrientation` at `t`
/// and `SpaceWeather` for `t`'s UTC `Day` per call (no stale epoch binding, no silent fallback),
/// with exact zero-safe linearity in `c_d`.
class TimeVaryingDrag final : public odl::dyn::Force {
public:
    TimeVaryingDrag(odl::dyn::ParameterId c_d_id,
                    double area_m2,
                    double mass_kg,
                    const odl::atmosphere::SpaceWeatherTable& sw_table,
                    odl::forcemodel::EarthOrientation orientation,
                    bool require_verified = true);

    [[nodiscard]] odl::dyn::ForceId id() const override;
    [[nodiscard]] const std::vector<odl::dyn::ParameterId>& consumes() const override;

    [[nodiscard]] odl::Result<odl::dyn::ForceEvaluation, odl::dyn::DynError>
    accel(const odl::time::Epoch& t,
          const odl::frames::Position<odl::frames::Frame::GCRS>& r_m,
          const odl::Vec3& v_m_per_s,
          const odl::dyn::ParameterSet& params,
          const odl::dyn::ParameterRegistry& registry) const override;

private:
    odl::dyn::ParameterId c_d_id_;
    double area_m2_;
    double mass_kg_;
    const odl::atmosphere::SpaceWeatherTable* sw_table_;
    odl::forcemodel::EarthOrientation orientation_;
    bool require_verified_;
    std::vector<odl::dyn::ParameterId> consumes_;
    mutable std::mutex sw_cache_mutex_;
    mutable std::map<odl::atmosphere::Day, odl::Result<odl::atmosphere::SpaceWeather, odl::atmosphere::AtmoError>> sw_cache_;
};

}  // namespace odl::harness
