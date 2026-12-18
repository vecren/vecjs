module;
#include <rstd/macro.hpp>
export module vecjs:builtins.temporal_fields;
import :builtins.common;
import :core.temporal_iso;
import rstd;
using namespace rstd::prelude;
using namespace rstd::literals;

export namespace vecjs::builtins::temporal::fields {
using namespace vecjs::temporal;
template <class Context>
auto integer(Context &context, Value input, double &result, Span span)
    -> Result<Completion, Diagnostic> {
    auto n = rstd_try(coercion::to_number(context, input, span));
    if (n.abrupt())
        return Ok(rstd::move(n));
    auto number = f64(n.value()->as_Number().value);
    if (!number.is_finite())
        return Ok(context.range_error("invalid date field"_str));
    result = number.trunc().to_primitive();
    return normal(Value{});
}

template <class Context>
auto calendar(Context &context, Value input, bool id_only) -> Result<Completion, Diagnostic> {
    if (!id_only && context.heap().plain_date_value(input))
        return normal(Value{});
    if (!input.is_String())
        return Ok(context.type_error("expected a calendar string"_str));
    if (!iso_calendar(input.as_String().value, id_only))
        return Ok(context.range_error("invalid or unsupported calendar"_str));
    return normal(Value{});
}

template <class Context>
auto overflow(Context &context, Value options, bool &constrain, Span span)
    -> Result<Completion, Diagnostic> {
    if (options.is_Undefined())
        return normal(Value{});
    if (!options.is_Object())
        return Ok(context.type_error("expected date options"_str));
    auto v = rstd_try(context.get(options, text("overflow"_str), span));
    if (v.abrupt() || v.value()->is_Undefined())
        return Ok(rstd::move(v));
    auto str = rstd_try(coercion::to_string(context, *v.value(), span));
    if (str.abrupt())
        return Ok(rstd::move(str));
    auto &name = str.value()->as_String().value;
    if (name == text("reject"_str))
        constrain = false;
    else if (name != text("constrain"_str))
        return Ok(context.range_error("invalid overflow"_str));
    return normal(Value{});
}

inline auto month_code(const JsString &s) -> int {
    auto u = s.units();
    if ((u.len() != usize(3) && (u.len() != usize(4) || u[usize(3)] != u16('L'))) ||
        u[usize(0)] != u16('M'))
        return -1;
    unsigned a = u[usize(1)].to_primitive() - '0', b = u[usize(2)].to_primitive() - '0';
    if (a > 9 || b > 9)
        return -1;
    return u.len() == usize(4) ? 100 : int(10 * a + b);
}

enum class Use { From, With, Relative };
template <class Context>
auto prepare_date(Context &context, Value input, Value options, RelativeDate &out, Span span,
                  Use use) -> Result<Completion, Diagnostic> {
    bool partial = use == Use::With, relative = use == Use::Relative, constrain = true;
    if (auto value = context.heap().plain_date_value(input)) {
        if (partial)
            return Ok(context.type_error("expected partial date fields"_str));
        out.date = *value;
        return overflow(context, options, constrain, span);
    }
    if (input.is_String() && !partial) {
        auto value = parse_date(input.as_String().value, relative);
        if (!value)
            return Ok(context.range_error("invalid ISO date"_str));
        out = *value;
        return overflow(context, options, constrain, span);
    }
    if (!input.is_Object())
        return Ok(context.type_error("expected date fields"_str));
    auto cal = rstd_try(context.get(input, text("calendar"_str), span));
    if (cal.abrupt())
        return Ok(rstd::move(cal));
    if (!cal.value()->is_Undefined()) {
        if (partial)
            return Ok(context.type_error("unexpected calendar"_str));
        auto check = rstd_try(calendar(context, *cal.value(), false));
        if (check.abrupt())
            return Ok(rstd::move(check));
    }
    if (partial) {
        auto zone = rstd_try(context.get(input, text("timeZone"_str), span));
        if (zone.abrupt())
            return Ok(rstd::move(zone));
        if (!zone.value()->is_Undefined())
            return Ok(context.type_error("unexpected time zone"_str));
    }
    double year{}, month{}, day{};
    bool has_year = false;
    int code = -1;
    Integer time{};
    Option<Integer> offset, zone;
    enum Kind { Day, Time, Month, Code, Offset, Zone, Year };
    struct Field {
        ref<str> name;
        Kind kind;
        Integer scale{};
    };
    constexpr Field order[] = {{"day"_str, Day},
                               {"hour"_str, Time, vecjs::temporal::hour},
                               {"microsecond"_str, Time, 1000},
                               {"millisecond"_str, Time, 1000000},
                               {"minute"_str, Time, minute},
                               {"month"_str, Month},
                               {"monthCode"_str, Code},
                               {"nanosecond"_str, Time, 1},
                               {"offset"_str, Offset},
                               {"second"_str, Time, second},
                               {"timeZone"_str, Zone},
                               {"year"_str, Year}};
    for (const auto &item : order) {
        auto kind = item.kind;
        if (!relative && (kind == Time || kind == Offset || kind == Zone))
            continue;
        auto v = rstd_try(context.get(input, text(item.name), span));
        if (v.abrupt())
            return Ok(rstd::move(v));
        auto field = *v.value();
        if (field.is_Undefined())
            continue;
        if (kind == Code || kind == Offset) {
            auto str =
                rstd_try(coercion::to_primitive(context, field, coercion::Hint::String, span));
            if (str.abrupt())
                return Ok(rstd::move(str));
            if (!str.value()->is_String())
                return Ok(context.type_error("expected a string field"_str));
            if (kind == Code) {
                code = month_code(str.value()->as_String().value);
                if (code < 0)
                    return Ok(context.range_error("invalid month code syntax"_str));
            } else {
                offset = parse_offset(str.value()->as_String().value);
                if (!offset)
                    return Ok(context.range_error("invalid UTC offset"_str));
            }
        } else if (kind == Zone) {
            if (!field.is_String())
                return Ok(context.type_error("expected a time zone"_str));
            zone = parse_fixed_zone(field.as_String().value);
            if (!zone)
                return Ok(context.range_error("invalid or unsupported time zone"_str));
        } else {
            double n{};
            auto read = rstd_try(integer(context, field, n, span));
            if (read.abrupt())
                return Ok(rstd::move(read));
            if ((kind == Day || kind == Month) && n <= 0)
                return Ok(context.range_error("expected a positive date field"_str));
            if (kind == Day)
                day = n;
            if (kind == Month)
                month = n;
            if (kind == Year) {
                year = n;
                has_year = true;
            }
            if (kind == Time) {
                auto maximum = item.scale == hour ? 23 : item.scale >= second ? 59 : 999;
                time += Integer(n < 0 ? 0 : n > maximum ? maximum : n) * item.scale;
            }
        }
    }
    if (partial) {
        if (!has_year && !day && !month && code < 0)
            return Ok(context.type_error("expected partial date fields"_str));
        auto p = out.date.parts();
        if (!has_year)
            year = p.year;
        if (!day)
            day = p.day;
        if (!month && code < 0)
            month = p.month + 1;
    }
    auto opt = rstd_try(overflow(context, options, constrain, span));
    if (opt.abrupt())
        return Ok(rstd::move(opt));
    if ((!partial && !has_year) || !day || (!month && code < 0))
        return Ok(context.type_error("missing date field"_str));
    if (code >= 0) {
        if (!code || code > 12 || (month && month != code))
            return Ok(context.range_error("invalid ISO month code"_str));
        month = code;
    }
    auto value = PlainDate::from_fields(year, month, day, constrain);
    if (!value)
        return Ok(context.range_error("date outside supported range"_str));
    if (zone) {
        auto resolved = RelativeDate::fixed(*value, time, *zone, offset);
        if (!resolved)
            return Ok(context.range_error(
                "time zone offset mismatch or date outside supported range"_str));
        out = *resolved;
    } else
        out.date = *value;
    return normal(Value{});
}

template <class Context>
auto read_date(Context &context, Value input, Value options, PlainDate &out, Span span,
               Use use = Use::From) -> Result<Completion, Diagnostic> {
    RelativeDate result{out, None()};
    auto read = rstd_try(prepare_date(context, input, options, result, span, use));
    if (!read.abrupt())
        out = result.date;
    return Ok(rstd::move(read));
}
} // namespace vecjs::builtins::temporal::fields
