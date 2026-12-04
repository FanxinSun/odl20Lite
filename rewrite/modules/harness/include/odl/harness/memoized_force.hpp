#pragma once
// odl/harness/memoized_force.hpp — L8 step 2: 0-ULP exact last-input cache for dyn::Force.

#include <odl/core/result.hpp>
#include <odl/core/vec3.hpp>
#include <odl/dynamics/force.hpp>
#include <odl/dynamics/parameter.hpp>
#include <odl/frames/state.hpp>
#include <odl/time/epoch.hpp>

#include <memory>
#include <mutex>
#include <optional>
#include <vector>

namespace odl::harness {

class MemoizedForce final : public odl::dyn::Force {
public:
    explicit MemoizedForce(std::shared_ptr<const odl::dyn::Force> inner);

    [[nodiscard]] odl::dyn::ForceId id() const override;
    [[nodiscard]] const std::vector<odl::dyn::ParameterId>& consumes() const override;

    [[nodiscard]] odl::Result<odl::dyn::ForceEvaluation, odl::dyn::DynError>
    accel(const odl::time::Epoch& t,
          const odl::frames::Position<odl::frames::Frame::GCRS>& r_m,
          const odl::Vec3& v_m_per_s,
          const odl::dyn::ParameterSet& params,
          const odl::dyn::ParameterRegistry& registry) const override;

private:
    struct CacheEntry {
        std::optional<odl::time::Epoch> t;
        odl::Vec3 r_m;
        odl::Vec3 v_m_per_s;
        const void* registry_tag = nullptr;
        std::vector<double> consumed_values;
        std::optional<odl::dyn::ForceEvaluation> value;
    };

    std::shared_ptr<const odl::dyn::Force> inner_;
    std::vector<odl::dyn::ParameterId> empty_consumes_;
    mutable std::mutex mutex_;
    mutable CacheEntry cache_;
};

}  // namespace odl::harness
