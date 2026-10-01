module;
#include <rstd/macro.hpp>

export module vecjs:builtins.math;
import :builtins.common;
import :core.value.number;
import rstd;
using namespace rstd::prelude;
using namespace rstd::literals;

export namespace vecjs::builtins::math {
inline auto handles(NativeFunction function) -> bool {
    return function >= NativeFunction::MathAbs && function <= NativeFunction::MathRandom;
}
template <class Context>
auto invoke(Context &context, NativeFunction function, slice<Value> args, Span span)
    -> Result<Completion, Diagnostic> {
    if (function == NativeFunction::MathRandom)
        return normal(Value::Number(context.random()));
    if (function == NativeFunction::MathMin || function == NativeFunction::MathMax) {
        bool minimum = function == NativeFunction::MathMin;
        auto result = minimum ? f64::INFINITY_ : f64::NEG_INFINITY;
        for (const auto &arg : args) {
            rstd_try(context.tick(span));
            auto value = rstd_try(coercion::to_number(context, arg, span));
            if (value.abrupt())
                return Ok(rstd::move(value));
            auto n = f64(value.value()->as_Number().value);
            if (n.is_nan())
                result = n;
            else if ((minimum ? n < result : n > result) ||
                     (n == f64() && result == f64() &&
                      (minimum ? n.is_sign_negative() : !n.is_sign_negative())))
                result = n;
        }
        return normal(Value::Number(result.to_primitive()));
    }
    if (function == NativeFunction::MathHypot) {
        Vec<f64> values;
        bool infinite = false;
        bool nan = false;
        f64 largest;
        for (const auto &arg : args) {
            rstd_try(context.tick(span));
            auto converted = rstd_try(coercion::to_number(context, arg, span));
            if (converted.abrupt())
                return Ok(rstd::move(converted));
            auto value = f64(converted.value()->as_Number().value);
            infinite |= value.is_infinite();
            nan |= value.is_nan();
            auto magnitude = value.abs();
            if (magnitude > largest)
                largest = magnitude;
            values.push(rstd::move(value));
        }
        if (infinite)
            return normal(Value::Number(number::infinity()));
        if (nan)
            return normal(Value::Number(number::nan()));
        if (largest == f64())
            return normal(Value::Number(0));
        f64 sum;
        for (auto value : values) {
            auto scaled = value / largest;
            sum += scaled * scaled;
        }
        return normal(Value::Number((largest * sum.sqrt()).to_primitive()));
    }
    auto first = rstd_try(coercion::to_number(context, argument(args, 0), span));
    if (first.abrupt())
        return Ok(rstd::move(first));
    auto n = f64(first.value()->as_Number().value);
    if (function == NativeFunction::MathPow || function == NativeFunction::MathImul ||
        function == NativeFunction::MathAtan2) {
        auto second = rstd_try(coercion::to_number(context, argument(args, 1), span));
        if (second.abrupt())
            return Ok(rstd::move(second));
        auto other = f64(second.value()->as_Number().value);
        if (function == NativeFunction::MathPow)
            return normal(
                Value::Number(number::exponentiate(n.to_primitive(), other.to_primitive())));
        if (function == NativeFunction::MathAtan2)
            return normal(Value::Number(n.atan2(other).to_primitive()));
        auto product = u32(number::to_uint32(n.to_primitive()))
                           .wrapping_mul(u32(number::to_uint32(other.to_primitive())));
        return normal(Value::Number(number::to_int32(static_cast<double>(product.to_primitive()))));
    }
    double result;
    switch (function) {
    case NativeFunction::MathAbs:
        result = n.abs().to_primitive();
        break;
    case NativeFunction::MathCeil:
        result = n.ceil().to_primitive();
        break;
    case NativeFunction::MathFloor:
        result = n.floor().to_primitive();
        break;
    case NativeFunction::MathTrunc:
        result = n.trunc().to_primitive();
        break;
    case NativeFunction::MathRound:
        result = number::round(n.to_primitive());
        break;
    case NativeFunction::MathSign:
        result = n == f64() || n.is_nan() ? n.to_primitive() : n.is_sign_negative() ? -1 : 1;
        break;
    case NativeFunction::MathClz32: {
        auto bits = u32(number::to_uint32(n.to_primitive()));
        result = bits.leading_zeros().to_primitive();
        break;
    }
    case NativeFunction::MathFround:
        result = number::fround(n.to_primitive());
        break;
    case NativeFunction::MathF16round:
        result = number::f16round(n.to_primitive());
        break;
    case NativeFunction::MathSqrt:
        result = n.sqrt().to_primitive();
        break;
    case NativeFunction::MathAcos:
        result = n.acos().to_primitive();
        break;
    case NativeFunction::MathAcosh:
        result = n.acosh().to_primitive();
        break;
    case NativeFunction::MathAsin:
        result = n.asin().to_primitive();
        break;
    case NativeFunction::MathAsinh:
        result = n.asinh().to_primitive();
        break;
    case NativeFunction::MathAtan:
        result = n.atan().to_primitive();
        break;
    case NativeFunction::MathAtanh:
        result = n.atanh().to_primitive();
        break;
    case NativeFunction::MathCbrt:
        result = n.cbrt().to_primitive();
        break;
    case NativeFunction::MathCos:
        result = n.cos().to_primitive();
        break;
    case NativeFunction::MathCosh:
        result = n.cosh().to_primitive();
        break;
    case NativeFunction::MathExp:
        result = n.exp().to_primitive();
        break;
    case NativeFunction::MathExpm1:
        result = n.exp_m1().to_primitive();
        break;
    case NativeFunction::MathLog:
        result = n.ln().to_primitive();
        break;
    case NativeFunction::MathLog1p:
        result = n.ln_1p().to_primitive();
        break;
    case NativeFunction::MathLog10:
        result = n.log10().to_primitive();
        break;
    case NativeFunction::MathLog2:
        result = n.log2().to_primitive();
        break;
    case NativeFunction::MathSin:
        result = n.sin().to_primitive();
        break;
    case NativeFunction::MathSinh:
        result = n.sinh().to_primitive();
        break;
    case NativeFunction::MathTan:
        result = n.tan().to_primitive();
        break;
    case NativeFunction::MathTanh:
        result = n.tanh().to_primitive();
        break;
    default:
        rstd::panic("unhandled Math function");
    }
    return normal(Value::Number(result));
}
template <class Context> void initialize(Context &context, ObjectId global) {
    auto &heap = context.heap();
    auto object = heap.make_object(Some(context.intrinsics().object_prototype)).unwrap();
    auto id = object.value().as_Object().id;
    data(heap, global, "Math"_str, object.value());
    (void)heap
        .define_data_property(id, {context.symbols().well_known(WellKnownSymbol::ToStringTag),
                                   Value::String(text("Math"_str)), false, false, true})
        .unwrap();
    struct Constant {
        ref<str> name;
        double value;
    };
    const Constant constants[] = {
        {"E"_str, 0x1.5bf0a8b145769p+1},       {"LN10"_str, 0x1.26bb1bbb55516p+1},
        {"LN2"_str, 0x1.62e42fefa39efp-1},     {"LOG10E"_str, 0x1.bcb7b1526e50ep-2},
        {"LOG2E"_str, 0x1.71547652b82fep+0},   {"PI"_str, 0x1.921fb54442d18p+1},
        {"SQRT1_2"_str, 0x1.6a09e667f3bcdp-1}, {"SQRT2"_str, 0x1.6a09e667f3bcdp+0}};
    for (const auto &constant : constants)
        (void)heap
            .define_data_property(
                id, {text(constant.name), Value::Number(constant.value), false, false, false})
            .unwrap();
    method(context, id, NativeFunction::MathAbs, "abs"_str, 1);
    method(context, id, NativeFunction::MathCeil, "ceil"_str, 1);
    method(context, id, NativeFunction::MathFloor, "floor"_str, 1);
    method(context, id, NativeFunction::MathTrunc, "trunc"_str, 1);
    method(context, id, NativeFunction::MathRound, "round"_str, 1);
    method(context, id, NativeFunction::MathSign, "sign"_str, 1);
    method(context, id, NativeFunction::MathPow, "pow"_str, 2);
    method(context, id, NativeFunction::MathMin, "min"_str, 2);
    method(context, id, NativeFunction::MathMax, "max"_str, 2);
    method(context, id, NativeFunction::MathClz32, "clz32"_str, 1);
    method(context, id, NativeFunction::MathImul, "imul"_str, 2);
    method(context, id, NativeFunction::MathFround, "fround"_str, 1);
    method(context, id, NativeFunction::MathF16round, "f16round"_str, 1);
    method(context, id, NativeFunction::MathSqrt, "sqrt"_str, 1);
    method(context, id, NativeFunction::MathAcos, "acos"_str, 1);
    method(context, id, NativeFunction::MathAcosh, "acosh"_str, 1);
    method(context, id, NativeFunction::MathAsin, "asin"_str, 1);
    method(context, id, NativeFunction::MathAsinh, "asinh"_str, 1);
    method(context, id, NativeFunction::MathAtan, "atan"_str, 1);
    method(context, id, NativeFunction::MathAtanh, "atanh"_str, 1);
    method(context, id, NativeFunction::MathAtan2, "atan2"_str, 2);
    method(context, id, NativeFunction::MathCbrt, "cbrt"_str, 1);
    method(context, id, NativeFunction::MathCos, "cos"_str, 1);
    method(context, id, NativeFunction::MathCosh, "cosh"_str, 1);
    method(context, id, NativeFunction::MathExp, "exp"_str, 1);
    method(context, id, NativeFunction::MathExpm1, "expm1"_str, 1);
    method(context, id, NativeFunction::MathHypot, "hypot"_str, 2);
    method(context, id, NativeFunction::MathLog, "log"_str, 1);
    method(context, id, NativeFunction::MathLog1p, "log1p"_str, 1);
    method(context, id, NativeFunction::MathLog10, "log10"_str, 1);
    method(context, id, NativeFunction::MathLog2, "log2"_str, 1);
    method(context, id, NativeFunction::MathSin, "sin"_str, 1);
    method(context, id, NativeFunction::MathSinh, "sinh"_str, 1);
    method(context, id, NativeFunction::MathTan, "tan"_str, 1);
    method(context, id, NativeFunction::MathTanh, "tanh"_str, 1);
    method(context, id, NativeFunction::MathRandom, "random"_str, 0);
}
} // namespace vecjs::builtins::math
