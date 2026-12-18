module;
#include <rstd/macro.hpp>
export module vecjs:builtins.error;
export import :builtins.common;
import :execution.object.list;
import :core.array.iterator.core;
import rstd;
using namespace rstd::prelude;
using namespace rstd::literals;

export namespace vecjs::builtins::error {
inline auto index(NativeFunction function) -> unsigned {
    switch (function) {
    case NativeFunction::Error:
        return 0;
    case NativeFunction::EvalError:
        return 1;
    case NativeFunction::RangeError:
        return 2;
    case NativeFunction::ReferenceError:
        return 3;
    case NativeFunction::SyntaxError:
        return 4;
    case NativeFunction::TypeError:
        return 5;
    case NativeFunction::URIError:
        return 6;
    case NativeFunction::AggregateError:
        return 7;
    case NativeFunction::SuppressedError:
        return 8;
    default:
        rstd::panic("invalid error constructor");
    }
}
inline auto prototype_intrinsic(NativeFunction function) -> PrototypeIntrinsic {
    constexpr PrototypeIntrinsic prototypes[] = {
        PrototypeIntrinsic::Error,          PrototypeIntrinsic::EvalError,
        PrototypeIntrinsic::RangeError,     PrototypeIntrinsic::ReferenceError,
        PrototypeIntrinsic::SyntaxError,    PrototypeIntrinsic::TypeError,
        PrototypeIntrinsic::URIError,       PrototypeIntrinsic::AggregateError,
        PrototypeIntrinsic::SuppressedError};
    return prototypes[index(function)];
}
inline auto handles(NativeFunction function) -> bool {
    return (function >= NativeFunction::Error && function <= NativeFunction::ErrorSetStack) ||
           function == NativeFunction::ErrorToString;
}
template <class Context>
auto install_errors(Context &context, Value object, slice<Value> values, Span span)
    -> Result<rstd::empty, Diagnostic> {
    auto root = context.heap().root(object).unwrap();
    auto array = rstd_try(array_from_list(context, values, span));
    data(context.heap(), object.as_Object().id, "errors"_str, array.value());
    return Ok(rstd::empty{});
}
template <class Context>
auto aggregate(Context &context, slice<Value> values, Span span) -> Result<Root, Diagnostic> {
    auto object = context.heap().make_error(context.intrinsics().error_prototypes[7]).unwrap();
    rstd_try(install_errors(context, object.value(), values, span));
    return Ok(rstd::move(object));
}
template <class Context>
auto install_cause(Context &context, Value object, Value options, Span span)
    -> Result<Completion, Diagnostic> {
    auto root = context.heap().root(object).unwrap();
    auto options_root = context.heap().root(options).unwrap();
    if (options.is_Object()) {
        auto exists = rstd_try(context.has(options, text("cause"_str), span));
        if (exists.abrupt())
            return Ok(rstd::move(exists));
        if (exists.value()->to_boolean()) {
            auto cause = rstd_try(context.get(options, text("cause"_str), span));
            if (cause.abrupt())
                return Ok(rstd::move(cause));
            data(context.heap(), object.as_Object().id, "cause"_str, *cause.value());
        }
    }
    return normal(object);
}
template <class Context>
auto invoke(Context &context, NativeFunction function, Value callee, Value receiver,
            slice<Value> args, Value new_target, Span span) -> Result<Completion, Diagnostic> {
    if (function == NativeFunction::ErrorIsError)
        return normal(Value::Boolean(context.heap().is_error(argument(args, 0))));
    if (function == NativeFunction::ErrorGetStack || function == NativeFunction::ErrorSetStack) {
        if (!receiver.is_Object())
            return Ok(context.type_error("invalid stack receiver"_str));
        if (function == NativeFunction::ErrorGetStack)
            return normal(context.heap().error_stack(receiver.as_Object().id));
        if (!argument(args, 0).is_String())
            return Ok(context.type_error("stack must be a string"_str));
        if (receiver.as_Object().id == context.intrinsics().error_prototypes[0])
            return Ok(context.type_error("cannot assign Error.prototype.stack"_str));
        return set_ignoring_prototype(context, receiver, text("stack"_str), argument(args, 0),
                                      span);
    }
    if (function == NativeFunction::ErrorToString) {
        if (!receiver.is_Object())
            return Ok(context.type_error("error receiver is not an object"_str));
        auto name = rstd_try(context.get(receiver, text("name"_str), span));
        if (name.abrupt())
            return Ok(rstd::move(name));
        auto name_string = rstd_try(coercion::to_string(
            context,
            name.value()->is_Undefined() ? Value::String(text("Error"_str)) : *name.value(), span));
        if (name_string.abrupt())
            return Ok(rstd::move(name_string));
        auto message = rstd_try(context.get(receiver, text("message"_str), span));
        if (message.abrupt())
            return Ok(rstd::move(message));
        auto message_string = rstd_try(coercion::to_string(
            context, message.value()->is_Undefined() ? Value::String(JsString{}) : *message.value(),
            span));
        if (message_string.abrupt())
            return Ok(rstd::move(message_string));
        const auto &a = name_string.value()->as_String().value,
                   &b = message_string.value()->as_String().value;
        return normal(Value::String(a.empty()   ? b
                                    : b.empty() ? a
                                                : a.concat(text(": "_str)).concat(b)));
    }
    auto &heap = context.heap();
    bool aggregate = function == NativeFunction::AggregateError;
    bool suppressed = function == NativeFunction::SuppressedError;
    auto message = argument(args, suppressed ? 2 : aggregate ? 1 : 0);
    auto options = argument(args, aggregate ? 2 : 1);
    auto proto = rstd_try(
        prototype_from_constructor(context, new_target.is_Undefined() ? callee : new_target,
                                   prototype_intrinsic(function), span));
    if (proto.abrupt())
        return Ok(rstd::move(proto));
    JsString stack;
    if constexpr (requires { context.error_stack(span); })
        stack = context.error_stack(span);
    auto object = heap.make_error(proto.value()->as_Object().id, rstd::move(stack)).unwrap();
    if (!message.is_Undefined()) {
        auto converted = rstd_try(coercion::to_string(context, message, span));
        if (converted.abrupt())
            return Ok(rstd::move(converted));
        data(heap, object.value().as_Object().id, "message"_str, *converted.value());
    }
    if (suppressed) {
        data(heap, object.value().as_Object().id, "error"_str, argument(args, 0));
        data(heap, object.value().as_Object().id, "suppressed"_str, argument(args, 1));
        return normal(object.value());
    }
    auto cause = rstd_try(install_cause(context, object.value(), options, span));
    if (cause.abrupt())
        return Ok(rstd::move(cause));
    if (aggregate) {
        auto source = heap.root(argument(args, 0)).unwrap();
        auto acquired = rstd_try(iteration::get(context, source.value(), span));
        if (acquired.is_Abrupt())
            return Ok(rstd::move(acquired.as_Abrupt().completion));
        auto record = rstd::move(acquired.as_Iterator().record);
        Vec<Value> values;
        Vec<Root> roots;
        while (true) {
            rstd_try(context.tick(span));
            auto next = rstd_try(iteration::step_value(context, record, span));
            if (next.abrupt())
                return Ok(rstd::move(next));
            if (next.value().is_none())
                break;
            roots.push(heap.root(*next.value()).unwrap());
            values.push(Value(*next.value()));
        }
        rstd_try(install_errors(context, object.value(), values.as_slice(), span));
    }
    return normal(object.value());
}
template <class Context> void initialize(Context &context, ObjectId global) {
    auto &heap = context.heap();
    auto intrinsics = context.intrinsics();
    const NativeFunction functions[] = {
        NativeFunction::Error,          NativeFunction::EvalError,
        NativeFunction::RangeError,     NativeFunction::ReferenceError,
        NativeFunction::SyntaxError,    NativeFunction::TypeError,
        NativeFunction::URIError,       NativeFunction::AggregateError,
        NativeFunction::SuppressedError};
    const ref<str> names[] = {"Error"_str,          "EvalError"_str,      "RangeError"_str,
                              "ReferenceError"_str, "SyntaxError"_str,    "TypeError"_str,
                              "URIError"_str,       "AggregateError"_str, "SuppressedError"_str};
    Option<ObjectId> base;
    for (unsigned i = 0; i < 9; ++i) {
        auto value = context.make_function(functions[i], names[i], i == 8 ? 3 : i == 7 ? 2 : 1);
        auto id = value.value().as_Object().id;
        auto prototype = intrinsics.error_prototypes[i];
        (void)heap
            .define_data_property(
                id, {text("prototype"_str), Value::Object(prototype), false, false, false})
            .unwrap();
        data(heap, global, names[i], value.value());
        data(heap, prototype, "constructor"_str, value.value());
        data(heap, prototype, "name"_str, Value::String(text(names[i])));
        data(heap, prototype, "message"_str, Value::String(JsString{}));
        if (i == 0)
            base = Some(id);
        else
            (void)heap.set_prototype(id, base).unwrap();
    }
    method(context, *base, NativeFunction::ErrorIsError, "isError"_str, 1);
    auto get_stack = context.make_function(NativeFunction::ErrorGetStack, "get stack"_str, 0);
    auto set_stack = context.make_function(NativeFunction::ErrorSetStack, "set stack"_str, 1);
    (void)heap
        .define_accessor_property(
            intrinsics.error_prototypes[0],
            {text("stack"_str), get_stack.value(), set_stack.value(), false, true})
        .unwrap();
    method(context, intrinsics.error_prototypes[0], NativeFunction::ErrorToString, "toString"_str,
           0);
}
} // namespace vecjs::builtins::error
