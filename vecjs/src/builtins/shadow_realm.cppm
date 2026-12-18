module;
#include <rstd/macro.hpp>

export module vecjs:builtins.shadow_realm;
import :builtins.common;
import :builtins.promise;
import rstd;
using namespace rstd::prelude;
using namespace rstd::literals;

export namespace vecjs::builtins::shadow_realm {
template <class Context>
auto wrap(Context &context, RealmId destination, Value value, Span span)
    -> Result<Completion, Diagnostic> {
    if (!value.is_Object())
        return normal(rstd::move(value));
    if (!context.is_callable(value))
        return Ok(context.type_error("cannot pass objects across a ShadowRealm boundary"_str));
    auto target = context.heap().root(value).unwrap();
    auto wrapper = context.make_wrapped_function(destination, value);
    auto copied = rstd_try(copy_name_and_length(context, wrapper.value(), value, ""_str, {}, span));
    if (copied.abrupt())
        return Ok(context.type_error("cannot wrap function"_str));
    return Ok(rstd::move(copied));
}

template <class Context>
auto call(Context &context, Value function, Value receiver, slice<Value> arguments, Span span)
    -> Result<Completion, Diagnostic> {
    auto &heap = context.heap();
    auto target = heap.root(function).unwrap();
    auto realm = heap.function_realm(function.as_Object().id, context.realm_id());
    if (realm.is_err())
        return Ok(context.type_error("wrapped function is revoked"_str));
    Vec<Root> roots;
    roots.push(heap.root(receiver).unwrap());
    for (const auto &value : arguments)
        roots.push(heap.root(value).unwrap());
    Vec<Value> args;
    for (const auto &value : arguments) {
        auto argument = rstd_try(wrap(context, *realm, value, span));
        if (argument.abrupt())
            return Ok(rstd::move(argument));
        roots.push(heap.root(*argument.value()).unwrap());
        args.push(rstd::move(argument).take_value());
    }
    auto self = rstd_try(wrap(context, *realm, receiver, span));
    if (self.abrupt())
        return Ok(rstd::move(self));
    roots.push(heap.root(*self.value()).unwrap());
    auto result = rstd_try(context.call(target.value(), *self.value(), args.as_slice(), span));
    if (result.abrupt())
        return Ok(context.type_error("wrapped function threw"_str));
    return wrap(context, context.realm_id(), rstd::move(result).take_value(), span);
}

template <class Context>
auto import_result(Context &context, const NativeClosure &closure, Value value, Span span)
    -> Result<Completion, Diagnostic> {
    const auto &reaction = closure.as_ShadowImport();
    if (reaction.reject || !value.is_Object())
        return Ok(context.type_error("ShadowRealm import failed"_str));
    auto object = context.heap().root(value).unwrap();
    auto own = rstd_try(context.own_property(value, reaction.name, span));
    if (own.is_Abrupt() || own.as_Property().value.is_none())
        return Ok(context.type_error("ShadowRealm export not found"_str));
    auto read = rstd_try(context.get(value, reaction.name, span));
    if (read.abrupt())
        return Ok(context.type_error("cannot read ShadowRealm export"_str));
    return wrap(context, context.realm_id(), rstd::move(read).take_value(), span);
}

template <class Context>
auto invoke(Context &context, NativeFunction function, Value receiver, slice<Value> args,
            Value new_target, Span span) -> Result<Completion, Diagnostic> {
    auto &heap = context.heap();
    if (function == NativeFunction::ShadowRealm) {
        if (new_target.is_Undefined())
            return Ok(context.type_error("ShadowRealm requires new"_str));
        auto prototype = rstd_try(
            prototype_from_constructor(context, new_target, PrototypeIntrinsic::ShadowRealm, span));
        if (prototype.abrupt())
            return Ok(rstd::move(prototype));
        auto parent = heap.root(*prototype.value()).unwrap();
        auto identity = context.create_realm();
        return normal(
            heap.make_shadow_realm(parent.value().as_Object().id, identity).unwrap().value());
    }
    auto realm = heap.shadow_realm(receiver);
    if (!realm)
        return Ok(context.type_error("invalid ShadowRealm receiver"_str));
    auto first = argument(args, 0);
    if (function == NativeFunction::ShadowRealmEvaluate) {
        if (!first.is_String())
            return Ok(context.type_error("ShadowRealm source must be a string"_str));
        auto result = rstd_try(context.shadow_eval(*realm, first, span));
        if (result.abrupt())
            return Ok(rstd::move(result));
        return wrap(context, context.realm_id(), rstd::move(result).take_value(), span);
    }
    auto specifier = heap.root(first).unwrap();
    auto name = heap.root(argument(args, 1)).unwrap();
    auto converted = rstd_try(coercion::to_string(context, specifier.value(), span));
    if (converted.abrupt())
        return Ok(rstd::move(converted));
    if (!name.value().is_String())
        return Ok(context.type_error("ShadowRealm export name must be a string"_str));
    auto imported = rstd_try(context.shadow_import(*realm, *converted.value(), span));
    if (imported.abrupt())
        return Ok(context.type_error("ShadowRealm import failed"_str));
    auto source = heap.root(*imported.value()).unwrap();
    auto result = rstd_try(promise::capability(
        context, Value::Object(context.intrinsics().promise_constructor), span));
    if (result.is_Abrupt())
        return Ok(rstd::move(result.as_Abrupt().completion));
    auto cap = rstd::move(result.as_Capability().value);
    auto roots = promise::retain(context, cap);
    auto fulfilled =
        context.make_closure(NativeClosure::ShadowImport(name.value().as_String().value, false), 1);
    auto rejected = context.make_closure(NativeClosure::ShadowImport(JsString{}, true), 1);
    return normal(promise::perform_then(context, source.value(), fulfilled.value(),
                                        rejected.value(), Some(rstd::move(cap))));
}

template <class Context> void initialize(Context &context, ObjectId global) {
    auto &heap = context.heap();
    auto prototype = context.intrinsics().shadow_realm_prototype;
    auto ctor = context.make_function(NativeFunction::ShadowRealm, "ShadowRealm"_str, 0);
    data(heap, global, "ShadowRealm"_str, ctor.value());
    (void)heap
        .define_data_property(
            ctor.value().as_Object().id,
            {text("prototype"_str), Value::Object(prototype), false, false, false})
        .unwrap();
    data(heap, prototype, "constructor"_str, ctor.value());
    method(context, prototype, NativeFunction::ShadowRealmEvaluate, "evaluate"_str, 1);
    method(context, prototype, NativeFunction::ShadowRealmImportValue, "importValue"_str, 2);
    (void)heap
        .define_data_property(prototype,
                              {JsSymbol::well_known(WellKnownSymbol::ToStringTag),
                               Value::String(text("ShadowRealm"_str)), false, false, true})
        .unwrap();
}
} // namespace vecjs::builtins::shadow_realm
