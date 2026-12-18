module;
#include <rstd/macro.hpp>
export module vecjs:builtins.temporal_fields;
import :builtins.common;
import :core.temporal_iso;
import :core.date;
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
auto calendar(Context &context, Value input, bool id_only, CalendarId &result)
    -> Result<Completion, Diagnostic> {
    if (!id_only && input.is_Object()) {
        auto &heap = context.heap();
        if (auto z = heap.zoned_date_time_value(input))
            result = z->calendar;
        else if (auto d = heap.plain_date_value(input))
            result = d->calendar;
        else if (auto dt = heap.plain_date_time_value(input))
            result = dt->date.calendar;
        else if (auto ym = heap.plain_year_month_value(input))
            result = ym->value.calendar;
        else if (auto md = heap.plain_month_day_value(input))
            result = md->value.calendar;
        else
            return Ok(context.type_error("expected a calendar string or Temporal object"_str));
        return normal(Value{});
    }
    if (!input.is_String())
        return Ok(context.type_error("expected a calendar string"_str));
    auto id = parse_calendar(input.as_String().value, id_only);
    if (!id)
        return Ok(context.range_error("invalid or unsupported calendar"_str));
    result = *id;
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

inline auto month_code(const JsString &s) -> Option<liintl::MonthCode> {
    auto u = s.units();
    if ((u.len() != usize(3) && (u.len() != usize(4) || u[usize(3)] != u16('L'))) ||
        u[usize(0)] != u16('M'))
        return None();
    unsigned a = u[usize(1)].to_primitive() - '0', b = u[usize(2)].to_primitive() - '0';
    if (a > 9 || b > 9)
        return None();
    return Some(liintl::MonthCode{10 * a + b, u.len() == usize(4)});
}

template <class Context>
auto time_zone(Context &context, Value value, TimeZone &out, bool id_only = false)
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
auto disambiguation(Context &context, Value options, Disambiguation &choice, Span span)
    -> Result<Completion, Diagnostic> {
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
    if (mode == text("earlier"_str))
        choice = Disambiguation::Earlier;
    else if (mode == text("later"_str))
        choice = Disambiguation::Later;
    else if (mode == text("reject"_str))
        choice = Disambiguation::Reject;
    else if (mode != text("compatible"_str))
        return Ok(context.range_error("invalid disambiguation"_str));
    return normal(Value{});
}

template <class Context>
auto zoned_options(Context &context, Value options, OffsetMode &mode, Disambiguation &choice,
                   bool &constrain, Span span) -> Result<Completion, Diagnostic> {
    if (options.is_Undefined())
        return normal(Value{});
    auto dis = rstd_try(disambiguation(context, options, choice, span));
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
struct DateInput {
    double year{}, month{}, day{}, era_year{};
    bool has_year{}, has_era{}, has_era_year{};
    String era;
    Option<liintl::MonthCode> code;

    template <class Context>
    auto read_era(Context &context, Value source, Span span) -> Result<Completion, Diagnostic> {
        auto era_field = rstd_try(context.get(source, text("era"_str), span));
        if (era_field.abrupt())
            return Ok(rstd::move(era_field));
        if (!era_field.value()->is_Undefined()) {
            auto name = rstd_try(
                coercion::to_primitive(context, *era_field.value(), coercion::Hint::String, span));
            if (name.abrupt())
                return Ok(rstd::move(name));
            if (!name.value()->is_String())
                return Ok(context.type_error("expected a string field"_str));
            has_era = true;
            era = name.value()->as_String().value.to_utf8_lossy();
        }
        auto year_field = rstd_try(context.get(source, text("eraYear"_str), span));
        if (year_field.abrupt())
            return Ok(rstd::move(year_field));
        if (!year_field.value()->is_Undefined()) {
            auto n = rstd_try(integer(context, *year_field.value(), era_year, span));
            if (n.abrupt())
                return Ok(rstd::move(n));
            has_era_year = true;
        }
        return normal(Value{});
    }

    auto any() const -> bool { return has_year || has_era || has_era_year || day || month || code; }
    void merge(PlainDate base, bool md) {
        auto current = base.fields();
        if (!md && !has_year && !has_era && !has_era_year) {
            year = current.year;
            has_year = true;
        }
        if (!day)
            day = current.day;
        if (!month && !code)
            code = Some(current.code);
    }
    auto complete(CalendarId id, bool ym, bool md) const -> bool {
        if (has_era != has_era_year || (!day && !ym) || (!month && !code))
            return false;
        return has_year || has_era || (md && (!month || id == CalendarId::Iso));
    }
    auto resolve(CalendarId id, bool ym, bool md, bool constrain) const -> Option<PlainDate> {
        auto y = has_year ? year : 1972.0;
        auto m = month;
        auto d = ym ? 1.0 : day;
        if (id == CalendarId::Iso) {
            if (code) {
                if (!code->number || code->number > 12 || code->leap ||
                    (month && month != code->number))
                    return None();
                m = code->number;
            }
            if (!ym && !md)
                return PlainDate::from_fields(y, m, d, constrain);
            auto result = ym ? ReferenceDate::year_month(y, m, d, constrain)
                             : ReferenceDate::month_day(y, m, d, constrain);
            if (!result)
                return None();
            return Some(result->value);
        }
        if (has_era) {
            if (era_year < -liintl::calendar_year_limit || era_year > liintl::calendar_year_limit)
                return None();
            auto resolved = liintl::year_from_era(id, era.as_str(), Integer(era_year));
            if (!resolved || (has_year && *resolved != year))
                return None();
            y = *resolved;
        }
        if (y < -liintl::calendar_year_limit || y > liintl::calendar_year_limit)
            return None();
        // Bound conversion to integers without changing constrain/reject semantics.
        auto day_number = Integer(d > 31 ? 32 : d);
        if (md && !has_year && !has_era) {
            auto ref = liintl::month_day_reference(id, *code, day_number, constrain);
            if (!ref)
                return None();
            return PlainDate::from_day(*ref, id);
        }
        if (code) {
            auto ordinal = liintl::month_from_code(id, Integer(y), *code, constrain);
            if (!ordinal || (month && month != *ordinal))
                return None();
            m = *ordinal;
        }
        auto days = liintl::date_from_fields(id, Integer(y), Integer(m > 13 ? 14 : m), day_number,
                                             constrain);
        if (!days)
            return None();
        if (ym) {
            auto p = date::parts_from_day(*days, 0);
            if (!ReferenceDate::year_month(p.year, p.month + 1, p.day))
                return None();
            return Some(PlainDate{*days, id});
        }
        auto result = PlainDate::from_day(*days, id);
        if (!result || !md)
            return result;
        auto ref = ReferenceDate::from_date(*result, false, constrain);
        if (!ref)
            return None();
        return Some(ref->value);
    }
};
struct Prepared {
    PlainDateTime local;
    Option<ZonedDateTime> zoned{};
};
template <class Context>
auto prepare(Context &context, Value input, Value options, Prepared &out, Span span, Target target,
             Use use) -> Result<Completion, Diagnostic> {
    bool partial = use == Use::With, relative = target == Target::Relative, constrain = true;
    bool zoned = target == Target::Zoned;
    Disambiguation choice = Disambiguation::Compatible;
    OffsetMode mode = partial ? OffsetMode::Prefer : OffsetMode::Reject;
    bool ym = target == Target::YearMonth, md = target == Target::MonthDay;
    bool dated = target != Target::Time, timed = target != Target::Date && !ym && !md;
    if (auto value = context.heap().zoned_date_time_value(input);
        value && (partial || (!ym && !md))) {
        if (partial)
            return Ok(context.type_error("expected partial fields"_str));
        out.local = value->local();
        out.zoned = Some(*value);
        if (zoned)
            return zoned_options(context, options, mode, choice, constrain, span);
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
            auto opt = rstd_try(zoned_options(context, options, mode, choice, constrain, span));
            if (opt.abrupt())
                return Ok(rstd::move(opt));
            out.zoned = parsed->resolve(mode, choice);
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
            out.zoned = value->zoned;
        }
        return overflow(context, options, constrain, span);
    }
    if (!input.is_Object())
        return Ok(context.type_error("expected date fields"_str));
    auto id = partial ? out.local.date.calendar : CalendarId::Iso;
    if (dated || partial) {
        auto cal = rstd_try(context.get(input, text("calendar"_str), span));
        if (cal.abrupt())
            return Ok(rstd::move(cal));
        if (!cal.value()->is_Undefined()) {
            if (partial)
                return Ok(context.type_error("unexpected calendar"_str));
            auto check = rstd_try(calendar(context, *cal.value(), false, id));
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
    DateInput date;
    double clock[6]{};
    bool has_time = false;
    if (partial && timed)
        for (unsigned i = 0; i < 6; ++i)
            clock[i] = out.local.time.component(i);
    Option<Integer> offset;
    Option<TimeZone> zone;
    if (zoned && partial)
        zone = Some(out.zoned->zone);
    enum Kind { Day, Era, Time, Month, Code, Offset, Zone, Year };
    struct Field {
        ref<str> name;
        Kind kind;
        unsigned index{};
    };
    constexpr Field order[] = {{"day"_str, Day},
                               {"era"_str, Era},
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
        if ((kind == Era && !liintl::has_eras(id)) || (ym && kind == Day) ||
            (!dated && kind != Time) || (!timed && kind == Time) ||
            (!relative && !zoned && (kind == Offset || kind == Zone)) || (partial && kind == Zone))
            continue;
        if (kind == Era) {
            auto read = rstd_try(date.read_era(context, input, span));
            if (read.abrupt())
                return Ok(rstd::move(read));
            continue;
        }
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
                date.code = month_code(str.value()->as_String().value);
                if (!date.code)
                    return Ok(context.range_error("invalid month code syntax"_str));
            } else {
                offset = parse_offset(str.value()->as_String().value);
                if (!offset)
                    return Ok(context.range_error("invalid UTC offset"_str));
            }
        } else if (kind == Zone) {
            TimeZone parsed;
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
                date.day = n;
            if (kind == Month)
                date.month = n;
            if (kind == Year) {
                date.year = n;
                date.has_year = true;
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
        if (!offset && !has_time && !date.any())
            return Ok(context.type_error("expected partial date fields"_str));
        date.merge(out.local.date, md);
    }
    auto opt = rstd_try(zoned ? zoned_options(context, options, mode, choice, constrain, span)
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
    if (!date.complete(id, ym, md))
        return Ok(context.type_error("missing date field"_str));
    auto value = date.resolve(id, ym, md, constrain);
    if (!value)
        return Ok(context.range_error("date outside supported range"_str));
    if (zone) {
        if (partial && !offset)
            offset = Some(out.zoned->offset());
        ZonedFields input_fields{{*value, out.local.time}, *zone, offset};
        auto resolved = input_fields.resolve(mode, choice);
        if (!resolved)
            return Ok(context.range_error(
                "time zone offset mismatch or date outside supported range"_str));
        out.zoned = resolved;
        out.local = resolved->local();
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
