module;
#include <rstd/enum.hpp>
#include <rstd/macro.hpp>

export module vecjs:execution.object.proxy;
import :execution.object.result;
export import :execution.interpreter.request;
import :execution.object.descriptor;
import :execution.object.list;
import rstd;
using namespace rstd::prelude;
using namespace rstd::literals;

export namespace vecjs::proxy_operations {
class Prepared {
    RSTD_ENUM(Prepared, (Ready, (Root target; Root handler; Root trap;)),
              (Abrupt, (Completion value;)))
};
template <class Context>
auto prepare(Context &context, const ProxySnapshot &snapshot, ref<str> name, Span span)
    -> Result<Prepared, Diagnostic> {
    if (snapshot.revoked())
        return Ok(Prepared::Abrupt(context.type_error("proxy has been revoked"_str)));
    auto target = context.heap().root(snapshot.target).unwrap();
    auto handler = context.heap().root(snapshot.handler).unwrap();
    auto method = rstd_try(context.get(handler.value(), JsString::from_utf8(name), span));
    if (method.abrupt())
        return Ok(Prepared::Abrupt(rstd::move(method)));
    Value trap = *method.value();
    if (trap.is_Null())
        trap = Value{};
    if (!trap.is_Undefined() && !context.is_callable(trap))
        return Ok(Prepared::Abrupt(context.type_error("proxy trap is not callable"_str)));
    return Ok(Prepared::Ready(rstd::move(target), rstd::move(handler),
                              context.heap().root(trap).unwrap()));
}
template <class Context>
auto get_prototype(Context &context, const ProxySnapshot &snapshot, Span span)
    -> Result<Completion, Diagnostic> {
    auto prepared = rstd_try(prepare(context, snapshot, "getPrototypeOf"_str, span));
    if (prepared.is_Abrupt())
        return Ok(rstd::move(prepared.as_Abrupt().value));
    auto &p = prepared.as_Ready();
    if (p.trap.value().is_Undefined())
        return context.get_prototype(p.target.value(), span);
    Value args[] = {p.target.value()};
    auto result = rstd_try(context.call(
        p.trap.value(), p.handler.value(),
        slice<Value>::from_raw_parts(args, usize(sizeof(args) / sizeof(Value))), span));
    if (result.abrupt())
        return Ok(rstd::move(result));
    auto prototype = context.heap().root(*result.value()).unwrap();
    if (!prototype.value().is_Object() && !prototype.value().is_Null())
        return Ok(context.type_error("proxy prototype is not an object or null"_str));
    auto extensible = rstd_try(context.is_extensible(p.target.value(), span));
    if (extensible.abrupt())
        return Ok(rstd::move(extensible));
    if (!extensible.value()->as_Boolean().value) {
        auto actual = rstd_try(context.get_prototype(p.target.value(), span));
        if (actual.abrupt())
            return Ok(rstd::move(actual));
        if (!same_value(*actual.value(), prototype.value()))
            return Ok(context.type_error("proxy prototype invariant violated"_str));
    }
    return Ok(Completion::normal(prototype.value()));
}
template <class Context>
auto set_prototype(Context &context, const ProxySnapshot &snapshot, Value prototype, Span span)
    -> Result<Completion, Diagnostic> {
    auto root = context.heap().root(prototype).unwrap();
    auto prepared = rstd_try(prepare(context, snapshot, "setPrototypeOf"_str, span));
    if (prepared.is_Abrupt())
        return Ok(rstd::move(prepared.as_Abrupt().value));
    auto &p = prepared.as_Ready();
    if (p.trap.value().is_Undefined())
        return context.set_prototype(p.target.value(), prototype, span);
    Value args[] = {p.target.value(), prototype};
    auto result = rstd_try(context.call(
        p.trap.value(), p.handler.value(),
        slice<Value>::from_raw_parts(args, usize(sizeof(args) / sizeof(Value))), span));
    if (result.abrupt())
        return Ok(rstd::move(result));
    if (!result.value()->to_boolean())
        return Ok(Completion::normal(Value::Boolean(false)));
    auto extensible = rstd_try(context.is_extensible(p.target.value(), span));
    if (extensible.abrupt())
        return Ok(rstd::move(extensible));
    if (!extensible.value()->as_Boolean().value) {
        auto actual = rstd_try(context.get_prototype(p.target.value(), span));
        if (actual.abrupt())
            return Ok(rstd::move(actual));
        if (!same_value(*actual.value(), prototype))
            return Ok(context.type_error("proxy prototype invariant violated"_str));
    }
    return Ok(Completion::normal(Value::Boolean(true)));
}
template <class Context>
auto extensibility(Context &context, const ProxySnapshot &snapshot, bool prevent, Span span)
    -> Result<Completion, Diagnostic> {
    auto prepared = rstd_try(
        prepare(context, snapshot, prevent ? "preventExtensions"_str : "isExtensible"_str, span));
    if (prepared.is_Abrupt())
        return Ok(rstd::move(prepared.as_Abrupt().value));
    auto &p = prepared.as_Ready();
    if (p.trap.value().is_Undefined())
        return prevent ? context.prevent_extensions(p.target.value(), span)
                       : context.is_extensible(p.target.value(), span);
    Value args[] = {p.target.value()};
    auto result = rstd_try(context.call(
        p.trap.value(), p.handler.value(),
        slice<Value>::from_raw_parts(args, usize(sizeof(args) / sizeof(Value))), span));
    if (result.abrupt())
        return Ok(rstd::move(result));
    bool success = result.value()->to_boolean();
    if (prevent && !success)
        return Ok(Completion::normal(Value::Boolean(false)));
    auto actual = rstd_try(context.is_extensible(p.target.value(), span));
    if (actual.abrupt())
        return Ok(rstd::move(actual));
    if (prevent ? actual.value()->as_Boolean().value
                : actual.value()->as_Boolean().value != success)
        return Ok(context.type_error("proxy extensibility invariant violated"_str));
    return Ok(Completion::normal(Value::Boolean(success)));
}
template <class Context>
auto own_property(Context &context, const ProxySnapshot &snapshot, const PropertyKey &key,
                  Span span) -> Result<OwnPropertyResult, Diagnostic> {
    auto prepared = rstd_try(prepare(context, snapshot, "getOwnPropertyDescriptor"_str, span));
    if (prepared.is_Abrupt())
        return Ok(OwnPropertyResult::Abrupt(rstd::move(prepared.as_Abrupt().value)));
    auto &p = prepared.as_Ready();
    if (p.trap.value().is_Undefined())
        return context.own_property(p.target.value(), key, span);
    Value args[] = {p.target.value(), key.value()};
    auto result = rstd_try(context.call(
        p.trap.value(), p.handler.value(),
        slice<Value>::from_raw_parts(args, usize(sizeof(args) / sizeof(Value))), span));
    if (result.abrupt())
        return Ok(OwnPropertyResult::Abrupt(rstd::move(result)));
    auto returned = context.heap().root(*result.value()).unwrap();
    if (!returned.value().is_Object() && !returned.value().is_Undefined())
        return Ok(OwnPropertyResult::Abrupt(context.type_error("invalid proxy descriptor"_str)));
    auto actual = rstd_try(context.own_property(p.target.value(), key, span));
    if (actual.is_Abrupt())
        return Ok(rstd::move(actual));
    const auto &current = actual.as_Property().value;
    if (returned.value().is_Undefined()) {
        if (current.is_none())
            return Ok(OwnPropertyResult::property(context.heap(), None()));
        if (!current->configurable)
            return Ok(
                OwnPropertyResult::Abrupt(context.type_error("proxy hides fixed property"_str)));
        auto extensible = rstd_try(context.is_extensible(p.target.value(), span));
        if (extensible.abrupt())
            return Ok(OwnPropertyResult::Abrupt(rstd::move(extensible)));
        if (!extensible.value()->as_Boolean().value)
            return Ok(
                OwnPropertyResult::Abrupt(context.type_error("proxy hides sealed property"_str)));
        return Ok(OwnPropertyResult::property(context.heap(), None()));
    }
    auto extensible = rstd_try(context.is_extensible(p.target.value(), span));
    if (extensible.abrupt())
        return Ok(OwnPropertyResult::Abrupt(rstd::move(extensible)));
    auto converted = rstd_try(builtins::descriptor(context, returned.value(), span));
    if (converted.is_Abrupt())
        return Ok(OwnPropertyResult::Abrupt(rstd::move(converted.as_Abrupt().value)));
    auto property = complete_property(key, converted.as_Descriptor().value);
    auto descriptor = property_descriptor(property);
    if (!compatible_property_descriptor(extensible.value()->as_Boolean().value, descriptor,
                                        current) ||
        (!property.configurable &&
         (current.is_none() || current->configurable ||
          (!property.accessor && !property.writable && current->writable))))
        return Ok(OwnPropertyResult::Abrupt(
            context.type_error("proxy descriptor invariant violated"_str)));
    return Ok(OwnPropertyResult::property(context.heap(), Some(rstd::move(property))));
}
template <class Context>
auto get(Context &context, const ProxySnapshot &snapshot, const PropertyKey &key, Value receiver,
         Span span) -> Result<Completion, Diagnostic> {
    auto receiver_root = context.heap().root(receiver).unwrap();
    auto prepared = rstd_try(prepare(context, snapshot, "get"_str, span));
    if (prepared.is_Abrupt())
        return Ok(rstd::move(prepared.as_Abrupt().value));
    auto &p = prepared.as_Ready();
    if (p.trap.value().is_Undefined())
        return context.get(p.target.value(), key, receiver, span);
    Value args[] = {p.target.value(), key.value(), receiver};
    auto result = rstd_try(context.call(
        p.trap.value(), p.handler.value(),
        slice<Value>::from_raw_parts(args, usize(sizeof(args) / sizeof(Value))), span));
    if (result.abrupt())
        return Ok(rstd::move(result));
    auto root = context.heap().root(*result.value()).unwrap();
    auto actual = rstd_try(context.own_property(p.target.value(), key, span));
    if (actual.is_Abrupt())
        return Ok(rstd::move(actual.as_Abrupt().value));
    const auto &property = actual.as_Property().value;
    if (property.is_some() && !property->configurable) {
        if ((!property->accessor && !property->writable &&
             !same_value(property->value, root.value())) ||
            (property->accessor && property->getter.is_Undefined() && !root.value().is_Undefined()))
            return Ok(context.type_error("proxy get invariant violated"_str));
    }
    return Ok(Completion::normal(root.value()));
}
template <class Context>
auto set(Context &context, const ProxySnapshot &snapshot, const PropertyKey &key, Value value,
         Value receiver, Span span) -> Result<Completion, Diagnostic> {
    auto receiver_root = context.heap().root(receiver).unwrap();
    auto value_root = context.heap().root(value).unwrap();
    auto prepared = rstd_try(prepare(context, snapshot, "set"_str, span));
    if (prepared.is_Abrupt())
        return Ok(rstd::move(prepared.as_Abrupt().value));
    auto &p = prepared.as_Ready();
    if (p.trap.value().is_Undefined())
        return context.set(p.target.value(), key, value, receiver, span);
    Value args[] = {p.target.value(), key.value(), value, receiver};
    auto result = rstd_try(context.call(
        p.trap.value(), p.handler.value(),
        slice<Value>::from_raw_parts(args, usize(sizeof(args) / sizeof(Value))), span));
    if (result.abrupt())
        return Ok(rstd::move(result));
    if (!result.value()->to_boolean())
        return Ok(Completion::normal(Value::Boolean(false)));
    auto actual = rstd_try(context.own_property(p.target.value(), key, span));
    if (actual.is_Abrupt())
        return Ok(rstd::move(actual.as_Abrupt().value));
    const auto &property = actual.as_Property().value;
    if (property.is_some() && !property->configurable) {
        if ((!property->accessor && !property->writable && !same_value(property->value, value)) ||
            (property->accessor && property->setter.is_Undefined()))
            return Ok(context.type_error("proxy set invariant violated"_str));
    }
    return Ok(Completion::normal(Value::Boolean(true)));
}
template <class Context>
auto has_or_delete(Context &context, const ProxySnapshot &snapshot, const PropertyKey &key,
                   bool deleting, Span span) -> Result<Completion, Diagnostic> {
    auto prepared =
        rstd_try(prepare(context, snapshot, deleting ? "deleteProperty"_str : "has"_str, span));
    if (prepared.is_Abrupt())
        return Ok(rstd::move(prepared.as_Abrupt().value));
    auto &p = prepared.as_Ready();
    if (p.trap.value().is_Undefined())
        return deleting ? context.delete_property(p.target.value(), key, span)
                        : context.has(p.target.value(), key, span);
    Value args[] = {p.target.value(), key.value()};
    auto result = rstd_try(context.call(
        p.trap.value(), p.handler.value(),
        slice<Value>::from_raw_parts(args, usize(sizeof(args) / sizeof(Value))), span));
    if (result.abrupt())
        return Ok(rstd::move(result));
    bool success = result.value()->to_boolean();
    if (success == deleting) {
        auto actual = rstd_try(context.own_property(p.target.value(), key, span));
        if (actual.is_Abrupt())
            return Ok(rstd::move(actual.as_Abrupt().value));
        const auto &property = actual.as_Property().value;
        if (property.is_some()) {
            if (!property->configurable)
                return Ok(context.type_error("proxy hides fixed property"_str));
            auto extensible = rstd_try(context.is_extensible(p.target.value(), span));
            if (extensible.abrupt())
                return Ok(rstd::move(extensible));
            if (!extensible.value()->as_Boolean().value)
                return Ok(context.type_error("proxy hides sealed property"_str));
        }
    }
    return Ok(Completion::normal(Value::Boolean(success)));
}
template <class Context>
auto define(Context &context, const ProxySnapshot &snapshot, const PropertyKey &key,
            const PropertyDescriptor &descriptor, Span span) -> Result<Completion, Diagnostic> {
    Vec<Root> roots;
    const Option<Value> *fields[] = {&descriptor.value, &descriptor.getter, &descriptor.setter};
    for (const auto *field : fields)
        if (field->is_some())
            roots.push(context.heap().root(**field).unwrap());
    auto prepared = rstd_try(prepare(context, snapshot, "defineProperty"_str, span));
    if (prepared.is_Abrupt())
        return Ok(rstd::move(prepared.as_Abrupt().value));
    auto &p = prepared.as_Ready();
    if (p.trap.value().is_Undefined())
        return context.define(p.target.value().as_Object().id, key, descriptor, span);
    auto object = builtins::from_descriptor(context, descriptor);
    Value args[] = {p.target.value(), key.value(), object.value()};
    auto result = rstd_try(context.call(
        p.trap.value(), p.handler.value(),
        slice<Value>::from_raw_parts(args, usize(sizeof(args) / sizeof(Value))), span));
    if (result.abrupt())
        return Ok(rstd::move(result));
    if (!result.value()->to_boolean())
        return Ok(Completion::normal(Value::Boolean(false)));
    auto actual = rstd_try(context.own_property(p.target.value(), key, span));
    if (actual.is_Abrupt())
        return Ok(rstd::move(actual.as_Abrupt().value));
    auto extensible = rstd_try(context.is_extensible(p.target.value(), span));
    if (extensible.abrupt())
        return Ok(rstd::move(extensible));
    const auto &current = actual.as_Property().value;
    bool fixed = descriptor.configurable.is_some() && !*descriptor.configurable;
    if (!compatible_property_descriptor(extensible.value()->as_Boolean().value, descriptor,
                                        current) ||
        (fixed && (current.is_none() || current->configurable)) ||
        (current.is_some() && !current->accessor && !current->configurable && current->writable &&
         descriptor.writable.is_some() && !*descriptor.writable))
        return Ok(context.type_error("proxy definition invariant violated"_str));
    return Ok(Completion::normal(Value::Boolean(true)));
}
template <class Context>
auto own_keys(Context &context, const ProxySnapshot &snapshot, Span span)
    -> Result<OwnKeysResult, Diagnostic> {
    auto prepared = rstd_try(prepare(context, snapshot, "ownKeys"_str, span));
    if (prepared.is_Abrupt())
        return Ok(OwnKeysResult::Abrupt(rstd::move(prepared.as_Abrupt().value)));
    auto &p = prepared.as_Ready();
    if (p.trap.value().is_Undefined())
        return context.own_keys(p.target.value(), span);
    Value args[] = {p.target.value()};
    auto result = rstd_try(context.call(
        p.trap.value(), p.handler.value(),
        slice<Value>::from_raw_parts(args, usize(sizeof(args) / sizeof(Value))), span));
    if (result.abrupt())
        return Ok(OwnKeysResult::Abrupt(rstd::move(result)));
    auto list = rstd_try(builtins::array_like_list(context, *result.value(), span,
                                                   builtins::ListElementType::PropertyKey));
    if (list.is_Abrupt())
        return Ok(OwnKeysResult::Abrupt(rstd::move(list.as_Abrupt().value)));
    Vec<PropertyKey> keys;
    for (const auto &value : list.as_List().values) {
        PropertyKey key = PropertyKey::from_value(value);
        for (const auto &other : keys) {
            rstd_try(context.tick(span));
            if (key == other)
                return Ok(OwnKeysResult::Abrupt(context.type_error("duplicate proxy key"_str)));
        }
        keys.push(rstd::move(key));
    }
    auto extensible = rstd_try(context.is_extensible(p.target.value(), span));
    if (extensible.abrupt())
        return Ok(OwnKeysResult::Abrupt(rstd::move(extensible)));
    auto actual = rstd_try(context.own_keys(p.target.value(), span));
    if (actual.is_Abrupt())
        return Ok(rstd::move(actual));
    Vec<PropertyKey> required;
    for (const auto &key : actual.as_Keys().values) {
        rstd_try(context.tick(span));
        auto property = rstd_try(context.own_property(p.target.value(), key, span));
        if (property.is_Abrupt())
            return Ok(OwnKeysResult::Abrupt(rstd::move(property.as_Abrupt().value)));
        const auto &current = property.as_Property().value;
        if (!extensible.value()->as_Boolean().value ||
            (current.is_some() && !current->configurable))
            required.push(PropertyKey(key));
    }
    for (const auto &key : required) {
        bool present = false;
        for (const auto &other : keys) {
            rstd_try(context.tick(span));
            if (key == other)
                present = true;
        }
        if (!present)
            return Ok(OwnKeysResult::Abrupt(context.type_error("missing proxy key"_str)));
    }
    if (!extensible.value()->as_Boolean().value && keys.len() != actual.as_Keys().values.len())
        return Ok(OwnKeysResult::Abrupt(context.type_error("extra proxy key"_str)));
    return Ok(OwnKeysResult::Keys(rstd::move(keys)));
}
template <class Context>
auto prepare_call(Context &context, const ProxySnapshot &snapshot, Value receiver,
                  slice<Value> arguments, Span span) -> Result<CallPreparation, Diagnostic> {
    auto receiver_root = context.heap().root(receiver).unwrap();
    Vec<Root> roots;
    for (const auto &argument : arguments)
        roots.push(context.heap().root(argument).unwrap());
    auto prepared = rstd_try(prepare(context, snapshot, "apply"_str, span));
    if (prepared.is_Abrupt())
        return Ok(CallPreparation::Abrupt(rstd::move(prepared.as_Abrupt().value)));
    auto &p = prepared.as_Ready();
    Vec<Value> forwarded;
    if (p.trap.value().is_Undefined()) {
        for (const auto &argument : arguments)
            forwarded.push(Value(argument));
        return Ok(CallPreparation::Call(
            CallRequest{p.target.value(), receiver, rstd::move(forwarded), span}));
    }
    auto array = rstd_try(builtins::array_from_list(context, arguments, span));
    forwarded.push(p.target.value());
    forwarded.push(Value(receiver));
    forwarded.push(array.value());
    return Ok(CallPreparation::Call(
        CallRequest{p.trap.value(), p.handler.value(), rstd::move(forwarded), span}));
}
template <class Context>
auto call(Context &context, const ProxySnapshot &snapshot, Value receiver, slice<Value> arguments,
          Value new_target, Span span) -> Result<Completion, Diagnostic> {
    if (new_target.is_Undefined()) {
        auto prepared = rstd_try(prepare_call(context, snapshot, receiver, arguments, span));
        if (prepared.is_Abrupt())
            return Ok(rstd::move(prepared.as_Abrupt().value));
        const auto &call = prepared.as_Call().value;
        return context.call(call.callee, call.receiver, call.arguments.as_slice(), call.span);
    }
    auto receiver_root = context.heap().root(receiver).unwrap();
    auto new_target_root = context.heap().root(new_target).unwrap();
    Vec<Root> roots;
    for (const auto &argument : arguments)
        roots.push(context.heap().root(argument).unwrap());
    bool constructing = !new_target.is_Undefined();
    auto prepared =
        rstd_try(prepare(context, snapshot, constructing ? "construct"_str : "apply"_str, span));
    if (prepared.is_Abrupt())
        return Ok(rstd::move(prepared.as_Abrupt().value));
    auto &p = prepared.as_Ready();
    if (p.trap.value().is_Undefined())
        return constructing ? context.construct(p.target.value(), arguments, new_target, span)
                            : context.call(p.target.value(), receiver, arguments, span);
    auto array = rstd_try(builtins::array_from_list(context, arguments, span));
    Value args[] = {p.target.value(), constructing ? array.value() : receiver,
                    constructing ? new_target : array.value()};
    auto result = rstd_try(context.call(
        p.trap.value(), p.handler.value(),
        slice<Value>::from_raw_parts(args, usize(sizeof(args) / sizeof(Value))), span));
    if (result.abrupt())
        return Ok(rstd::move(result));
    if (constructing && !result.value()->is_Object())
        return Ok(context.type_error("proxy construct result is not an object"_str));
    return Ok(rstd::move(result));
}
} // namespace vecjs::proxy_operations
