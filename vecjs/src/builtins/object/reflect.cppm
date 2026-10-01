module;
#include <rstd/macro.hpp>

export module vecjs:builtins.object.reflect;
import :builtins.common;
import :execution.object.descriptor;
import :execution.object.list;
import :core.value.number;
import :execution.interpreter.request;
import rstd;
using namespace rstd::prelude;
using namespace rstd::literals;

export namespace vecjs::builtins::reflect {
inline auto handles(NativeFunction function) -> bool {
    return function >= NativeFunction::ReflectApply &&
           function <= NativeFunction::ReflectSetPrototypeOf;
}
template <class Context>
auto prepare_apply(Context &context, slice<Value> args, Span span)
    -> Result<CallPreparation, Diagnostic> {
    auto target = argument(args, 0);
    if (!context.is_callable(target))
        return Ok(CallPreparation::Abrupt(context.type_error("invalid Reflect target"_str)));
    auto list = rstd_try(array_like_list(context, argument(args, 2), span));
    if (list.is_Abrupt())
        return Ok(CallPreparation::Abrupt(rstd::move(list.as_Abrupt().value)));
    return Ok(CallPreparation::Call(
        CallRequest{target, argument(args, 1), rstd::move(list.as_List().values), span}));
}
template <class Context>
auto invoke(Context &context, NativeFunction function, slice<Value> args, Span span)
    -> Result<Completion, Diagnostic> {
    auto target = argument(args, 0), second = argument(args, 1);
    if (function == NativeFunction::ReflectApply) {
        auto prepared = rstd_try(prepare_apply(context, args, span));
        if (prepared.is_Abrupt())
            return Ok(rstd::move(prepared.as_Abrupt().value));
        const auto &call = prepared.as_Call().value;
        return context.call(call.callee, call.receiver, call.arguments.as_slice(), call.span);
    }
    if (function == NativeFunction::ReflectConstruct) {
        if (!context.is_constructor(target))
            return Ok(context.type_error("invalid Reflect target"_str));
        auto new_target = args.len() < usize(3) ? target : args[usize(2)];
        if (!context.is_constructor(new_target))
            return Ok(context.type_error("newTarget is not a constructor"_str));
        auto list = rstd_try(array_like_list(context, second, span));
        if (list.is_Abrupt())
            return Ok(rstd::move(list.as_Abrupt().value));
        auto values = list.as_List().values.as_slice();
        return context.construct(target, values, new_target, span);
    }
    if (!target.is_Object())
        return Ok(context.type_error("Reflect target is not an object"_str));
    auto &heap = context.heap();
    auto id = target.as_Object().id;
    switch (function) {
    case NativeFunction::ReflectGetPrototypeOf:
        return context.get_prototype(target, span);
    case NativeFunction::ReflectSetPrototypeOf:
        if (!second.is_Object() && !second.is_Null())
            return Ok(context.type_error("prototype is not an object or null"_str));
        return context.set_prototype(target, second, span);
    case NativeFunction::ReflectIsExtensible:
        return context.is_extensible(target, span);
    case NativeFunction::ReflectPreventExtensions:
        return context.prevent_extensions(target, span);
    case NativeFunction::ReflectOwnKeys: {
        auto queried = rstd_try(context.own_keys(target, span));
        if (queried.is_Abrupt())
            return Ok(rstd::move(queried.as_Abrupt().value));
        const auto &keys = queried.as_Keys().values;
        auto result = heap.make_array(0, Some(context.intrinsics().array_prototype)).unwrap();
        double index = 0;
        for (const auto &key : keys) {
            rstd_try(context.tick(span));
            (void)heap
                .define_data_property(result.value().as_Object().id,
                                      {number::to_string(index++), key.value()})
                .unwrap();
        }
        return normal(result.value());
    }
    default:
        break;
    }
    auto converted = rstd_try(coercion::to_property_key(context, second, span));
    if (converted.abrupt())
        return Ok(rstd::move(converted));
    auto key = PropertyKey::from_value(*converted.value());
    switch (function) {
    case NativeFunction::ReflectGet:
        return context.get(target, key, args.len() < usize(3) ? target : args[usize(2)], span);
    case NativeFunction::ReflectSet:
        return context.set(target, key, argument(args, 2),
                           args.len() < usize(4) ? target : args[usize(3)], span);
    case NativeFunction::ReflectHas:
        return context.has(target, key, span);
    case NativeFunction::ReflectDeleteProperty:
        return context.delete_property(target, key, span);
    case NativeFunction::ReflectGetOwnPropertyDescriptor: {
        auto queried = rstd_try(context.own_property(target, key, span));
        if (queried.is_Abrupt())
            return Ok(rstd::move(queried.as_Abrupt().value));
        return from_descriptor(context, queried.as_Property().value);
    }
    case NativeFunction::ReflectDefineProperty: {
        auto desc = rstd_try(descriptor(context, argument(args, 2), span));
        if (desc.is_Abrupt())
            return Ok(rstd::move(desc.as_Abrupt().value));
        return context.define(id, key, desc.as_Descriptor().value, span);
    }
    default:
        rstd::panic("invalid Reflect method");
    }
}
template <class Context> void initialize(Context &context, ObjectId global) {
    auto &heap = context.heap();
    auto object = heap.make_object(Some(context.intrinsics().object_prototype)).unwrap();
    auto id = object.value().as_Object().id;
    data(heap, global, "Reflect"_str, object.value());
    struct Method {
        NativeFunction function;
        ref<str> name;
        unsigned length;
    };
    const Method methods[] = {
        {NativeFunction::ReflectApply, "apply"_str, 3},
        {NativeFunction::ReflectConstruct, "construct"_str, 2},
        {NativeFunction::ReflectDefineProperty, "defineProperty"_str, 3},
        {NativeFunction::ReflectDeleteProperty, "deleteProperty"_str, 2},
        {NativeFunction::ReflectGet, "get"_str, 2},
        {NativeFunction::ReflectGetOwnPropertyDescriptor, "getOwnPropertyDescriptor"_str, 2},
        {NativeFunction::ReflectGetPrototypeOf, "getPrototypeOf"_str, 1},
        {NativeFunction::ReflectHas, "has"_str, 2},
        {NativeFunction::ReflectIsExtensible, "isExtensible"_str, 1},
        {NativeFunction::ReflectOwnKeys, "ownKeys"_str, 1},
        {NativeFunction::ReflectPreventExtensions, "preventExtensions"_str, 1},
        {NativeFunction::ReflectSet, "set"_str, 3},
        {NativeFunction::ReflectSetPrototypeOf, "setPrototypeOf"_str, 2}};
    for (auto entry : methods)
        method(context, id, entry.function, entry.name, entry.length);
    (void)heap
        .define_data_property(id, {context.symbols().well_known(WellKnownSymbol::ToStringTag),
                                   Value::String(text("Reflect"_str)), false, false, true})
        .unwrap();
}
} // namespace vecjs::builtins::reflect
