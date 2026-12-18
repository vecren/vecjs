module;
#include <rstd/enum.hpp>
export module vecjs:core.promise;
export import :execution.completion;
export import :execution.realm.id;
import rstd;
using namespace rstd::prelude;

export namespace vecjs {
enum class PromiseState { Pending, Fulfilled, Rejected };
struct PromiseCapability {
    Value promise;
    Value resolve;
    Value reject;
    template <class Visit> void trace(Visit &visit) const {
        visit(promise);
        visit(resolve);
        visit(reject);
    }
};
enum class PromiseGroupKind { All, AllSettled, Any };
struct PromiseGroup {
    PromiseGroupKind kind;
    PromiseCapability capability;
    Vec<Value> values;
    usize remaining{1};
    Option<Vec<Value>> keys{};
    template <class Visit> void trace(Visit &visit) const {
        capability.trace(visit);
        if (keys)
            for (const auto &key : *keys)
                visit(key);
        for (const auto &value : values)
            visit(value);
    }
};
class PromiseCapabilityResult {
    RSTD_ENUM(PromiseCapabilityResult, (Capability, (PromiseCapability value;)),
              (Abrupt, (Completion completion;)))
};
struct PromiseReaction {
    Option<PromiseCapability> capability;
    Value handler;
    bool reject{};
    template <class Visit> void trace(Visit &visit) const {
        if (capability.is_some())
            capability->trace(visit);
        visit(handler);
    }
};
struct PromiseSnapshot {
    PromiseState state;
    Value result;
    bool handled;
};
class PromiseJob {
    RSTD_ENUM(PromiseJob, (Thenable, (Value promise; Value thenable; Value method;)),
              (Reaction, (PromiseReaction reaction; Value argument;)))
  public:
    auto callback() const -> Option<Value> {
        auto value = is_Thenable() ? as_Thenable().method : as_Reaction().reaction.handler;
        return value.is_Undefined() ? None<Value>() : Some(rstd::move(value));
    }
    template <class Resolve>
    auto realm(RealmId current, Resolve &&resolve) const -> Option<RealmId> {
        auto function = callback();
        if (function.is_none())
            return None();
        auto identity = resolve(*function);
        return Some(identity.is_ok() ? identity.unwrap() : current);
    }
    template <class Visit> void trace(Visit &visit) const {
        if (is_Thenable()) {
            visit(as_Thenable().promise);
            visit(as_Thenable().thenable);
            visit(as_Thenable().method);
        } else {
            as_Reaction().reaction.trace(visit);
            visit(as_Reaction().argument);
        }
    }
};
} // namespace vecjs
