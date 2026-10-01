module;
#include <rstd/macro.hpp>
export module vecjs:builtins.object.legacy;
import :builtins.common;
import rstd;
using namespace rstd::prelude;
using namespace rstd::literals;

export namespace vecjs::builtins::object_legacy {
inline auto handles(NativeFunction function) -> bool {
    return function >= NativeFunction::ObjectProtoGet &&
           function <= NativeFunction::ObjectLookupSetter;
}
template <class Context>
auto invoke(Context &context, NativeFunction function, Value receiver, slice<Value> args, Span span)
    -> Result<Completion, Diagnostic> {
    auto &heap = context.heap();
    auto input = heap.root(receiver).unwrap();
    if (function == NativeFunction::ObjectProtoSet) {
        if (receiver.is_Null() || receiver.is_Undefined())
            return Ok(context.type_error("prototype receiver is null or undefined"_str));
        auto prototype = argument(args, 0);
        if ((!prototype.is_Object() && !prototype.is_Null()) || !receiver.is_Object())
            return normal(Value{});
        auto prototype_root = heap.root(prototype).unwrap();
        auto changed = rstd_try(context.set_prototype(receiver, prototype, span));
        if (changed.abrupt())
            return Ok(rstd::move(changed));
        if (!changed.value()->as_Boolean().value)
            return Ok(context.type_error("cannot set prototype"_str));
        return normal(Value{});
    }
    auto boxed = rstd_try(context.to_object(receiver, span));
    if (boxed.abrupt())
        return Ok(rstd::move(boxed));
    auto current = heap.root(*boxed.value()).unwrap();
    if (function == NativeFunction::ObjectProtoGet)
        return context.get_prototype(current.value(), span);
    bool defining = function == NativeFunction::ObjectDefineGetter ||
                    function == NativeFunction::ObjectDefineSetter;
    bool getter = function == NativeFunction::ObjectDefineGetter ||
                  function == NativeFunction::ObjectLookupGetter;
    auto accessor = heap.root(argument(args, 1)).unwrap();
    if (defining && !context.is_callable(accessor.value()))
        return Ok(context.type_error("accessor is not callable"_str));
    auto converted = rstd_try(coercion::to_property_key(context, argument(args, 0), span));
    if (converted.abrupt())
        return Ok(rstd::move(converted));
    auto key_root = heap.root(*converted.value()).unwrap();
    auto key = PropertyKey::from_value(key_root.value());
    if (defining) {
        PropertyDescriptor descriptor;
        descriptor.enumerable = Some(true);
        descriptor.configurable = Some(true);
        if (getter)
            descriptor.getter = Some(accessor.value());
        else
            descriptor.setter = Some(accessor.value());
        auto defined =
            rstd_try(define(context, current.value().as_Object().id, key, descriptor, span));
        return defined.abrupt() ? Ok(rstd::move(defined)) : normal(Value{});
    }
    for (;;) {
        rstd_try(context.tick(span));
        auto queried = rstd_try(context.own_property(current.value(), key, span));
        if (queried.is_Abrupt())
            return Ok(rstd::move(queried.as_Abrupt().value));
        const auto &property = queried.as_Property().value;
        if (property.is_some())
            return normal(property->accessor ? (getter ? property->getter : property->setter)
                                             : Value{});
        auto prototype = rstd_try(context.get_prototype(current.value(), span));
        if (prototype.abrupt())
            return Ok(rstd::move(prototype));
        if (prototype.value()->is_Null())
            return normal(Value{});
        current = heap.root(*prototype.value()).unwrap();
    }
}
template <class Context> void initialize(Context &context, ObjectId prototype) {
    method(context, prototype, NativeFunction::ObjectDefineGetter, "__defineGetter__"_str, 2);
    method(context, prototype, NativeFunction::ObjectDefineSetter, "__defineSetter__"_str, 2);
    method(context, prototype, NativeFunction::ObjectLookupGetter, "__lookupGetter__"_str, 1);
    method(context, prototype, NativeFunction::ObjectLookupSetter, "__lookupSetter__"_str, 1);
    auto getter = context.make_function(NativeFunction::ObjectProtoGet, "get __proto__"_str, 0);
    auto setter = context.make_function(NativeFunction::ObjectProtoSet, "set __proto__"_str, 1);
    context.heap()
        .define_accessor_property(
            prototype, {text("__proto__"_str), getter.value(), setter.value(), false, true})
        .unwrap();
}
} // namespace vecjs::builtins::object_legacy
