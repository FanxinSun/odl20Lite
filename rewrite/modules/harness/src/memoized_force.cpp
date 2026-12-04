#include <odl/harness/memoized_force.hpp>

#include <utility>

namespace odl::harness {

MemoizedForce::MemoizedForce(std::shared_ptr<const odl::dyn::Force> inner)
    : inner_(std::move(inner)) {}

odl::dyn::ForceId MemoizedForce::id() const {
    return inner_ ? inner_->id() : odl::dyn::ForceId{""};
}

const std::vector<odl::dyn::ParameterId>& MemoizedForce::consumes() const {
    return inner_ ? inner_->consumes() : empty_consumes_;
}

odl::Result<odl::dyn::ForceEvaluation, odl::dyn::DynError>
MemoizedForce::accel(const odl::time::Epoch& t,
                     const odl::frames::Position<odl::frames::Frame::GCRS>& r_m,
                     const odl::Vec3& v_m_per_s,
                     const odl::dyn::ParameterSet& params,
                     const odl::dyn::ParameterRegistry& registry) const {
    if (!inner_) {
        return odl::err(odl::dyn::DynError{"HARN-F-031", "MemoizedForce: null inner force"});
    }

    const auto& pids = inner_->consumes();
    std::vector<double> consumed_values;
    consumed_values.reserve(pids.size());
    for (const auto& pid : pids) {
        auto v = params.value(pid);
        if (!v) {
            return inner_->accel(t, r_m, v_m_per_s, params, registry);
        }
        consumed_values.push_back(*v);
    }

    const odl::Vec3 r_vec = r_m.metres();
    const void* tag = registry.tag().get();
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (cache_.value.has_value() && cache_.t.has_value() &&
            *cache_.t == t &&
            cache_.r_m.x == r_vec.x && cache_.r_m.y == r_vec.y && cache_.r_m.z == r_vec.z &&
            cache_.v_m_per_s.x == v_m_per_s.x && cache_.v_m_per_s.y == v_m_per_s.y && cache_.v_m_per_s.z == v_m_per_s.z &&
            cache_.registry_tag == tag &&
            cache_.consumed_values == consumed_values) {
            return *cache_.value;
        }
    }

    auto res = inner_->accel(t, r_m, v_m_per_s, params, registry);
    if (!res) {
        return res;
    }

    {
        std::lock_guard<std::mutex> lock(mutex_);
        cache_.t = t;
        cache_.r_m = r_vec;
        cache_.v_m_per_s = v_m_per_s;
        cache_.registry_tag = tag;
        cache_.consumed_values = std::move(consumed_values);
        cache_.value = *res;
    }
    return res;
}

}  // namespace odl::harness
