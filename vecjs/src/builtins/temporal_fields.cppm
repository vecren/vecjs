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
    if (!id_only &&
        (context.heap().zoned_date_time_value(input) || context.heap().plain_date_value(input) ||
         context.heap().plain_date_time_value(input) ||
         context.heap().plain_year_month_value(input) ||
         context.heap().plain_month_day_value(input)))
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

template <class Context>
auto time_zone(Context &context, Value value, FixedZone &out, bool id_only = false)
    -> Result<Completion, Diagnostic> {
    if (!id_only) {
        if (auto current = context.heap().zoned_date_time_value(value)) {
            out = current->zone;
            return normal(Value{});
        }
    }
    if (!value.is_String())
        return Ok(context.type_error("expected a time zone identifier"_str));
    auto zone = parse_zone(value.as_String().value, id_only);
    if (!zone)
        return Ok(context.range_error("invalid or unsupported time zone"_str));
    out = *zone;
    return normal(Value{});
}

template <class Context>
auto disambiguation(Context &context, Value options, Span span) -> Result<Completion, Diagnostic> {
    if (options.is_Undefined())
        return normal(Value{});
    if (!options.is_Object())
        return Ok(context.type_error("expected options"_str));
    auto field = rstd_try(context.get(options, text("disambiguation"_str), span));
    if (field.abrupt() || field.value()->is_Undefined())
        return Ok(rstd::move(field));
    auto name = rstd_try(coercion::to_string(context, *field.value(), span));
    if (name.abrupt())
        return Ok(rstd::move(name));
    auto &mode = name.value()->as_String().value;
    if (mode != text("compatible"_str) && mode != text("earlier"_str) &&
        mode != text("later"_str) && mode != text("reject"_str))
        return Ok(context.range_error("invalid disambiguation"_str));
    return normal(Value{});
}

