module;
#include <rstd/enum.hpp>
export module vecjs:execution.interpreter.elements;
export import :core.object;
export import :execution.environment.private_scope;
import rstd;
using rstd::rc::make_rc;
using rstd::rc::Rc;
using namespace rstd::prelude;
export namespace vecjs {
class PrivateElementData {
    RSTD_ENUM(PrivateElementData, (Field, (Value value;)), (Method, (Value value;)),
              (Accessor, (Value getter; Value setter;)))
};
struct PrivateElement {
    PrivateName name;
    PrivateElementData data;
    template <class V> void trace(V &value) const {
        if (data.is_Field())
            value(data.as_Field().value);
        else if (data.is_Method())
            value(data.as_Method().value);
        else {
            value(data.as_Accessor().getter);
            value(data.as_Accessor().setter);
        }
    }
};
class ClassFieldName {
    RSTD_ENUM(ClassFieldName, (Public, (PropertyKey key;)), (Private, (PrivateName name;)))
};
struct Decorator {
    Value function, receiver;
};
struct Decoration {
    Value value, setter;
    Vec<Value> initializers;
    Vec<Value> extra;
    template <class V> void trace(V &visit) const {
        visit(value);
        visit(setter);
        for (const auto &fn : initializers)
            visit(fn);
        for (const auto &fn : extra)
            visit(fn);
    }
};
struct ClassFieldDefinition {
    ClassFieldName name;
    Option<Value> initializer;
    Vec<Value> transforms;
    Vec<Value> extra;
    template <class V> void trace(V &value) const {
        if (name.is_Public())
            value(name.as_Public().key.value());
        if (initializer.is_some())
            value(*initializer);
        for (const auto &fn : transforms)
            value(fn);
        for (const auto &fn : extra)
            value(fn);
    }
};
class ClassInstanceElements {
    struct Data {
        Vec<ClassFieldDefinition> fields;
        Vec<PrivateElement> methods;
        Vec<Value> early;
    };
    Rc<Data> data_;

  public:
    ClassInstanceElements(Vec<ClassFieldDefinition> fields, Vec<PrivateElement> methods,
                          Vec<Value> early = {})
        : data_(make_rc<Data>(Data{rstd::move(fields), rstd::move(methods), rstd::move(early)})) {}
    auto initializers() const -> slice<Value> { return data_->early.as_slice(); }
    template <class V> void trace(V &value) const {
        for (const auto &fn : data_->early)
            value(fn);
        for (const auto &field : data_->fields)
            field.trace(value);
        for (const auto &method : data_->methods)
            method.trace(value);
    }
    template <class Owned, class Shared>
    void visit_symbol_ownership(Owned &, Shared &shared) const {
        shared(data_.get(), data_.strong_count(), [&](auto &visit) {
            auto value = [&](const Value &edge) {
                if (edge.is_Symbol())
                    visit(edge.as_Symbol().value);
            };
            trace(value);
        });
    }
    auto fields() const -> slice<ClassFieldDefinition> { return data_->fields.as_slice(); }
    auto private_methods() const -> slice<PrivateElement> { return data_->methods.as_slice(); }
};

} // namespace vecjs
