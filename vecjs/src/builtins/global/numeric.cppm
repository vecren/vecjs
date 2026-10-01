module;
#include <rstd/macro.hpp>

export module vecjs:builtins.global.numeric;
import :builtins.common;
import :core.value.number;
import rstd;
using namespace rstd::prelude;
using namespace rstd::literals;

export namespace vecjs::builtins::global_numeric {
inline auto handles(NativeFunction function) -> bool {
    return function >= NativeFunction::GlobalIsFinite && function <= NativeFunction::ParseInt;
}
template <class Context>
auto invoke(Context &context, NativeFunction function, slice<Value> args, Span span)
    -> Result<Completion, Diagnostic> {
    Vec<Root> retained;
    for (const auto &value : args)
        retained.push(context.heap().root(value).unwrap());
    if (function == NativeFunction::GlobalIsFinite || function == NativeFunction::GlobalIsNaN) {
        auto converted = rstd_try(coercion::to_number(context, argument(args, 0), span));
        if (converted.abrupt())
            return Ok(rstd::move(converted));
        auto value = f64(converted.value()->as_Number().value);
        return normal(Value::Boolean(function == NativeFunction::GlobalIsNaN ? value.is_nan()
                                                                             : value.is_finite()));
    }
    auto converted = rstd_try(coercion::to_string(context, argument(args, 0), span));
    if (converted.abrupt())
        return Ok(rstd::move(converted));
    auto string = converted.value()->as_String().value;
    if (function == NativeFunction::ParseFloat)
        return normal(Value::Number(number::parse_float(string)));
    auto radix = rstd_try(coercion::to_number(context, argument(args, 1), span));
    if (radix.abrupt())
        return Ok(rstd::move(radix));
    return normal(Value::Number(
        number::parse_integer(string, number::to_int32(radix.value()->as_Number().value))));
}
template <class Context> void initialize(Context &context, ObjectId global, ObjectId number) {
    method(context, global, NativeFunction::GlobalIsFinite, "isFinite"_str, 1);
    method(context, global, NativeFunction::GlobalIsNaN, "isNaN"_str, 1);
    auto integer = context.make_function(NativeFunction::ParseInt, "parseInt"_str, 2);
    data(context.heap(), global, "parseInt"_str, integer.value());
    data(context.heap(), number, "parseInt"_str, integer.value());
    auto floating = context.make_function(NativeFunction::ParseFloat, "parseFloat"_str, 1);
    data(context.heap(), global, "parseFloat"_str, floating.value());
    data(context.heap(), number, "parseFloat"_str, floating.value());
}
} // namespace vecjs::builtins::global_numeric
