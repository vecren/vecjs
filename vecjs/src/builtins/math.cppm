module;
#include <rstd/macro.hpp>

export module vecjs:builtins.math;
import :builtins.common;
import :core.array.iterator.core;
import :core.value.number;
import rstd;
using namespace rstd::prelude;
using namespace rstd::literals;

namespace vecjs::builtins::math {
template <auto Operation> auto unary_math(double value) -> double {
    return (f64(value).*Operation)().to_primitive();
}

auto sign(double value) -> double {
    const auto number = f64(value);
    return value == 0 || number.is_nan() ? value : number.is_sign_negative() ? -1 : 1;
}

auto clz32(double value) -> double {
    return u32(number::to_uint32(value)).leading_zeros().to_primitive();
}

auto imul(double left, double right) -> double {
    const auto product = u32(number::to_uint32(left)).wrapping_mul(u32(number::to_uint32(right)));
    return number::int32_from_bits(product.to_primitive());
}

auto atan2(double y, double x) -> double { return f64(y).atan2(f64(x)).to_primitive(); }

struct MathMethod {
    NativeFunction function;
    ref<str> name;
    unsigned length;
    Option<NumericBuiltin> numeric;

    MathMethod(NativeFunction function, ref<str> name, unsigned length)
        : function(function), name(name), length(length) {}
    MathMethod(NativeFunction function, ref<str> name, NumericBuiltin numeric)
        : function(function), name(name), length(numeric.arity()), numeric(Some(numeric)) {}
};

const MathMethod methods[] = {
    {NativeFunction::MathAbs, "abs"_str, NumericBuiltin(unary_math<&f64::abs>)},
    {NativeFunction::MathCeil, "ceil"_str, NumericBuiltin(unary_math<&f64::ceil>)},
    {NativeFunction::MathFloor, "floor"_str, NumericBuiltin(unary_math<&f64::floor>)},
    {NativeFunction::MathTrunc, "trunc"_str, NumericBuiltin(unary_math<&f64::trunc>)},
    {NativeFunction::MathRound, "round"_str, NumericBuiltin(number::round)},
    {NativeFunction::MathSign, "sign"_str, NumericBuiltin(sign)},
    {NativeFunction::MathPow, "pow"_str, NumericBuiltin(number::exponentiate)},
    {NativeFunction::MathMin, "min"_str, 2},
    {NativeFunction::MathMax, "max"_str, 2},
    {NativeFunction::MathClz32, "clz32"_str, NumericBuiltin(clz32)},
    {NativeFunction::MathImul, "imul"_str, NumericBuiltin(imul)},
    {NativeFunction::MathFround, "fround"_str, NumericBuiltin(number::fround)},
    {NativeFunction::MathF16round, "f16round"_str, NumericBuiltin(number::f16round)},
    {NativeFunction::MathSqrt, "sqrt"_str, NumericBuiltin(unary_math<&f64::sqrt>)},
    {NativeFunction::MathAcos, "acos"_str, NumericBuiltin(unary_math<&f64::acos>)},
    {NativeFunction::MathAcosh, "acosh"_str, NumericBuiltin(unary_math<&f64::acosh>)},
    {NativeFunction::MathAsin, "asin"_str, NumericBuiltin(unary_math<&f64::asin>)},
    {NativeFunction::MathAsinh, "asinh"_str, NumericBuiltin(unary_math<&f64::asinh>)},
    {NativeFunction::MathAtan, "atan"_str, NumericBuiltin(unary_math<&f64::atan>)},
    {NativeFunction::MathAtanh, "atanh"_str, NumericBuiltin(unary_math<&f64::atanh>)},
    {NativeFunction::MathAtan2, "atan2"_str, NumericBuiltin(atan2)},
    {NativeFunction::MathCbrt, "cbrt"_str, NumericBuiltin(unary_math<&f64::cbrt>)},
    {NativeFunction::MathCos, "cos"_str, NumericBuiltin(unary_math<&f64::cos>)},
    {NativeFunction::MathCosh, "cosh"_str, NumericBuiltin(unary_math<&f64::cosh>)},
    {NativeFunction::MathExp, "exp"_str, NumericBuiltin(unary_math<&f64::exp>)},
    {NativeFunction::MathExpm1, "expm1"_str, NumericBuiltin(unary_math<&f64::exp_m1>)},
    {NativeFunction::MathHypot, "hypot"_str, 2},
    {NativeFunction::MathLog, "log"_str, NumericBuiltin(unary_math<&f64::ln>)},
    {NativeFunction::MathLog1p, "log1p"_str, NumericBuiltin(unary_math<&f64::ln_1p>)},
    {NativeFunction::MathLog10, "log10"_str, NumericBuiltin(unary_math<&f64::log10>)},
    {NativeFunction::MathLog2, "log2"_str, NumericBuiltin(unary_math<&f64::log2>)},
    {NativeFunction::MathSin, "sin"_str, NumericBuiltin(unary_math<&f64::sin>)},
    {NativeFunction::MathSinh, "sinh"_str, NumericBuiltin(unary_math<&f64::sinh>)},
    {NativeFunction::MathTan, "tan"_str, NumericBuiltin(unary_math<&f64::tan>)},
    {NativeFunction::MathTanh, "tanh"_str, NumericBuiltin(unary_math<&f64::tanh>)},
    {NativeFunction::MathRandom, "random"_str, 0},
    {NativeFunction::MathSumPrecise, "sumPrecise"_str, 1},
};
} // namespace vecjs::builtins::math

