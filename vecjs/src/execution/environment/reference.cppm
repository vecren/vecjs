module;
#include <rstd/enum.hpp>

export module vecjs:execution.environment.reference;
export import :execution.completion;
export import :execution.environment.private_scope;
import :execution.environment.record;
import :core.object;
import rstd;

using namespace rstd::prelude;

export namespace vecjs {
class ReferenceBase {
    RSTD_ENUM(ReferenceBase, (Unresolvable),
              (Declarative, (EnvironmentId environment; Option<DeclarativeBindingSlot> slot;)),
              (ObjectEnvironment, (ObjectId object; bool with_environment{};
                                   Option<OrdinaryDataSlot> slot;)),
              (Private, (Value base; PrivateName name;)),
              (Property, (Value base; Value key; bool super_reference{}; Value this_value;)))
};
struct Reference {
    ReferenceBase base;
    JsString name;
    bool strict;
    auto property_reference() const -> bool { return base.is_Property() || base.is_Private(); }
    auto with_base() const -> Value {
        if (base.is_ObjectEnvironment() && base.as_ObjectEnvironment().with_environment)
            return Value::Object(base.as_ObjectEnvironment().object);
        return Value{};
    }
    template <class VisitValue, class VisitEnvironment>
    void trace(VisitValue &visit_value, VisitEnvironment &visit_environment) const {
        if (base.is_Property()) {
            const auto &property = base.as_Property();
            visit_value(property.base);
            visit_value(property.key);
            if (property.super_reference)
                visit_value(property.this_value);
        } else if (base.is_Private())
            visit_value(base.as_Private().base);
        else if (base.is_Declarative())
            visit_environment(base.as_Declarative().environment);
        else if (base.is_ObjectEnvironment())
            visit_value(Value::Object(base.as_ObjectEnvironment().object));
    }
    static auto property(Value base, Value key, bool strict = false) -> Reference {
        return {ReferenceBase::Property(rstd::move(base), rstd::move(key)), JsString{}, strict};
    }
    static auto super_property(Value base, Value key, Value receiver, bool strict) -> Reference {
        return {
            ReferenceBase::Property(rstd::move(base), rstd::move(key), true, rstd::move(receiver)),
            JsString{}, strict};
    }
};

class BindingTarget {
    RSTD_ENUM(BindingTarget, (Declarative, (DeclarativeBindingSlot slot;)),
              (Global, (OrdinaryDataSlot slot;)))
  public:
    template <class VisitValue, class VisitEnvironment>
    void trace(VisitValue &value, VisitEnvironment &environment) const {
        if (is_Declarative())
            environment(as_Declarative().slot.environment());
        else
            value(Value::Object(as_Global().slot.object()));
    }
    auto materialize(const JsString &name, bool strict) const -> Reference {
        if (is_Declarative()) {
            auto slot = as_Declarative().slot;
            return {ReferenceBase::Declarative(slot.environment(), Some(slot)), name, strict};
        }
        auto slot = as_Global().slot;
        return {ReferenceBase::ObjectEnvironment(slot.object(), false, Some(slot)), name, strict};
    }
};

class ReferenceResult {
    RSTD_ENUM(ReferenceResult, (Reference, (vecjs::Reference value;)),
              (Abrupt, (Completion completion;)))
};

class OperandResult {
    RSTD_ENUM(OperandResult, (Value, (vecjs::Value value;)), (Reference, (vecjs::Reference value;)),
              (Abrupt, (Completion completion;)))
  public:
    static auto from_completion(Completion completion) -> OperandResult {
        if (completion.abrupt())
            return Abrupt(rstd::move(completion));
        return Value(*completion.value());
    }
    template <class VisitValue, class VisitEnvironment>
    void trace(VisitValue &value, VisitEnvironment &environment) const {
        if (is_Value())
            value(as_Value().value);
        else if (is_Reference())
            as_Reference().value.trace(value, environment);
        else
            as_Abrupt().completion.trace(value);
    }
};

} // namespace vecjs
