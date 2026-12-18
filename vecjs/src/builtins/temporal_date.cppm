module;
#include <rstd/macro.hpp>
export module vecjs:builtins.temporal_date;
import :builtins.temporal_duration;
import :builtins.temporal_fields;
import :builtins.common;
import :builtins.intl_date;
import :core.temporal_calendar;
import :core.date;
import rstd;
using namespace rstd::prelude;
using namespace rstd::literals;

export namespace vecjs::builtins::temporal::plain_date {
using namespace vecjs::temporal;
template <class Context>
auto create(Context &context, PlainDate value, Value target = {}, Span span = {})
    -> Result<Completion, Diagnostic> {
    auto proto = context.intrinsics().plain_date_prototype;
    if (!target.is_Undefined()) {
        auto selected = rstd_try(prototype_from_constructor(
            context, target, PrototypeIntrinsic::TemporalPlainDate, span));
        if (selected.abrupt())
            return Ok(rstd::move(selected));
        proto = selected.value()->as_Object().id;
    }
    return normal(context.heap().make_plain_date(value, proto).unwrap().value());
}

inline auto property(PlainDate value, Fn fn) -> Result<Completion, Diagnostic> {
    auto p = value.fields();
    switch (fn) {
    case Fn::PlainDateCalendarId:
        return normal(Value::String(text(liintl::calendar_name(value.calendar))));
    case Fn::PlainDateEra:
        return normal(p.era.is_empty() ? Value{} : Value::String(text(p.era)));
    case Fn::PlainDateEraYear:
        return normal(p.era.is_empty() ? Value{} : Value::Number(p.era_year));
    case Fn::PlainDateYear:
        return normal(Value::Number(p.year));
    case Fn::PlainDateMonth:
        return normal(Value::Number(p.month));
    case Fn::PlainDateMonthCode: {
        date::DateText output;
        output.character('M');
        output.digits(p.code.number, 2);
        if (p.code.leap)
            output.character('L');
        return normal(Value::String(output.finish()));
    }
    case Fn::PlainDateDay:
        return normal(Value::Number(p.day));
    case Fn::PlainDateDayOfWeek:
        return normal(Value::Number(value.weekday()));
    case Fn::PlainDateDayOfYear:
        return normal(Value::Number(p.day_of_year));
    case Fn::PlainDateWeekOfYear:
        return normal(value.calendar == CalendarId::Iso ? Value::Number(value.week_number())
                                                        : Value{});
    case Fn::PlainDateYearOfWeek:
        return normal(value.calendar == CalendarId::Iso ? Value::Number(value.week_year())
                                                        : Value{});
    case Fn::PlainDateDaysInWeek:
        return normal(Value::Number(7));
    case Fn::PlainDateDaysInMonth:
        return normal(Value::Number(p.days_in_month));
    case Fn::PlainDateDaysInYear:
        return normal(Value::Number(p.days_in_year));
    case Fn::PlainDateMonthsInYear:
        return normal(Value::Number(p.months_in_year));
    case Fn::PlainDateInLeapYear:
        return normal(Value::Boolean(p.leap_year));
    default:
        return normal(Value{});
    }
}

template <class Context> void properties(Context &context, ObjectId proto, Fn base) {
    auto &heap = context.heap();
    constexpr ref<str> names[] = {
        "calendarId"_str,  "era"_str,        "eraYear"_str,      "year"_str,
        "month"_str,       "monthCode"_str,  "day"_str,          "dayOfWeek"_str,
        "dayOfYear"_str,   "weekOfYear"_str, "yearOfWeek"_str,   "daysInWeek"_str,
        "daysInMonth"_str, "daysInYear"_str, "monthsInYear"_str, "inLeapYear"_str};
    unsigned i = 0;
    for (auto name : names) {
        auto label = rstd::format("get {}", name);
        auto get = context.make_function(static_cast<Fn>(unsigned(base) + i++), label.as_str(), 0);
        (void)heap.define_accessor_property(proto, {text(name), get.value(), Value{}, false, true})
            .unwrap();
    }
}
enum class CalendarDisplay { Auto, Always, Critical, Never };
inline void append_calendar(date::DateText &output, CalendarId id, CalendarDisplay display) {
    if (display == CalendarDisplay::Never ||
        (display == CalendarDisplay::Auto && id == CalendarId::Iso))
        return;
    output.append(display == CalendarDisplay::Critical ? "[!u-ca=" : "[u-ca=");
    for (auto byte : liintl::calendar_name(id).bytes())
        output.character(char(byte.to_primitive()));
    output.character(']');
}

template <class Context>
auto calendar_name(Context &context, Value first, CalendarDisplay &suffix, Span span)
    -> Result<Completion, Diagnostic> {
    if (!first.is_Undefined()) {
        if (!first.is_Object())
            return Ok(context.type_error("expected date options"_str));
        auto field = rstd_try(context.get(first, text("calendarName"_str), span));
        if (field.abrupt())
            return Ok(rstd::move(field));
        if (!field.value()->is_Undefined()) {
            auto name = rstd_try(coercion::to_string(context, *field.value(), span));
            if (name.abrupt())
                return Ok(rstd::move(name));
            auto &mode = name.value()->as_String().value;
            if (mode == text("critical"_str))
                suffix = CalendarDisplay::Critical;
            else if (mode == text("always"_str))
                suffix = CalendarDisplay::Always;
            else if (mode == text("never"_str))
                suffix = CalendarDisplay::Never;
            else if (mode != text("auto"_str))
                return Ok(context.range_error("invalid calendar display"_str));
        }
    }
    return normal(Value{});
}
template <class Context>
auto invoke(Context &context, Fn fn, Value receiver, slice<Value> args, Value target, Span span)
    -> Result<Completion, Diagnostic> {
    auto first = argument(args, 0);
    auto second_arg = argument(args, 1);
    if (fn == Fn::TemporalPlainDate) {
        if (target.is_Undefined())
            return Ok(context.type_error("Temporal.PlainDate requires new"_str));
        double parts[3];
        for (unsigned i = 0; i < 3; ++i) {
            auto read = rstd_try(fields::integer(context, argument(args, i), parts[i], span));
            if (read.abrupt())
                return Ok(rstd::move(read));
        }
        CalendarId id = CalendarId::Iso;
        auto cal = argument(args, 3);
        if (!cal.is_Undefined()) {
            auto check = rstd_try(fields::calendar(context, cal, true, id));
            if (check.abrupt())
                return Ok(rstd::move(check));
        }
        auto value = PlainDate::from_fields(parts[0], parts[1], parts[2], false);
        if (!value)
            return Ok(context.range_error("invalid ISO date"_str));
        value->calendar = id;
        return create(context, *value, target, span);
    }
    if (fn == Fn::PlainDateFrom || fn == Fn::PlainDateCompare) {
        PlainDate left, right;
        auto a = rstd_try(fields::read_date(
            context, first, fn == Fn::PlainDateFrom ? second_arg : Value{}, left, span));
        if (a.abrupt())
            return Ok(rstd::move(a));
        if (fn == Fn::PlainDateFrom)
            return create(context, left);
        auto b = rstd_try(fields::read_date(context, second_arg, Value{}, right, span));
        if (b.abrupt())
            return Ok(rstd::move(b));
        return normal(Value::Number(left.days == right.days ? 0 : left.days < right.days ? -1 : 1));
    }
    auto value = context.heap().plain_date_value(receiver);
    if (!value)
        return Ok(context.type_error("incompatible Temporal.PlainDate receiver"_str));
    if (fn >= Fn::PlainDateCalendarId && fn <= Fn::PlainDateInLeapYear)
        return property(*value, fn);
    switch (fn) {
    case Fn::PlainDateWith: {
        auto result = rstd_try(
            fields::read_date(context, first, second_arg, *value, span, fields::Use::With));
        if (result.abrupt())
            return Ok(rstd::move(result));
        return create(context, *value);
    }
    case Fn::PlainDateWithCalendar: {
        auto cal = rstd_try(fields::calendar(context, first, false, value->calendar));
        if (cal.abrupt())
            return Ok(rstd::move(cal));
        return create(context, *value);
    }
    case Fn::PlainDateUntil:
    case Fn::PlainDateSince: {
        PlainDate other;
        auto read = rstd_try(fields::read_date(context, first, Value{}, other, span));
        if (read.abrupt())
            return Ok(rstd::move(read));
        if (other.calendar != value->calendar)
            return Ok(context.range_error("incompatible calendars"_str));
        Precision precision;
        bool since = fn == Fn::PlainDateSince;
        auto opts = rstd_try(read_options(
            context, second_arg, Operation::DateDifference,
            since ? other.days > value->days : other.days < value->days, precision, span));
        if (opts.abrupt())
            return Ok(rstd::move(opts));
        DateSpan range{*value, other};
        auto result = range.rounded(precision.largest, precision.smallest,
                                    precision.calendar_increment, precision.mode);
        if (!result)
            return Ok(context.range_error("calendar rounding outside supported range"_str));
        if (since)
            result->negate();
        return duration::create(context, *result, Value{}, span);
    }
    case Fn::PlainDateEquals: {
        PlainDate other;
        auto read = rstd_try(fields::read_date(context, first, Value{}, other, span));
        if (read.abrupt())
            return Ok(rstd::move(read));
        return normal(
            Value::Boolean(value->days == other.days && value->calendar == other.calendar));
    }
    case Fn::PlainDateAdd:
    case Fn::PlainDateSubtract: {
        Duration delta;
        auto read = rstd_try(duration::convert(context, first, delta, false, span));
        if (read.abrupt())
            return Ok(rstd::move(read));
        bool constrain = true;
        auto opt = rstd_try(fields::overflow(context, second_arg, constrain, span));
        if (opt.abrupt())
            return Ok(rstd::move(opt));
        auto result = add_date(*value, delta, fn == Fn::PlainDateAdd ? 1 : -1, constrain);
        if (!result)
            return Ok(context.range_error("date outside supported range"_str));
        return create(context, *result);
    }
    case Fn::PlainDateToLocaleString:
        return intl_date::to_locale_string(context, receiver, args, intl_date::Kind::Date, span);
    case Fn::PlainDateToJSON:
    case Fn::PlainDateToString: {
        date::DateText output;
        date::append_iso_date(output, value->parts());
        CalendarDisplay suffix{};
        if (fn == Fn::PlainDateToString) {
            auto name = rstd_try(calendar_name(context, first, suffix, span));
            if (name.abrupt())
                return Ok(rstd::move(name));
        }
        append_calendar(output, value->calendar, suffix);
        return normal(Value::String(output.finish()));
    }
    default:
        return Ok(
            context.type_error("cannot convert Temporal.PlainDate to a primitive number"_str));
    }
}

template <class Context> void initialize(Context &context, ObjectId ns) {
    auto &heap = context.heap();
    auto ctor = context.make_function(Fn::TemporalPlainDate, "PlainDate"_str, 3);
    auto id = ctor.value().as_Object().id;
    auto proto = context.intrinsics().plain_date_prototype;
    data(heap, ns, "PlainDate"_str, ctor.value());
    (void)heap
        .define_data_property(id,
                              {text("prototype"_str), Value::Object(proto), false, false, false})
        .unwrap();
    data(heap, proto, "constructor"_str, ctor.value());
    (void)heap
        .define_data_property(proto,
                              {context.symbols().well_known(WellKnownSymbol::ToStringTag),
                               Value::String(text("Temporal.PlainDate"_str)), false, false, true})
        .unwrap();
    method(context, id, Fn::PlainDateCompare, "compare"_str, 2);
    method(context, id, Fn::PlainDateFrom, "from"_str, 1);
    properties(context, proto, Fn::PlainDateCalendarId);
    method(context, proto, Fn::PlainDateWith, "with"_str, 1);
    method(context, proto, Fn::PlainDateWithCalendar, "withCalendar"_str, 1);
    method(context, proto, Fn::PlainDateAdd, "add"_str, 1);
    method(context, proto, Fn::PlainDateSubtract, "subtract"_str, 1);
    method(context, proto, Fn::PlainDateUntil, "until"_str, 1);
    method(context, proto, Fn::PlainDateSince, "since"_str, 1);
    method(context, proto, Fn::PlainDateEquals, "equals"_str, 1);
    method(context, proto, Fn::PlainDateToString, "toString"_str, 0);
    method(context, proto, Fn::PlainDateToJSON, "toJSON"_str, 0);
    method(context, proto, Fn::PlainDateToLocaleString, "toLocaleString"_str, 0);
    method(context, proto, Fn::PlainDateValueOf, "valueOf"_str, 0);
}
} // namespace vecjs::builtins::temporal::plain_date
