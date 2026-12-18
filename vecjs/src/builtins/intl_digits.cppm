module;
#include <rstd/macro.hpp>

export module vecjs:builtins.intl_digits;
import :builtins.common;
export import :builtins.intl;
import liintl;
import rstd;
using namespace rstd::prelude;
using namespace rstd::literals;

export namespace vecjs::builtins::intl {
template <class Context>
auto digit_options(Context &context, Value options, liintl::DigitOptions &out, int min_default,
                   int max_default, bool compact, Span span) -> Result<Completion, Diagnostic> {
    auto read = [&](ref<str> name) -> Result<Completion, Diagnostic> {
        if (options.is_Undefined())
            return normal(Value{});
        return context.get(options, text(name), span);
    };
    auto numeric = [&](Value input, int min, int max,
                       int &target) -> Result<Completion, Diagnostic> {
        if (input.is_Undefined())
            return normal(Value{});
        auto value = rstd_try(coercion::to_number(context, input, span));
        if (value.abrupt())
            return Ok(rstd::move(value));
        auto n = value.value()->as_Number().value;
        if (!(n >= min && n <= max))
            return Ok(context.range_error("invalid digit option"_str));
        target = int(n);
        return normal(Value{});
    };
    auto number_field = [&](ref<str> name, int max, int &target) -> Result<Completion, Diagnostic> {
        auto value = rstd_try(read(name));
        if (value.abrupt())
            return Ok(rstd::move(value));
        return numeric(*value.value(), 1, max, target);
    };

    auto integer = rstd_try(number_field("minimumIntegerDigits"_str, 21, out.min_integer));
    if (integer.abrupt())
        return Ok(rstd::move(integer));
    // The four getters precede conversion, and unused precision options are never coerced.
    constexpr ref<str> names[] = {"minimumFractionDigits"_str, "maximumFractionDigits"_str,
                                  "minimumSignificantDigits"_str, "maximumSignificantDigits"_str};
    Vec<Root> fields;
    for (auto name : names) {
        auto value = rstd_try(read(name));
        if (value.abrupt())
            return Ok(rstd::move(value));
        fields.push(context.heap().root(*value.value()).unwrap());
    }
    auto increment = rstd_try(number_field("roundingIncrement"_str, 5000, out.increment));
    if (increment.abrupt())
        return Ok(rstd::move(increment));
    constexpr int increments[] = {1,   2,   5,   10,   20,   25,   50,  100,
                                  200, 250, 500, 1000, 2000, 2500, 5000};
    bool valid = false;
    for (int n : increments)
        valid |= n == out.increment;
    if (!valid)
        return Ok(context.range_error("invalid rounding increment"_str));
    constexpr ref<str> modes[] = {"ceil"_str,       "floor"_str,     "expand"_str,
                                  "trunc"_str,      "halfCeil"_str,  "halfFloor"_str,
                                  "halfExpand"_str, "halfTrunc"_str, "halfEven"_str};
    constexpr ref<str> priorities[] = {"auto"_str, "morePrecision"_str, "lessPrecision"_str};
    constexpr ref<str> trailing[] = {"auto"_str, "stripIfInteger"_str};
    auto mode =
        rstd_try(string_option(context, options, "roundingMode"_str, modes, out.mode, span));
    if (mode.abrupt())
        return Ok(rstd::move(mode));
    auto priority = rstd_try(
        string_option(context, options, "roundingPriority"_str, priorities, out.priority, span));
    if (priority.abrupt())
        return Ok(rstd::move(priority));
    auto zero = rstd_try(
        string_option(context, options, "trailingZeroDisplay"_str, trailing, out.trailing, span));
    if (zero.abrupt())
        return Ok(rstd::move(zero));

    if (out.increment != 1)
        max_default = min_default;
    bool has_fraction =
        !fields[usize()].value().is_Undefined() || !fields[usize(1)].value().is_Undefined();
    bool has_significant =
        !fields[usize(2)].value().is_Undefined() || !fields[usize(3)].value().is_Undefined();
    bool significant = out.priority != "auto"_str || has_significant;
    bool fraction = out.priority != "auto"_str || (!has_significant && (has_fraction || !compact));
    out.min_fraction = out.max_fraction = -1;
    if (significant) {
        out.min_significant = 1;
        out.max_significant = 21;
        auto minimum = rstd_try(numeric(fields[usize(2)].value(), 1, 21, out.min_significant));
        if (minimum.abrupt())
            return Ok(rstd::move(minimum));
        auto maximum = rstd_try(
            numeric(fields[usize(3)].value(), out.min_significant, 21, out.max_significant));
        if (maximum.abrupt())
            return Ok(rstd::move(maximum));
    }
    if (fraction) {
        auto minimum = rstd_try(numeric(fields[usize()].value(), 0, 100, out.min_fraction));
        if (minimum.abrupt())
            return Ok(rstd::move(minimum));
        auto maximum = rstd_try(numeric(fields[usize(1)].value(), 0, 100, out.max_fraction));
        if (maximum.abrupt())
            return Ok(rstd::move(maximum));
        if (out.min_fraction < 0)
            out.min_fraction = out.max_fraction >= 0 && out.max_fraction < min_default
                                   ? out.max_fraction
                                   : min_default;
        if (out.max_fraction < 0)
            out.max_fraction = out.min_fraction > max_default ? out.min_fraction : max_default;
        if (out.min_fraction > out.max_fraction)
            return Ok(context.range_error("inconsistent fraction digit options"_str));
    } else if (!significant) {
        out.min_fraction = out.max_fraction = 0;
        out.min_significant = 1;
        out.max_significant = 2;
        out.priority = "morePrecision"_str;
    }
    if (out.increment != 1) {
        if (out.min_significant)
            return Ok(context.type_error("rounding increment requires fraction digits"_str));
        if (out.min_fraction != out.max_fraction)
            return Ok(context.range_error("rounding increment requires fixed precision"_str));
    }
    return normal(Value{});
}

inline void resolved_digits(Heap &heap, ObjectId object, const liintl::DigitOptions &options) {
    data(heap, object, "minimumIntegerDigits"_str, Value::Number(options.min_integer), true);
    if (options.min_fraction >= 0) {
        data(heap, object, "minimumFractionDigits"_str, Value::Number(options.min_fraction), true);
        data(heap, object, "maximumFractionDigits"_str, Value::Number(options.max_fraction), true);
    }
    if (options.min_significant) {
        data(heap, object, "minimumSignificantDigits"_str, Value::Number(options.min_significant),
             true);
        data(heap, object, "maximumSignificantDigits"_str, Value::Number(options.max_significant),
             true);
    }
}
inline void resolved_rounding(Heap &heap, ObjectId object, const liintl::DigitOptions &options) {
    data(heap, object, "roundingIncrement"_str, Value::Number(options.increment), true);
    data(heap, object, "roundingMode"_str, Value::String(text(options.mode)), true);
    data(heap, object, "roundingPriority"_str, Value::String(text(options.priority)), true);
    data(heap, object, "trailingZeroDisplay"_str, Value::String(text(options.trailing)), true);
}
} // namespace vecjs::builtins::intl