template <class Context>
auto zoned_options(Context &context, Value options, OffsetMode &mode, bool &constrain, Span span)
    -> Result<Completion, Diagnostic> {
    if (options.is_Undefined())
        return normal(Value{});
    auto dis = rstd_try(disambiguation(context, options, span));
    if (dis.abrupt())
        return Ok(rstd::move(dis));
    auto field = rstd_try(context.get(options, text("offset"_str), span));
    if (field.abrupt())
        return Ok(rstd::move(field));
    if (!field.value()->is_Undefined()) {
        auto name = rstd_try(coercion::to_string(context, *field.value(), span));
        if (name.abrupt())
            return Ok(rstd::move(name));
        auto &str = name.value()->as_String().value;
        if (str == text("reject"_str))
            mode = OffsetMode::Reject;
        else if (str == text("use"_str))
            mode = OffsetMode::Use;
        else if (str == text("ignore"_str))
            mode = OffsetMode::Ignore;
        else if (str == text("prefer"_str))
            mode = OffsetMode::Prefer;
        else
            return Ok(context.range_error("invalid offset option"_str));
    }
    return overflow(context, options, constrain, span);
}
enum class Use { From, With };
enum class Target { Date, Time, DateTime, Relative, Zoned, YearMonth, MonthDay };
struct Prepared {
    PlainDateTime local;
    Option<Integer> utc_time;
    Option<ZonedDateTime> zoned{};
};
template <class Context>
auto prepare(Context &context, Value input, Value options, Prepared &out, Span span, Target target,
             Use use) -> Result<Completion, Diagnostic> {
    bool partial = use == Use::With, relative = target == Target::Relative, constrain = true;
    bool zoned = target == Target::Zoned;
    OffsetMode mode = partial ? OffsetMode::Prefer : OffsetMode::Reject;
    bool ym = target == Target::YearMonth, md = target == Target::MonthDay;
    bool dated = target != Target::Time, timed = target != Target::Date && !ym && !md;
    if (auto value = context.heap().zoned_date_time_value(input);
        value && (partial || (!ym && !md))) {
        if (partial)
            return Ok(context.type_error("expected partial fields"_str));
        out.local = value->local();
        out.utc_time = value->relative().utc_time;
        out.zoned = Some(*value);
        if (zoned)
            return zoned_options(context, options, mode, constrain, span);
        return overflow(context, options, constrain, span);
    }
    if (partial &&
        (context.heap().plain_date_value(input) || context.heap().plain_time_value(input) ||
         context.heap().plain_date_time_value(input) ||
         context.heap().plain_year_month_value(input) ||
         context.heap().plain_month_day_value(input)))
        return Ok(context.type_error("expected partial temporal fields"_str));
    if (ym || md) {
        if (auto value = ym ? context.heap().plain_year_month_value(input)
                            : context.heap().plain_month_day_value(input)) {
            out.local.date = value->value;
            return overflow(context, options, constrain, span);
        }
    } else if (!zoned) {
        if (auto value = context.heap().plain_date_time_value(input)) {
            out.local = *value;
            return overflow(context, options, constrain, span);
        }
        if (dated) {
            if (auto value = context.heap().plain_date_value(input)) {
                out.local.date = *value;
                return overflow(context, options, constrain, span);
            }
        } else if (auto value = context.heap().plain_time_value(input)) {
            out.local.time = *value;
            return overflow(context, options, constrain, span);
        }
    }
    if (input.is_String() && !partial) {
        auto &str = input.as_String().value;
        if (zoned) {
            auto parsed = parse_zoned(str);
            if (!parsed)
                return Ok(context.range_error("invalid zoned ISO string"_str));
            auto opt = rstd_try(zoned_options(context, options, mode, constrain, span));
            if (opt.abrupt())
                return Ok(rstd::move(opt));
            out.zoned = parsed->resolve(mode);
            if (!out.zoned)
                return Ok(context.range_error("invalid zoned date-time"_str));
            return normal(Value{});
        }
        if (ym || md) {
            auto value = parse_reference(str, ym);
            if (!value)
                return Ok(context.range_error("invalid ISO date"_str));
            out.local.date = value->value;
        } else if (target == Target::Time) {
            auto time = parse_time(str);
            if (!time)
                return Ok(context.range_error("invalid ISO time"_str));
            out.local.time = *time;
        } else if (target == Target::DateTime) {
            auto value = parse_date_time(str);
            if (!value)
                return Ok(context.range_error("invalid ISO date-time"_str));
            out.local = *value;
        } else {
            auto value = parse_date(str, relative);
            if (!value)
                return Ok(context.range_error("invalid ISO date"_str));
            out.local.date = value->date;
            out.utc_time = value->utc_time;
        }
        return overflow(context, options, constrain, span);
    }
    if (!input.is_Object())
        return Ok(context.type_error("expected date fields"_str));
    if (dated || partial) {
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
    }
    double year{}, month{}, day{};
    bool has_year = false;
    int code = -1;
    double clock[6]{};
    bool has_time = false;
    if (partial && timed)
        for (unsigned i = 0; i < 6; ++i)
            clock[i] = out.local.time.component(i);
    Option<Integer> offset;
    Option<FixedZone> zone;
    if (zoned && partial)
        zone = Some(out.zoned->zone);
    enum Kind { Day, Time, Month, Code, Offset, Zone, Year };
    struct Field {
        ref<str> name;
        Kind kind;
        unsigned index{};
    };
    constexpr Field order[] = {{"day"_str, Day},
                               {"hour"_str, Time, 0},
                               {"microsecond"_str, Time, 4},
                               {"millisecond"_str, Time, 3},
                               {"minute"_str, Time, 1},
                               {"month"_str, Month},
                               {"monthCode"_str, Code},
                               {"nanosecond"_str, Time, 5},
                               {"offset"_str, Offset},
                               {"second"_str, Time, 2},
                               {"timeZone"_str, Zone},
                               {"year"_str, Year}};
    for (const auto &item : order) {
        auto kind = item.kind;
        if ((ym && kind == Day) || (!dated && kind != Time) || (!timed && kind == Time) ||
            (!relative && !zoned && (kind == Offset || kind == Zone)) || (partial && kind == Zone))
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
            FixedZone parsed;
            auto check = rstd_try(time_zone(context, field, parsed));
            if (check.abrupt())
                return Ok(rstd::move(check));
            zone = Some(parsed);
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
                clock[item.index] = n;
                has_time = true;
            }
        }
    }
    if (zoned && !zone)
        return Ok(context.type_error("missing time zone"_str));
    if (!dated && !has_time)
        return Ok(context.type_error("expected a time field"_str));
    if (partial && dated) {
        if (!offset && !has_time && !has_year && !day && !month && code < 0)
            return Ok(context.type_error("expected partial date fields"_str));
        auto p = out.local.date.parts();
        if (!has_year)
            year = p.year;
        if (!day)
            day = p.day;
        if (!month && code < 0)
            month = p.month + 1;
    }
    auto opt = rstd_try(zoned ? zoned_options(context, options, mode, constrain, span)
                              : overflow(context, options, constrain, span));
    if (opt.abrupt())
        return Ok(rstd::move(opt));
    if (timed) {
        auto checked = PlainTime::from_fields(clock, constrain);
        if (!checked)
            return Ok(context.range_error("invalid time"_str));
        out.local.time = *checked;
        if (!dated)
            return normal(Value{});
    }
    if (ym)
        day = 1;
    if (md && !has_year) {
        year = 1972;
        has_year = true;
    }
    if ((!partial && !has_year) || !day || (!month && code < 0))
        return Ok(context.type_error("missing date field"_str));
    if (code >= 0) {
        if (!code || code > 12 || (month && month != code))
            return Ok(context.range_error("invalid ISO month code"_str));
        month = code;
    }
    if (ym || md) {
        auto result = ym ? ReferenceDate::year_month(year, month, day, constrain)
                         : ReferenceDate::month_day(year, month, day, constrain);
        if (!result)
            return Ok(context.range_error("invalid reference date"_str));
        out.local.date = result->value;
        return normal(Value{});
    }
    auto value = PlainDate::from_fields(year, month, day, constrain);
    if (!value)
        return Ok(context.range_error("date outside supported range"_str));
    if (zone) {
        if (partial && !offset)
            offset = Some(zone->offset);
        ZonedFields input_fields{{*value, out.local.time}, *zone, offset};
        auto resolved = input_fields.resolve(mode);
        if (!resolved)
            return Ok(context.range_error(
                "time zone offset mismatch or date outside supported range"_str));
        out.zoned = resolved;
        out.local = resolved->local();
        out.utc_time = resolved->relative().utc_time;
    } else
        out.local.date = *value;
    return normal(Value{});
}

template <class Context>
auto read_date(Context &context, Value input, Value options, PlainDate &out, Span span,
               Use use = Use::From) -> Result<Completion, Diagnostic> {
    Prepared result{{out, {}}, None()};
    auto read = rstd_try(prepare(context, input, options, result, span, Target::Date, use));
    if (!read.abrupt())
        out = result.local.date;
    return Ok(rstd::move(read));
}
} // namespace vecjs::builtins::temporal::fields
