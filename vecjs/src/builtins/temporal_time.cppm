module;
#include <rstd/macro.hpp>
export module vecjs:builtins.temporal_time;
import :builtins.temporal_duration;
import :builtins.temporal_fields;
import :builtins.temporal_date;
import :builtins.common;
import :builtins.intl_date;
import :core.temporal_calendar;
import :core.date;
import rstd;
using namespace rstd::prelude;
using namespace rstd::literals;

export namespace vecjs::builtins::temporal::plain_time {
using namespace vecjs::temporal;

template <class Context>
auto create(Context &context, PlainDateTime value, bool dated, Value target = {}, Span span = {})
    -> Result<Completion, Diagnostic> {
    if (dated && !value.valid())
        return Ok(context.range_error("invalid date-time"_str));
    auto proto = dated ? context.intrinsics().plain_date_time_prototype
                       : context.intrinsics().plain_time_prototype;
    if (!target.is_Undefined()) {
        auto selected =
            rstd_try(prototype_from_constructor(context, target,
                                                dated ? PrototypeIntrinsic::TemporalPlainDateTime
                                                      : PrototypeIntrinsic::TemporalPlainTime,
                                                span));
        if (selected.abrupt())
            return Ok(rstd::move(selected));
        proto = selected.value()->as_Object().id;
    }
    if (dated)
        return normal(context.heap().make_plain_date_time(value, proto).unwrap().value());
    return normal(context.heap().make_plain_time(value.time, proto).unwrap().value());
}

template <class Context>
auto read(Context &context, Value input, Value options, PlainDateTime &out, bool dated, Span span,
          fields::Use use = fields::Use::From) -> Result<Completion, Diagnostic> {
    fields::Prepared result{out, None()};
    auto read =
        rstd_try(fields::prepare(context, input, options, result, span,
                                 dated ? fields::Target::DateTime : fields::Target::Time, use));
    if (read.abrupt())
        return Ok(rstd::move(read));
    if (dated && !result.local.valid())
        return Ok(context.range_error("invalid date-time"_str));
    out.time = result.local.time;
    if (dated)
        out.date = result.local.date;
    return normal(Value{});
}

template <class Context>
auto construct(Context &context, bool dated, slice<Value> args, Value target, Span span)
    -> Result<Completion, Diagnostic> {
    if (target.is_Undefined())
        return Ok(context.type_error("Temporal constructor requires new"_str));
    double date[3]{}, time[6]{};
    unsigned start = dated ? 3 : 0;
    for (unsigned i = 0; i < start + 6; ++i) {
        auto v = argument(args, i);
        if (i >= start && v.is_Undefined())
            continue;
        auto n = rstd_try(fields::integer(context, v, i < start ? date[i] : time[i - start], span));
        if (n.abrupt())
            return Ok(rstd::move(n));
    }
    PlainDateTime value;
    if (dated) {
        CalendarId id = CalendarId::Iso;
        auto cal = argument(args, 9);
        if (!cal.is_Undefined()) {
            auto check = rstd_try(fields::calendar(context, cal, true, id));
            if (check.abrupt())
                return Ok(rstd::move(check));
        }
        auto day = PlainDate::from_fields(date[0], date[1], date[2], false);
        if (!day)
            return Ok(context.range_error("invalid ISO date"_str));
        value.date = *day;
        value.date.calendar = id;
    }
    auto clock = PlainTime::from_fields(time, false);
    if (!clock)
        return Ok(context.range_error("invalid time"_str));
    value.time = *clock;
    return create(context, value, dated, target, span);
}

template <class Context>
auto invoke(Context &context, Fn fn, Value receiver, slice<Value> args, Value target, Span span)
    -> Result<Completion, Diagnostic> {
    auto first = argument(args, 0), options = argument(args, 1);
    bool dated = fn >= Fn::TemporalPlainDateTime;
    PlainDateTime value, other;
    if (fn == Fn::TemporalPlainDateTime || fn == Fn::TemporalPlainTime)
        return construct(context, dated, args, target, span);
    bool from = fn == Fn::PlainDateTimeFrom || fn == Fn::PlainTimeFrom;
    if (from || fn == Fn::PlainDateTimeCompare || fn == Fn::PlainTimeCompare) {
        auto a = rstd_try(read(context, first, from ? options : Value{}, value, dated, span));
        if (a.abrupt())
            return Ok(rstd::move(a));
        if (from)
            return create(context, value, dated);
        auto b = rstd_try(read(context, options, Value{}, other, dated, span));
        if (b.abrupt())
            return Ok(rstd::move(b));
        return normal(Value::Number(value.compare(other)));
    }
    if (fn == Fn::PlainDateToPlainDateTime) {
        auto date = context.heap().plain_date_value(receiver);
        if (!date)
            return Ok(context.type_error("incompatible Temporal.PlainDate receiver"_str));
        value.date = *date;
    } else if (dated) {
        auto data = context.heap().plain_date_time_value(receiver);
        if (!data)
            return Ok(context.type_error("incompatible Temporal.PlainDateTime receiver"_str));
        value = *data;
    } else {
        auto data = context.heap().plain_time_value(receiver);
        if (!data)
            return Ok(context.type_error("incompatible Temporal.PlainTime receiver"_str));
        value.time = *data;
    }
    if (fn >= Fn::PlainDateTimeCalendarId && fn <= Fn::PlainDateTimeInLeapYear)
        return plain_date::property(
            value.date, static_cast<Fn>(unsigned(Fn::PlainDateCalendarId) + unsigned(fn) -
                                        unsigned(Fn::PlainDateTimeCalendarId)));
    auto hour_fn = dated ? Fn::PlainDateTimeHour : Fn::PlainTimeHour;
    if (fn >= hour_fn && unsigned(fn) - unsigned(hour_fn) < 6)
        return normal(Value::Number(value.time.component(unsigned(fn) - unsigned(hour_fn))));
    switch (fn) {
    case Fn::PlainDateTimeToPlainTime:
        return create(context, value, false);
    case Fn::PlainDateTimeToPlainDate:
        return plain_date::create(context, value.date);
    case Fn::PlainDateToPlainDateTime:
    case Fn::PlainDateTimeWithPlainTime: {
        value.time = {};
        if (!first.is_Undefined()) {
            auto check = rstd_try(read(context, first, Value{}, value, false, span));
            if (check.abrupt())
                return Ok(rstd::move(check));
        }
        return create(context, value, true);
    }
    case Fn::PlainDateTimeWithCalendar: {
        auto cal = rstd_try(fields::calendar(context, first, false, value.date.calendar));
        if (cal.abrupt())
            return Ok(rstd::move(cal));
        return create(context, value, true);
    }
    case Fn::PlainDateTimeWith:
    case Fn::PlainTimeWith: {
        auto check = rstd_try(read(context, first, options, value, dated, span, fields::Use::With));
        if (check.abrupt())
            return Ok(rstd::move(check));
        return create(context, value, dated);
    }
    case Fn::PlainDateTimeEquals:
    case Fn::PlainTimeEquals:
    case Fn::PlainDateTimeUntil:
    case Fn::PlainTimeUntil:
    case Fn::PlainDateTimeSince:
    case Fn::PlainTimeSince: {
        auto check = rstd_try(read(context, first, Value{}, other, dated, span));
        if (check.abrupt())
            return Ok(rstd::move(check));
        auto order = value.compare(other);
        if (fn == Fn::PlainDateTimeEquals || fn == Fn::PlainTimeEquals)
            return normal(Value::Boolean(order == 0 && value.date.calendar == other.date.calendar));
        if (value.date.calendar != other.date.calendar)
            return Ok(context.range_error("incompatible calendars"_str));
        bool since = fn == Fn::PlainDateTimeSince || fn == Fn::PlainTimeSince;
        Precision precision;
        auto opts = rstd_try(read_options(
            context, options, dated ? Operation::DateTimeDifference : Operation::TimeDifference,
            since ? order < 0 : order > 0, precision, span));
        if (opts.abrupt())
            return Ok(rstd::move(opts));
        auto range = DateSpan::between(value, other);
        auto result = range.rounded(precision.largest, precision.smallest,
                                    precision.smallest <= 3 ? precision.calendar_increment
                                                            : precision.increment,
                                    precision.mode);
        if (!result)
            return Ok(context.range_error("date-time rounding outside supported range"_str));
        if (since)
            result->negate();
        return duration::create(context, *result, Value{}, span);
    }
    case Fn::PlainTimeAdd:
    case Fn::PlainDateTimeAdd:
    case Fn::PlainTimeSubtract:
    case Fn::PlainDateTimeSubtract: {
        Duration delta;
        auto converted = rstd_try(duration::convert(context, first, delta, false, span));
        if (converted.abrupt())
            return Ok(rstd::move(converted));
        bool constrain = true;
        if (dated) {
            auto opt = rstd_try(fields::overflow(context, options, constrain, span));
            if (opt.abrupt())
                return Ok(rstd::move(opt));
        }
        bool add = fn == Fn::PlainTimeAdd || fn == Fn::PlainDateTimeAdd;
        auto result = add_time(value, delta, add ? 1 : -1, dated, constrain);
        if (!result)
            return Ok(context.range_error("date-time outside supported range"_str));
        return create(context, *result, dated);
    }
    case Fn::PlainTimeToLocaleString:
        return intl_date::to_locale_string(context, receiver, args, intl_date::Kind::Time, span);
    case Fn::PlainDateTimeToLocaleString:
        return intl_date::to_locale_string(context, receiver, args, intl_date::Kind::DateTime,
                                           span);
    case Fn::PlainDateTimeRound:
    case Fn::PlainTimeRound:
    case Fn::PlainDateTimeToString:
    case Fn::PlainTimeToString:
    case Fn::PlainTimeToJSON:
    case Fn::PlainDateTimeToJSON: {
        bool round = fn == Fn::PlainDateTimeRound || fn == Fn::PlainTimeRound;
        Precision precision;
        plain_date::CalendarDisplay suffix{};
        if (fn == Fn::PlainDateTimeToString) {
            auto cal = rstd_try(plain_date::calendar_name(context, first, suffix, span));
            if (cal.abrupt())
                return Ok(rstd::move(cal));
        }
        if (round || fn == Fn::PlainDateTimeToString || fn == Fn::PlainTimeToString) {
            auto op = round ? (dated ? Operation::RoundDateTime : Operation::RoundTime)
                            : (dated ? Operation::FormatDateTime : Operation::FormatTime);
            auto opts = rstd_try(read_options(context, first, op, false, precision, span));
            if (opts.abrupt())
                return Ok(rstd::move(opts));
            auto result = value.rounded(precision.increment, precision.mode, dated);
            if (!result)
                return Ok(context.range_error("date-time outside supported range"_str));
            value = *result;
        }
        if (round)
            return create(context, value, dated);
        date::DateText output;
        if (dated) {
            date::append_iso_date(output, value.date.parts());
            output.character('T');
        }
        date::append_iso_time(output, unsigned(value.time.component(0)),
                              unsigned(value.time.component(1)), unsigned(value.time.component(2)),
                              precision.digits != -2);
        append_fraction(output, unsigned(value.time.ns % second), precision.digits);
        if (dated)
            plain_date::append_calendar(output, value.date.calendar, suffix);
        return normal(Value::String(output.finish()));
    }
    default:
        return Ok(context.type_error("cannot convert temporal value to a primitive number"_str));
    }
}
template <class Context> void initialize(Context &context, ObjectId ns) {
    auto &heap = context.heap();
    method(context, context.intrinsics().plain_date_prototype, Fn::PlainDateToPlainDateTime,
           "toPlainDateTime"_str, 0);
    for (unsigned kind = 0; kind < 2; ++kind) {
        bool dated = kind != 0;
        auto name = dated ? "PlainDateTime"_str : "PlainTime"_str;
        auto ctor = context.make_function(dated ? Fn::TemporalPlainDateTime : Fn::TemporalPlainTime,
                                          name, dated ? 3 : 0);
        auto id = ctor.value().as_Object().id;
        auto proto = dated ? context.intrinsics().plain_date_time_prototype
                           : context.intrinsics().plain_time_prototype;
        data(heap, ns, name, ctor.value());
        (void)heap
            .define_data_property(
                id, {text("prototype"_str), Value::Object(proto), false, false, false})
            .unwrap();
        data(heap, proto, "constructor"_str, ctor.value());
        (void)heap
            .define_data_property(proto,
                                  {context.symbols().well_known(WellKnownSymbol::ToStringTag),
                                   Value::String(text(dated ? "Temporal.PlainDateTime"_str
                                                            : "Temporal.PlainTime"_str)),
                                   false, false, true})
            .unwrap();
        method(context, id, dated ? Fn::PlainDateTimeCompare : Fn::PlainTimeCompare, "compare"_str,
               2);
        method(context, id, dated ? Fn::PlainDateTimeFrom : Fn::PlainTimeFrom, "from"_str, 1);
        constexpr ref<str> names[] = {"hour"_str,        "minute"_str,      "second"_str,
                                      "millisecond"_str, "microsecond"_str, "nanosecond"_str};
        auto base = dated ? Fn::PlainDateTimeHour : Fn::PlainTimeHour;
        for (unsigned i = 0; i < 6; ++i) {
            auto label = rstd::format("get {}", names[i]);
            auto get =
                context.make_function(static_cast<Fn>(unsigned(base) + i), label.as_str(), 0);
            (void)heap
                .define_accessor_property(proto,
                                          {text(names[i]), get.value(), Value{}, false, true})
                .unwrap();
        }
        if (dated) {
            plain_date::properties(context, proto, Fn::PlainDateTimeCalendarId);
            method(context, proto, Fn::PlainDateTimeWithCalendar, "withCalendar"_str, 1);
            method(context, proto, Fn::PlainDateTimeWithPlainTime, "withPlainTime"_str, 0);
            method(context, proto, Fn::PlainDateTimeToPlainTime, "toPlainTime"_str, 0);
            method(context, proto, Fn::PlainDateTimeToPlainDate, "toPlainDate"_str, 0);
        }
        method(context, proto, dated ? Fn::PlainDateTimeWith : Fn::PlainTimeWith, "with"_str, 1);
        method(context, proto, dated ? Fn::PlainDateTimeAdd : Fn::PlainTimeAdd, "add"_str, 1);
        method(context, proto, dated ? Fn::PlainDateTimeSubtract : Fn::PlainTimeSubtract,
               "subtract"_str, 1);
        method(context, proto, dated ? Fn::PlainDateTimeUntil : Fn::PlainTimeUntil, "until"_str, 1);
        method(context, proto, dated ? Fn::PlainDateTimeSince : Fn::PlainTimeSince, "since"_str, 1);
        method(context, proto, dated ? Fn::PlainDateTimeEquals : Fn::PlainTimeEquals, "equals"_str,
               1);
        method(context, proto, dated ? Fn::PlainDateTimeRound : Fn::PlainTimeRound, "round"_str, 1);
        method(context, proto, dated ? Fn::PlainDateTimeToString : Fn::PlainTimeToString,
               "toString"_str, 0);
        method(context, proto, dated ? Fn::PlainDateTimeToJSON : Fn::PlainTimeToJSON, "toJSON"_str,
               0);
        method(context, proto,
               dated ? Fn::PlainDateTimeToLocaleString : Fn::PlainTimeToLocaleString,
               "toLocaleString"_str, 0);
        method(context, proto, dated ? Fn::PlainDateTimeValueOf : Fn::PlainTimeValueOf,
               "valueOf"_str, 0);
    }
}
} // namespace vecjs::builtins::temporal::plain_time
