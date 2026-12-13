module;
#include <rstd/macro.hpp>

export module vecjs:execution.coercion;
export import :execution.completion;
export import :parse.source;
import :core.object;
import :core.heap.core;
import :core.value.number;
import rstd;
using namespace rstd::prelude;
using namespace rstd::literals;

export namespace vecjs::coercion {
enum class Hint { Default, Number, String };

inline auto primitive_number(const Value &value) -> double {
    switch (value.tag()) {
    case Value::Tag::Undefined:
        return number::nan();
    case Value::Tag::Null:
        return 0;
    case Value::Tag::Boolean:
        return value.as_Boolean().value ? 1 : 0;
    case Value::Tag::Number:
        return value.as_Number().value;
    case Value::Tag::BigInt:
        rstd::panic("cannot convert BigInt with primitive_number");
    case Value::Tag::String:
        return number::from_string(value.as_String().value);
    case Value::Tag::Symbol:
    case Value::Tag::Object:
        rstd::panic("primitive conversion received an object");
    }
    rstd::unreachable();
}
inline auto primitive_string(const Value &value) -> JsString {
    switch (value.tag()) {
    case Value::Tag::Undefined:
        return JsString::from_utf8("undefined"_str);
    case Value::Tag::Null:
        return JsString::from_utf8("null"_str);
    case Value::Tag::Boolean:
        return JsString::from_utf8(value.as_Boolean().value ? "true"_str : "false"_str);
    case Value::Tag::Number:
        return number::to_string(value.as_Number().value);
    case Value::Tag::BigInt:
        return value.as_BigInt().value.to_string();
    case Value::Tag::String:
        return value.as_String().value;
    case Value::Tag::Symbol:
    case Value::Tag::Object:
        rstd::panic("primitive conversion received an object");
    }
    rstd::unreachable();
}

template <class Context>
auto ordinary_to_primitive(Context &context, Value input, Hint hint, Span span)
    -> Result<Completion, Diagnostic> {
    auto retained = context.heap().root(input).unwrap();
    const ref<str> methods[] = {hint == Hint::String ? "toString"_str : "valueOf"_str,
                                hint == Hint::String ? "valueOf"_str : "toString"_str};
    for (auto name : methods) {
        auto method = rstd_try(context.get(input, JsString::from_utf8(name), span));
        if (method.abrupt())
            return Ok(rstd::move(method));
        if (!context.is_callable(*method.value()))
            continue;
        auto callable = context.heap().root(*method.value()).unwrap();
        auto result = rstd_try(context.call(callable.value(), input, {}, span));
        if (result.abrupt() || !result.value()->is_Object())
            return Ok(rstd::move(result));
    }
    return Ok(context.type_error("cannot convert object to a primitive value"_str));
}
// Context supplies the heap, property reads, calls, callable checks and TypeError creation.
template <class Context>
auto to_primitive(Context &context, Value input, Hint hint, Span span)
    -> Result<Completion, Diagnostic> {
    if (!input.is_Object())
        return Ok(Completion::normal(rstd::move(input)));
    auto retained = context.heap().root(input).unwrap();
    auto exotic = rstd_try(context.get(
        input, PropertyKey(context.symbols().well_known(WellKnownSymbol::ToPrimitive)), span));
    if (exotic.abrupt())
        return Ok(rstd::move(exotic));
    if (!exotic.value()->is_Undefined() && !exotic.value()->is_Null()) {
        if (!context.is_callable(*exotic.value()))
            return Ok(context.type_error("Symbol.toPrimitive is not callable"_str));
        auto callable = context.heap().root(*exotic.value()).unwrap();
        Vec<Value> args;
        args.push(Value::String(JsString::from_utf8(hint == Hint::String   ? "string"_str
                                                    : hint == Hint::Number ? "number"_str
                                                                           : "default"_str)));
        auto result = rstd_try(context.call(callable.value(), input, args.as_slice(), span));
        if (result.abrupt() || !result.value()->is_Object())
            return Ok(rstd::move(result));
        return Ok(context.type_error("Symbol.toPrimitive returned an object"_str));
    }
    return ordinary_to_primitive(context, input, hint, span);
}
template <class Context>
auto to_number(Context &context, Value input, Span span) -> Result<Completion, Diagnostic> {
    auto value = rstd_try(to_primitive(context, rstd::move(input), Hint::Number, span));
    if (value.abrupt())
        return Ok(rstd::move(value));
    if (value.value()->is_Symbol() || value.value()->is_BigInt())
        return Ok(context.type_error("cannot convert to Number"_str));
    return Ok(Completion::normal(Value::Number(primitive_number(*value.value()))));
}
template <class Context>
auto to_numeric(Context &context, Value input, Span span) -> Result<Completion, Diagnostic> {
    auto value = rstd_try(to_primitive(context, rstd::move(input), Hint::Number, span));
    if (value.abrupt() || value.value()->is_BigInt())
        return Ok(rstd::move(value));
    return to_number(context, *value.value(), span);
}
template <class Context>
auto to_bigint(Context &context, Value input, Span span) -> Result<Completion, Diagnostic> {
    auto value = rstd_try(to_primitive(context, rstd::move(input), Hint::Number, span));
    if (value.abrupt())
        return Ok(rstd::move(value));
    if (value.value()->is_BigInt())
        return Ok(rstd::move(value));
    if (value.value()->is_Boolean())
        return Ok(Completion::normal(
            Value::BigInt(JsBigInt::from_u64(value.value()->as_Boolean().value ? 1 : 0))));
    if (value.value()->is_String()) {
        auto parsed = JsBigInt::parse_string(value.value()->as_String().value);
        if (parsed.is_none())
            return Ok(context.syntax_error("invalid BigInt string"_str));
        return Ok(Completion::normal(Value::BigInt(parsed.unwrap())));
    }
    return Ok(context.type_error("cannot convert to BigInt"_str));
}
template <class Context>
auto to_string(Context &context, Value input, Span span) -> Result<Completion, Diagnostic> {
    auto value = rstd_try(to_primitive(context, rstd::move(input), Hint::String, span));
    if (value.abrupt())
        return Ok(rstd::move(value));
    if (value.value()->is_Symbol())
        return Ok(context.type_error("cannot convert a Symbol to a string"_str));
    return Ok(Completion::normal(Value::String(primitive_string(*value.value()))));
}
template <class Context>
auto to_property_key(Context &context, Value input, Span span) -> Result<Completion, Diagnostic> {
    if (PropertyKey::accepts(input))
        return Ok(Completion::normal(rstd::move(input)));
    auto value = rstd_try(to_primitive(context, rstd::move(input), Hint::String, span));
    if (value.abrupt() || value.value()->is_Symbol())
        return Ok(rstd::move(value));
    return Ok(Completion::normal(Value::String(primitive_string(*value.value()))));
}
template <class Context>
auto to_integer(Context &context, Value input, Span span) -> Result<Completion, Diagnostic> {
    auto value = rstd_try(to_number(context, rstd::move(input), span));
    if (value.abrupt())
        return Ok(rstd::move(value));
    return Ok(
        Completion::normal(Value::Number(number::to_integer(value.value()->as_Number().value))));
}
template <class Context>
auto to_index(Context &context, Value input, Span span) -> Result<Completion, Diagnostic> {
    if (input.is_Undefined())
        return Ok(Completion::normal(Value::Number(0)));
    auto converted = rstd_try(to_integer(context, rstd::move(input), span));
    if (converted.abrupt())
        return Ok(rstd::move(converted));
    auto index = converted.value()->as_Number().value;
    if (index < 0 || index > 9007199254740991.0)
        return Ok(context.range_error("index is out of range"_str));
    return Ok(Completion::normal(Value::Number(index)));
}
template <class Context>
auto is_regexp(Context &context, Value input, Span span) -> Result<Completion, Diagnostic> {
    if (!input.is_Object())
        return Ok(Completion::normal(Value::Boolean(false)));
    auto retained = context.heap().root(input).unwrap();
    auto matcher =
        rstd_try(context.get(retained.value(), JsSymbol::well_known(WellKnownSymbol::Match), span));
    if (matcher.abrupt())
        return Ok(rstd::move(matcher));
    if (!matcher.value()->is_Undefined())
        return Ok(Completion::normal(Value::Boolean(matcher.value()->to_boolean())));
    return Ok(Completion::normal(Value::Boolean(context.heap().has_regexp_matcher(input))));
}
template <class Context>
auto length_of_array_like(Context &context, Value object, Span span)
    -> Result<Completion, Diagnostic> {
    auto value = rstd_try(context.get(object, JsString::from_utf8("length"_str), span));
    if (value.abrupt())
        return Ok(rstd::move(value));
    auto converted = rstd_try(to_number(context, *value.value(), span));
    if (converted.abrupt())
        return Ok(rstd::move(converted));
    return Ok(
        Completion::normal(Value::Number(number::to_length(converted.value()->as_Number().value))));
}
} // namespace vecjs::coercion
