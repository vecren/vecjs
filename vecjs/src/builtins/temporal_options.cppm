module;
#include <rstd/macro.hpp>

export module vecjs:builtins.temporal_options;
import :builtins.common;
import :core.temporal_iso;
import :core.temporal_duration;
import rstd;
using namespace rstd::prelude;
using namespace rstd::literals;

export namespace vecjs::builtins::temporal {
using namespace vecjs::temporal;
using Fn = NativeFunction;

inline auto rounding_mode(const JsString &name, bool negative) -> Option<Rounding> {
    if (negative) {
        if (name == text("floor"_str))
            return Some(Rounding::Up);
        if (name == text("ceil"_str))
            return Some(Rounding::Down);
        if (name == text("halfFloor"_str))
            return Some(Rounding::HalfUp);
        if (name == text("halfCeil"_str))
            return Some(Rounding::HalfDown);
    }
    if (name == text("floor"_str) || name == text("trunc"_str))
        return Some(Rounding::Down);
    if (name == text("ceil"_str) || name == text("expand"_str))
        return Some(Rounding::Up);
    if (name == text("halfFloor"_str) || name == text("halfTrunc"_str))
        return Some(Rounding::HalfDown);
    if (name == text("halfCeil"_str) || name == text("halfExpand"_str))
        return Some(Rounding::HalfUp);
    if (name == text("halfEven"_str))
        return Some(Rounding::HalfEven);
    return None();
}
struct Unit {
    Integer length;
    int digits;
};
inline auto time_unit(const JsString &name, bool days = false) -> Option<Unit> {
    if (days && (name == text("day"_str) || name == text("days"_str)))
        return Some(Unit{day, -4});
    if (name == text("hour"_str) || name == text("hours"_str))
        return Some(Unit{hour, -3});
    if (name == text("minute"_str) || name == text("minutes"_str))
        return Some(Unit{minute, -2});
    if (name == text("second"_str) || name == text("seconds"_str))
        return Some(Unit{second, 0});
    if (name == text("millisecond"_str) || name == text("milliseconds"_str))
        return Some(Unit{1000000, 3});
    if (name == text("microsecond"_str) || name == text("microseconds"_str))
        return Some(Unit{1000, 6});
    if (name == text("nanosecond"_str) || name == text("nanoseconds"_str))
        return Some(Unit{1, 9});
    return None();
}

enum class Operation { RoundInstant, FormatInstant, FormatDuration, Difference, RoundDuration };
template <class Context>
auto relative_to(Context &context, Value options, Span span) -> Result<Completion, Diagnostic> {
    if (!options.is_Object())
        return normal(Value{});
    auto relative = rstd_try(context.get(options, text("relativeTo"_str), span));
    if (relative.abrupt() || relative.value()->is_Undefined())
        return Ok(rstd::move(relative));
    if (!relative.value()->is_String() && !relative.value()->is_Object())
        return Ok(context.type_error("expected a relative date"_str));
    return Err(Diagnostic{DiagnosticKind::UnsupportedFeature, span,
                          "Temporal relative dates are not supported"_str});
}
struct Precision {
    Integer increment{1};
    Integer day_increment{1};
    Rounding mode{Rounding::Down};
    int digits{-1};
    unsigned largest{6};
    Option<Integer> offset;
};
template <class Context>
auto read_options(Context &context, Value options, Operation op, bool negative, Precision &out,
                  Span span) -> Result<Completion, Diagnostic> {
    bool duration = op == Operation::RoundDuration;
    bool round = op == Operation::RoundInstant || duration;
    bool difference = op == Operation::Difference;
    bool format = !round && !difference;
    bool shorthand = round && options.is_String();
    if (!options.is_Object() && !shorthand && (round || !options.is_Undefined()))
        return Ok(context.type_error("expected Temporal options"_str));
    auto get = [&](ref<str> name) -> Result<Completion, Diagnostic> {
        if (!options.is_Object())
            return normal(Value{});
        return context.get(options, text(name), span);
    };
    auto string_option = [&](ref<str> name) -> Result<Completion, Diagnostic> {
        auto field = rstd_try(get(name));
        if (field.abrupt() || field.value()->is_Undefined())
            return Ok(rstd::move(field));
        return coercion::to_string(context, *field.value(), span);
    };
    auto largest =
        rstd_try((difference || duration) ? string_option("largestUnit"_str) : normal(Value{}));
    if (largest.abrupt())
        return Ok(rstd::move(largest));
    if (duration) {
        auto relative = rstd_try(relative_to(context, options, span));
        if (relative.abrupt())
            return Ok(rstd::move(relative));
    }
    Integer increment = 1;
    int digits = -1;
    if (!format) {
        auto field = rstd_try(get("roundingIncrement"_str));
        if (field.abrupt())
            return Ok(rstd::move(field));
        if (!field.value()->is_Undefined()) {
            auto n = rstd_try(coercion::to_number(context, *field.value(), span));
            if (n.abrupt())
                return Ok(rstd::move(n));
            auto v = f64(n.value()->as_Number().value).trunc();
            if (!v.is_finite() || v < f64(1) || v > f64(1000000000))
                return Ok(context.range_error("invalid rounding increment"_str));
            increment = static_cast<Integer>(v.to_primitive());
        }
    } else {
        auto field = rstd_try(get("fractionalSecondDigits"_str));
        if (field.abrupt())
            return Ok(rstd::move(field));
        if (field.value()->is_Number()) {
            double d = field.value()->as_Number().value;
            if (!(d >= 0 && d < 10))
                return Ok(context.range_error("invalid fractional precision"_str));
            digits = int(d);
            for (int i = digits; i < 9; ++i)
                increment *= 10;
        } else if (!field.value()->is_Undefined()) {
            auto s = rstd_try(coercion::to_string(context, *field.value(), span));
            if (s.abrupt())
                return Ok(rstd::move(s));
            if (s.value()->as_String().value != text("auto"_str))
                return Ok(context.range_error("invalid fractional precision"_str));
        }
    }
    auto mode = round ? Rounding::HalfUp : Rounding::Down;
    auto rounding = rstd_try(string_option("roundingMode"_str));
    if (rounding.abrupt())
        return Ok(rstd::move(rounding));
    if (!rounding.value()->is_Undefined()) {
        auto parsed = rounding_mode(rounding.value()->as_String().value, negative);
        if (!parsed)
            return Ok(context.range_error("invalid rounding mode"_str));
        mode = *parsed;
    }
    auto smallest = rstd_try(shorthand ? normal(options) : string_option("smallestUnit"_str));
    if (smallest.abrupt())
        return Ok(rstd::move(smallest));
    Option<Integer> offset;
    if (op == Operation::FormatInstant) {
        auto zone = rstd_try(get("timeZone"_str));
        if (zone.abrupt())
            return Ok(rstd::move(zone));
        if (!zone.value()->is_Undefined()) {
            if (!zone.value()->is_String())
                return Ok(context.type_error("expected a time zone string"_str));
            offset = parse_fixed_zone(zone.value()->as_String().value);
            if (!offset)
                return Ok(context.range_error("invalid or unsupported time zone"_str));
        }
    }
    Unit unit{1, 9};
    if (!smallest.value()->is_Undefined()) {
        auto selected = time_unit(smallest.value()->as_String().value, duration);
        if (!selected || (format && selected->length == hour) ||
            (op == Operation::FormatDuration && selected->length == minute))
            return Ok(context.range_error("invalid smallest unit"_str));
        unit = *selected;
        digits = unit.digits;
        if (format)
            increment = unit.length;
    } else if (round && (!duration || largest.value()->is_Undefined())) {
        return Ok(context.range_error("missing smallest unit"_str));
    }
    if (op == Operation::RoundInstant && (day / unit.length) % increment != 0)
        return Ok(context.range_error("rounding increment must divide a day"_str));
    if (difference || duration) {
        if (duration && out.largest < 3)
            return Ok(context.range_error("calendar units require a relative date"_str));
        auto big = duration ? scales[out.largest] : second;
        if (unit.length > big)
            big = unit.length;
        if (!largest.value()->is_Undefined() &&
            largest.value()->as_String().value != text("auto"_str)) {
            auto selected = time_unit(largest.value()->as_String().value, duration);
            if (!selected || selected->length < unit.length)
                return Ok(context.range_error("invalid largest unit"_str));
            big = selected->length;
        }
        unsigned i = 3;
        while (i < 9 && scales[i] != big)
            ++i;
        out.largest = i;
        Integer base = unit.length == hour ? 24 : unit.length >= second ? 60 : 1000;
        if (unit.length == day) {
            out.day_increment = increment;
            increment = 1;
        } else if (increment >= base || base % increment)
            return Ok(context.range_error("invalid difference increment"_str));
    }
    out.increment = format ? increment : increment * unit.length;
    out.mode = mode;
    out.digits = digits;
    out.offset = offset;
    return normal(Value{});
}
} // namespace vecjs::builtins::temporal