export namespace vecjs::builtins::math {
class BinaryExpression {
    NumericBuiltin::Binary kernel_{};
    u64 x_{}, y_{};
    double result_{};

  public:
    static inline auto pure(NumericBuiltin::Binary kernel) -> bool {
        return kernel == number::exponentiate || kernel == atan2 || kernel == imul;
    }
    inline auto evaluate(NumericBuiltin::Binary kernel, double left, double right) -> double {
        if (!pure(kernel))
            return kernel(left, right);
        if (kernel_ == kernel)
            return repeat(left, right);
        kernel_ = kernel;
        return compute(left, right);
    }
    inline auto repeat(double left, double right) -> double {
        rstd_assert(kernel_);
        if (f64(left).to_bits() == x_ && f64(right).to_bits() == y_)
            return result_;
        return compute(left, right);
    }

  private:
    inline auto compute(double left, double right) -> double {
        x_ = f64(left).to_bits();
        y_ = f64(right).to_bits();
        result_ = kernel_(left, right);
        return result_;
    }
};

inline auto handles(NativeFunction function) -> bool {
    return function >= NativeFunction::MathAbs && function <= NativeFunction::MathSumPrecise;
}
inline auto numeric_builtin(NativeFunction function) -> Option<NumericBuiltin> {
    for (const auto &entry : methods)
        if (entry.function == function)
            return entry.numeric;
    return None();
}

template <class Context>
auto invoke_numeric(Context &context, const NumericBuiltin &function, slice<Value> args, Span span)
    -> Result<Completion, Diagnostic> {
    const Value missing;
    const auto &left = args.is_empty() ? missing : args[usize()];
    double first;
    if (left.is_Number()) {
        first = left.as_Number().value;
    } else {
        auto converted = rstd_try(coercion::to_number(context, left, span));
        if (converted.abrupt())
            return Ok(rstd::move(converted));
        first = converted.value()->as_Number().value;
    }

    if (const auto unary = function.unary())
        return normal(Value::Number(unary(first)));

    const auto &right = args.len() < usize(2) ? missing : args[usize(1)];
    double second;
    if (right.is_Number()) {
        second = right.as_Number().value;
    } else {
        auto converted = rstd_try(coercion::to_number(context, right, span));
        if (converted.abrupt())
            return Ok(rstd::move(converted));
        second = converted.value()->as_Number().value;
    }
    return normal(Value::Number(function.binary()(first, second)));
}

template <class Context>
auto invoke(Context &context, NativeFunction function, slice<Value> args, Span span)
    -> Result<Completion, Diagnostic> {
    if (function == NativeFunction::MathRandom)
        return normal(Value::Number(context.random()));
    if (function == NativeFunction::MathSumPrecise) {
        auto acquired = rstd_try(iteration::get(context, argument(args, 0), span));
        if (acquired.is_Abrupt())
            return Ok(rstd::move(acquired.as_Abrupt().completion));
        auto record = rstd::move(acquired.as_Iterator().record);
        number::PreciseSum sum;
        rstd::uint64_t count = 0;
        for (;;) {
            rstd_try(context.tick(span));
            auto next = rstd_try(iteration::step_value(context, record, span));
            if (next.abrupt())
                return Ok(rstd::move(next));
            if (next.value().is_none())
                return normal(Value::Number(sum.result()));
            if (++count == (rstd::uint64_t(1) << 53))
                return iteration::close(context, record,
                                        context.range_error("too many summands"_str), span);
            if (!next.value()->is_Number())
                return iteration::close(context, record,
                                        context.type_error("expected a Number"_str), span);
            sum.add(next.value()->as_Number().value);
        }
    }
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
    return invoke_numeric(context, numeric_builtin(function).unwrap(), args, span);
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
    for (const auto &entry : methods)
        method(context, id, entry.function, entry.name, entry.length);
}
} // namespace vecjs::builtins::math
