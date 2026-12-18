module;
#include <rstd/macro.hpp>

export module vecjs:builtins.temporal_options;
import :builtins.common;
import :builtins.temporal_fields;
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
    unsigned index;
    int digits;
    auto length() const -> Integer { return scales[index]; }
};
constexpr ref<str> duration_fields[] = {
    "years"_str,   "months"_str,  "weeks"_str,        "days"_str,         "hours"_str,
    "minutes"_str, "seconds"_str, "milliseconds"_str, "microseconds"_str, "nanoseconds"_str};

inline auto parse_unit(const JsString &name, bool calendar = false) -> Option<Unit> {
    constexpr ref<str> singular[] = {
        "year"_str,   "month"_str,  "week"_str,        "day"_str,         "hour"_str,
        "minute"_str, "second"_str, "millisecond"_str, "microsecond"_str, "nanosecond"_str};
    constexpr int digits[] = {-7, -6, -5, -4, -3, -2, 0, 3, 6, 9};
    for (unsigned i = calendar ? 0 : 4; i < 10; ++i)
        if (name == text(singular[i]) || name == text(duration_fields[i]))
            return Some(Unit{i, digits[i]});
    return None();
}

enum class Operation {
    RoundInstant,
    FormatInstant,
    FormatDuration,
    Difference,
    DateDifference,
    MonthDifference,
    RoundDuration,
    RoundTime,
    RoundDateTime,
    FormatTime,
    FormatDateTime,
    TimeDifference,
    ZonedDifference,
    FormatZoned,
    DateTimeDifference
};
template <class Context>
auto relative_to(Context &context, Value options, Option<RelativeDate> &out, Span span)
    -> Result<Completion, Diagnostic> {
    if (!options.is_Object())
        return normal(Value{});
    auto relative = rstd_try(context.get(options, text("relativeTo"_str), span));
    if (relative.abrupt() || relative.value()->is_Undefined())
        return Ok(rstd::move(relative));
    fields::Prepared date;
    auto read = rstd_try(fields::prepare(context, *relative.value(), Value{}, date, span,
                                         fields::Target::Relative, fields::Use::From));
    if (!read.abrupt())
        out = Some(RelativeDate{date.local.date, date.zoned});
    return Ok(rstd::move(read));
}
struct Precision {
    Integer increment{1};
    Integer calendar_increment{1};
    unsigned smallest{9};
    Option<RelativeDate> relative;
    Rounding mode{Rounding::Down};
    int digits{-1};
    unsigned largest{6};
    bool show_offset{true}, show_zone{true}, critical_zone{};
    Option<TimeZone> time_zone;
};
template <class Context>
auto read_options(Context &context, Value options, Operation op, bool negative, Precision &out,
                  Span span) -> Result<Completion, Diagnostic> {
    bool duration = op == Operation::RoundDuration;
    bool clock_round = op == Operation::RoundTime || op == Operation::RoundDateTime;
    bool round = op == Operation::RoundInstant || duration || clock_round;
    bool month_diff = op == Operation::MonthDifference;
    bool date_diff = op == Operation::DateDifference;
    bool datetime_diff = op == Operation::DateTimeDifference || op == Operation::ZonedDifference;
    bool difference = month_diff || date_diff || datetime_diff || op == Operation::TimeDifference ||
                      op == Operation::Difference;
    bool calendar = month_diff || duration || date_diff || datetime_diff;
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
        auto relative = rstd_try(relative_to(context, options, out.relative, span));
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
    if (op == Operation::FormatZoned) {
        auto opt = rstd_try(string_option("offset"_str));
        if (opt.abrupt())
            return Ok(rstd::move(opt));
        if (!opt.value()->is_Undefined()) {
            auto &v = opt.value()->as_String().value;
            if (v == text("never"_str))
                out.show_offset = false;
            else if (v != text("auto"_str))
                return Ok(context.range_error("invalid offset display"_str));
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
    Option<TimeZone> time_zone;
    if (op == Operation::FormatZoned) {
        auto opt = rstd_try(string_option("timeZoneName"_str));
        if (opt.abrupt())
            return Ok(rstd::move(opt));
        if (!opt.value()->is_Undefined()) {
            auto &v = opt.value()->as_String().value;
            if (v == text("never"_str))
                out.show_zone = false;
            else if (v == text("critical"_str))
                out.critical_zone = true;
            else if (v != text("auto"_str))
                return Ok(context.range_error("invalid time zone display"_str));
        }
    }
    if (op == Operation::FormatInstant) {
        auto zone = rstd_try(get("timeZone"_str));
        if (zone.abrupt())
            return Ok(rstd::move(zone));
        if (!zone.value()->is_Undefined()) {
            TimeZone parsed;
            auto check = rstd_try(fields::time_zone(context, *zone.value(), parsed));
            if (check.abrupt())
                return Ok(rstd::move(check));
            time_zone = Some(parsed);
        }
    }
    Unit unit = month_diff ? Unit{1, -6} : date_diff ? Unit{3, -4} : Unit{9, 9};
    if (!smallest.value()->is_Undefined()) {
        auto selected = parse_unit(smallest.value()->as_String().value,
                                   calendar || op == Operation::RoundDateTime);
        if (!selected || (clock_round && selected->index < 3) ||
            (month_diff && selected->index > 1) || (date_diff && selected->index > 3) ||
            (format && selected->index == 4) ||
            (op == Operation::FormatDuration && selected->index == 5))
            return Ok(context.range_error("invalid smallest unit"_str));
        unit = *selected;
        digits = unit.digits;
        if (format)
            increment = unit.length();
    } else if (round && (!duration || largest.value()->is_Undefined())) {
        return Ok(context.range_error("missing smallest unit"_str));
    }
    if (op == Operation::RoundInstant && (day / unit.length()) % increment != 0)
        return Ok(context.range_error("rounding increment must divide a day"_str));
    if (clock_round && unit.index == 3 && increment != 1)
        return Ok(context.range_error("invalid day increment"_str));
    if (difference || duration || clock_round) {
        auto big = month_diff                         ? 0u
                   : op == Operation::ZonedDifference ? 4u
                   : date_diff || datetime_diff       ? 3u
                   : duration                         ? out.largest
                   : op == Operation::TimeDifference  ? 4u
                                                      : 6u;
        if (unit.index < big)
            big = unit.index;
        if (!largest.value()->is_Undefined() &&
            largest.value()->as_String().value != text("auto"_str)) {
            auto selected = parse_unit(largest.value()->as_String().value, calendar);
            if (!selected || selected->index > unit.index)
                return Ok(context.range_error("invalid largest unit"_str));
            big = selected->index;
        }
        if (duration && !out.relative && (big < 3 || out.largest < 3))
            return Ok(context.range_error("calendar units require a relative date"_str));
        out.largest = big;
        out.smallest = unit.index;
        Integer base = unit.index == 4 ? 24 : unit.index <= 6 ? 60 : 1000;
        if (unit.index <= 3) {
            if (duration && big != unit.index && increment != 1)
                return Ok(context.range_error("calendar rounding requires a single unit"_str));
            out.calendar_increment = increment;
            increment = 1;
        } else if (increment >= base || base % increment)
            return Ok(context.range_error("invalid difference increment"_str));
    }
    out.increment = format ? increment : increment * unit.length();
    out.mode = mode;
    out.digits = digits;
    out.time_zone = time_zone;
    return normal(Value{});
}
} // namespace vecjs::builtins::temporal
