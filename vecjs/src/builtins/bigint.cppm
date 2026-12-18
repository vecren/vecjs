module;
#include <rstd/macro.hpp>

export module vecjs:builtins.bigint;
import :builtins.common;
import :builtins.intl_number;
import :execution.coercion;
import rstd;

using namespace rstd::prelude;
using namespace rstd::literals;

export namespace vecjs::builtins::bigint {
inline auto handles(NativeFunction function) -> bool {
    return function == NativeFunction::BigInt || function == NativeFunction::BigIntAsIntN ||
           function == NativeFunction::BigIntAsUintN || function == NativeFunction::BigIntValueOf ||
           function == NativeFunction::BigIntToString ||
           function == NativeFunction::BigIntToLocaleString;
}
template <class Context>
auto this_value(Context &context, Value receiver) -> Result<Completion, Diagnostic> {
    if (receiver.is_BigInt())
        return normal(receiver);
    if (receiver.is_Object()) {
        auto primitive = context.heap().primitive_value(receiver.as_Object().id).unwrap();
        if (primitive.is_some() && primitive->is_BigInt())
            return normal(*primitive);
    }
    return Ok(context.type_error("incompatible BigInt receiver"_str));
}
template <class Context>
auto invoke(Context &context, NativeFunction function, Value receiver, slice<Value> args,
            Value new_target, Span span) -> Result<Completion, Diagnostic> {
    if (function == NativeFunction::BigInt) {
        if (!new_target.is_Undefined())
            return Ok(context.type_error("BigInt is not a constructor"_str));
        auto primitive = rstd_try(
            coercion::to_primitive(context, argument(args, 0), coercion::Hint::Number, span));
        if (primitive.abrupt())
            return Ok(rstd::move(primitive));
        if (primitive.value()->is_Number()) {
            auto converted = JsBigInt::from_integral_double(primitive.value()->as_Number().value);
            if (converted.is_none())
                return Ok(context.range_error("number is not an integer"_str));
            return normal(Value::BigInt(converted.unwrap()));
        }
        return coercion::to_bigint(context, *primitive.value(), span);
    }
    if (function == NativeFunction::BigIntAsIntN || function == NativeFunction::BigIntAsUintN) {
        auto count = rstd_try(coercion::to_index(context, argument(args, 0), span));
        if (count.abrupt())
            return Ok(rstd::move(count));
        auto value = rstd_try(coercion::to_bigint(context, argument(args, 1), span));
        if (value.abrupt())
            return Ok(rstd::move(value));
        auto bits = usize(static_cast<rstd::uint64_t>(count.value()->as_Number().value));
        auto result = function == NativeFunction::BigIntAsIntN
                          ? value.value()->as_BigInt().value.as_int_n(bits)
                          : value.value()->as_BigInt().value.as_uint_n(bits);
        if (result.is_none())
            return Err(Diagnostic{DiagnosticKind::ResourceLimit, span,
                                  "BigInt width exceeds resource limit"_str});
        return normal(Value::BigInt(result.unwrap()));
    }
    auto value = rstd_try(this_value(context, receiver));
    if (value.abrupt())
        return Ok(rstd::move(value));
    if (function == NativeFunction::BigIntValueOf)
        return Ok(rstd::move(value));
    if (function == NativeFunction::BigIntToLocaleString)
        return intl_number::to_locale_string(context, *value.value(), args, span);
    unsigned radix = 10;
    if (function == NativeFunction::BigIntToString && !argument(args, 0).is_Undefined()) {
        auto converted = rstd_try(coercion::to_integer(context, argument(args, 0), span));
        if (converted.abrupt())
            return Ok(rstd::move(converted));
        auto number = converted.value()->as_Number().value;
        if (number < 2 || number > 36 || f64(number).is_nan())
            return Ok(context.range_error("invalid BigInt radix"_str));
        radix = static_cast<unsigned>(number);
    }
    return normal(Value::String(value.value()->as_BigInt().value.to_string(radix)));
}
template <class Context> void initialize(Context &context, ObjectId global) {
    auto constructor = context.make_function(NativeFunction::BigInt, "BigInt"_str, 1);
    auto id = constructor.value().as_Object().id;
    auto prototype = context.intrinsics().bigint_prototype;
    (void)context.heap()
        .define_data_property(
            id, {text("prototype"_str), Value::Object(prototype), false, false, false})
        .unwrap();
    data(context.heap(), prototype, "constructor"_str, constructor.value());
    data(context.heap(), global, "BigInt"_str, constructor.value());
    auto as_int_n = context.make_function(NativeFunction::BigIntAsIntN, "asIntN"_str, 2);
    auto as_uint_n = context.make_function(NativeFunction::BigIntAsUintN, "asUintN"_str, 2);
    data(context.heap(), id, "asIntN"_str, as_int_n.value());
    data(context.heap(), id, "asUintN"_str, as_uint_n.value());
    auto method = [&](NativeFunction function, ref<str> name, unsigned length) {
        auto value = context.make_function(function, name, length);
        data(context.heap(), prototype, name, value.value());
    };
    method(NativeFunction::BigIntValueOf, "valueOf"_str, 0);
    method(NativeFunction::BigIntToString, "toString"_str, 0);
    method(NativeFunction::BigIntToLocaleString, "toLocaleString"_str, 0);
    (void)context.heap()
        .define_data_property(prototype,
                              {context.symbols().well_known(WellKnownSymbol::ToStringTag),
                               Value::String(text("BigInt"_str)), false, false, true})
        .unwrap();
}
} // namespace vecjs::builtins::bigint
