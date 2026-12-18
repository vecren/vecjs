module;
#include <rstd/macro.hpp>
export module vecjs:builtins.temporal_zoned;
import :builtins.temporal_duration;
import :builtins.temporal_fields;
import :builtins.temporal_date;
import :builtins.temporal_time;
import :builtins.common;
import :builtins.intl_date;
import :core.temporal_iso;
import :core.temporal_calendar;
import :core.date;
import rstd;
using namespace rstd::prelude;
using namespace rstd::literals;

export namespace vecjs::builtins::temporal::zoned {
using namespace vecjs::temporal;

template <class Context>
auto create(Context &context, ZonedDateTime value, Value target = {}, Span span = {})
    -> Result<Completion, Diagnostic> {
    auto proto = context.intrinsics().zoned_date_time_prototype;
    if (!target.is_Undefined()) {
        auto selected = rstd_try(prototype_from_constructor(
            context, target, PrototypeIntrinsic::TemporalZonedDateTime, span));
        if (selected.abrupt())
            return Ok(rstd::move(selected));
        proto = selected.value()->as_Object().id;
    }
    return normal(context.heap().make_zoned_date_time(value, proto).unwrap().value());
}

template <class Context>
auto from_local(Context &context, PlainDateTime local, TimeZone zone,
                Disambiguation choice = Disambiguation::Compatible, bool start_of_day = false)
    -> Result<Completion, Diagnostic> {
    auto result = ZonedDateTime::from_local(local, zone, choice, start_of_day);
    if (!result)
        return Ok(context.range_error("instant outside supported range"_str));
    return create(context, *result);
}

inline auto current_instant() -> Option<Instant> {
    auto now = rstd::time::SystemTime::now().as_unix_time();
    auto seconds = now.seconds.to_primitive();
    return Instant::from_parts(seconds / 86400,
                               seconds % 86400 * second + now.nanoseconds.to_primitive());
}

template <class Context>
auto now(Context &context, Fn fn, Value first) -> Result<Completion, Diagnostic> {
    if (fn == Fn::NowTimeZoneId)
        return normal(Value::String(text("UTC"_str)));
    TimeZone zone;
    if (!first.is_Undefined()) {
        auto read = rstd_try(fields::time_zone(context, first, zone));
        if (read.abrupt())
            return Ok(rstd::move(read));
    }
    auto value = current_instant();
    if (!value)
        return Ok(context.range_error("system time outside supported range"_str));
    ZonedDateTime result{*value, zone};
    if (fn == Fn::NowZonedDateTimeISO)
        return create(context, result);
    auto local = result.local();
    if (fn == Fn::NowPlainDateISO)
        return plain_date::create(context, local.date);
    return plain_time::create(context, local, fn == Fn::NowPlainDateTimeISO);
}

template <class Context>
auto convert(Context &context, Fn fn, Value receiver, Value first, Value options, Span span)
    -> Result<Completion, Diagnostic> {
    TimeZone zone;
    if (fn == Fn::InstantToZonedDateTimeISO) {
        auto instant = context.heap().instant_value(receiver);
        if (!instant)
            return Ok(context.type_error("incompatible Temporal.Instant receiver"_str));
        auto read = rstd_try(fields::time_zone(context, first, zone));
        if (read.abrupt())
            return Ok(rstd::move(read));
        return create(context, ZonedDateTime{*instant, zone});
    }
    if (fn == Fn::PlainDateTimeToZonedDateTime) {
        auto local = context.heap().plain_date_time_value(receiver);
        if (!local)
            return Ok(context.type_error("incompatible Temporal.PlainDateTime receiver"_str));
        auto read = rstd_try(fields::time_zone(context, first, zone));
        if (read.abrupt())
            return Ok(rstd::move(read));
        Disambiguation choice = Disambiguation::Compatible;
        auto dis = rstd_try(fields::disambiguation(context, options, choice, span));
        if (dis.abrupt())
            return Ok(rstd::move(dis));
        return from_local(context, *local, zone, choice);
    }
    auto date = context.heap().plain_date_value(receiver);
    if (!date)
        return Ok(context.type_error("incompatible Temporal.PlainDate receiver"_str));
    PlainDateTime local{*date, {}};
    if (first.is_Object()) {
        auto field = rstd_try(context.get(first, text("timeZone"_str), span));
        if (field.abrupt())
            return Ok(rstd::move(field));
        if (!field.value()->is_Undefined()) {
            auto read = rstd_try(fields::time_zone(context, *field.value(), zone));
            if (read.abrupt())
                return Ok(rstd::move(read));
            auto time = rstd_try(context.get(first, text("plainTime"_str), span));
            if (time.abrupt())
                return Ok(rstd::move(time));
            if (!time.value()->is_Undefined()) {
                auto parsed =
                    rstd_try(plain_time::read(context, *time.value(), Value{}, local, false, span));
                if (parsed.abrupt())
                    return Ok(rstd::move(parsed));
            }
            return from_local(context, local, zone, Disambiguation::Compatible,
                              time.value()->is_Undefined());
        }
    }
    auto read = rstd_try(fields::time_zone(context, first, zone));
    if (read.abrupt())
        return Ok(rstd::move(read));
    return from_local(context, local, zone, Disambiguation::Compatible, true);
}

template <class Context>
auto transition(Context &context, ZonedDateTime value, Value input, Span span)
    -> Result<Completion, Diagnostic> {
    if (!input.is_String() && !input.is_Object())
        return Ok(context.type_error("invalid transition options"_str));
    auto field = rstd_try(input.is_String() ? normal(input)
                                            : context.get(input, text("direction"_str), span));
    if (field.abrupt())
        return Ok(rstd::move(field));
    auto name = rstd_try(coercion::to_string(context, *field.value(), span));
    if (name.abrupt())
        return Ok(rstd::move(name));
    auto &direction = name.value()->as_String().value;
    if (direction != text("previous"_str) && direction != text("next"_str))
        return Ok(context.range_error("invalid transition direction"_str));
    if (!value.zone.name)
        return normal(Value::Null());
    auto seconds = date::floor_div(value.instant.milliseconds(), 1000);
    auto event =
        direction == text("next"_str)
            ? value.zone.name->next_transition(seconds)
            : value.zone.name->previous_transition(seconds + (value.instant.fraction() != 0));
    if (!event)
        return normal(Value::Null());
    auto instant = Instant::from_parts(*event / 86400, *event % 86400 * second);
    if (!instant)
        return normal(Value::Null());
    return create(context, {*instant, value.zone, value.calendar});
}

template <class Context>
auto format_zoned(Context &context, ZonedDateTime value, Value options, Span span)
    -> Result<Completion, Diagnostic> {
    Precision precision;
    plain_date::CalendarDisplay suffix{};
    auto calendar = rstd_try(plain_date::calendar_name(context, options, suffix, span));
    if (calendar.abrupt())
        return Ok(rstd::move(calendar));
    auto opts =
        rstd_try(read_options(context, options, Operation::FormatZoned, false, precision, span));
    if (opts.abrupt())
        return Ok(rstd::move(opts));
    auto instant = value.instant.rounded(precision.increment, precision.mode);
    date::DateText output;
    auto offset = value.zone.offset_at(instant);
    date::append_iso(output, instant.local_parts(offset), precision.digits != -2);
    append_fraction(output, instant.fraction(), precision.digits);
    if (precision.show_offset)
        append_offset(output, minute_offset(offset));
    if (precision.show_zone) {
        output.append(precision.critical_zone ? "[!" : "[");
        append_zone(output, value.zone);
        output.character(']');
    }
    plain_date::append_calendar(output, value.calendar, suffix);
    return normal(Value::String(output.finish()));
}

template <class Context>
auto difference(Context &context, ZonedDateTime start, ZonedDateTime end, bool since, Value options,
                Span span) -> Result<Completion, Diagnostic> {
    if (start.calendar != end.calendar)
        return Ok(context.range_error("incompatible calendars"_str));
    auto order = start.instant.compare(end.instant);
    Precision precision;
    auto opts = rstd_try(read_options(context, options, Operation::ZonedDifference,
                                      since ? order < 0 : order > 0, precision, span));
    if (opts.abrupt())
        return Ok(rstd::move(opts));
    Duration result;
    if (precision.largest >= 4) {
        auto delta = end.instant.nanoseconds().subtract(start.instant.nanoseconds());
        result.balance(rounded_total(delta, precision.increment, precision.mode),
                       precision.largest);
    } else {
        if (start.zone != end.zone)
            return Ok(context.range_error("calendar difference requires matching time zones"_str));
        auto range = DateSpan::between(start, end);
        if (!range)
            return Ok(context.range_error("date-time outside supported range"_str));
        auto rounded = range->rounded(precision.largest, precision.smallest,
                                      precision.smallest <= 3 ? precision.calendar_increment
                                                              : precision.increment,
                                      precision.mode);
        if (!rounded)
            return Ok(context.range_error("calendar rounding outside supported range"_str));
        result = *rounded;
    }
    if (since)
        result.negate();
    return duration::create(context, result, Value{}, span);
}

template <class Context>
auto invoke(Context &context, Fn fn, Value receiver, slice<Value> args, Value target, Span span)
    -> Result<Completion, Diagnostic> {
    auto first = argument(args, 0), options = argument(args, 1);
    if (fn >= Fn::NowPlainDateISO)
        return now(context, fn, first);
    if (fn >= Fn::InstantToZonedDateTimeISO)
        return convert(context, fn, receiver, first, options, span);
    if (fn == Fn::TemporalZonedDateTime) {
        if (target.is_Undefined())
            return Ok(context.type_error("Temporal.ZonedDateTime requires new"_str));
        auto ns = rstd_try(coercion::to_bigint(context, first, span));
        if (ns.abrupt())
            return Ok(rstd::move(ns));
        auto instant = Instant::from_nanoseconds(ns.value()->as_BigInt().value);
        if (!instant)
            return Ok(context.range_error("invalid epoch nanoseconds"_str));
        TimeZone zone;
        auto read = rstd_try(fields::time_zone(context, options, zone, true));
        if (read.abrupt())
            return Ok(rstd::move(read));
        CalendarId id = CalendarId::Iso;
        auto calendar = argument(args, 2);
        if (!calendar.is_Undefined()) {
            auto check = rstd_try(fields::calendar(context, calendar, true, id));
            if (check.abrupt())
                return Ok(rstd::move(check));
        }
        return create(context, {*instant, zone, id}, target, span);
    }
    auto parse = [&](Value input, Value opts, fields::Prepared &out) {
        return fields::prepare(context, input, opts, out, span, fields::Target::Zoned,
                               fields::Use::From);
    };
    if (fn == Fn::ZonedDateTimeFrom || fn == Fn::ZonedDateTimeCompare) {
        fields::Prepared left, right;
        auto a = rstd_try(parse(first, fn == Fn::ZonedDateTimeFrom ? options : Value{}, left));
        if (a.abrupt())
            return Ok(rstd::move(a));
        if (fn == Fn::ZonedDateTimeFrom)
            return create(context, *left.zoned);
        auto b = rstd_try(parse(options, Value{}, right));
        if (b.abrupt())
            return Ok(rstd::move(b));
        return normal(Value::Number(left.zoned->instant.compare(right.zoned->instant)));
    }
    auto value = context.heap().zoned_date_time_value(receiver);
    if (!value)
        return Ok(context.type_error("incompatible Temporal.ZonedDateTime receiver"_str));
    auto local = value->local();
    auto zone = value->zone;
    if (fn >= Fn::ZonedDateTimeCalendarId && fn <= Fn::ZonedDateTimeInLeapYear)
        return plain_date::property(
            local.date, static_cast<Fn>(unsigned(Fn::PlainDateCalendarId) + unsigned(fn) -
                                        unsigned(Fn::ZonedDateTimeCalendarId)));
    if (fn >= Fn::ZonedDateTimeHour && fn <= Fn::ZonedDateTimeNanosecond)
        return normal(
            Value::Number(local.time.component(unsigned(fn) - unsigned(Fn::ZonedDateTimeHour))));
    switch (fn) {
    case Fn::ZonedDateTimeEpochMilliseconds:
        return normal(Value::Number(value->instant.milliseconds()));
    case Fn::ZonedDateTimeEpochNanoseconds:
        return normal(Value::BigInt(value->instant.nanoseconds()));
    case Fn::ZonedDateTimeHoursInDay: {
        auto bounds = day_bounds(local.date, zone);
        if (!bounds)
            return Ok(context.range_error("day boundary outside supported range"_str));
        return normal(Value::Number(double(bounds->length()) / hour));
    }
    case Fn::ZonedDateTimeOffsetNanoseconds:
        return normal(Value::Number(value->offset()));
    case Fn::ZonedDateTimeOffset:
    case Fn::ZonedDateTimeTimeZoneId: {
        date::DateText output;
        if (fn == Fn::ZonedDateTimeOffset)
            append_offset(output, value->offset());
        else
            append_zone(output, zone);
        return normal(Value::String(output.finish()));
    }
    case Fn::ZonedDateTimeToPlainDate:
        return plain_date::create(context, local.date);
    case Fn::ZonedDateTimeToPlainDateTime:
    case Fn::ZonedDateTimeToPlainTime:
        return plain_time::create(context, local, fn == Fn::ZonedDateTimeToPlainDateTime);
    case Fn::ZonedDateTimeGetTimeZoneTransition:
        return transition(context, *value, first, span);
    case Fn::ZonedDateTimeToLocaleString:
        return intl_date::to_locale_string(context, receiver, args, intl_date::Kind::Zoned, span);
    case Fn::ZonedDateTimeToString:
    case Fn::ZonedDateTimeToJSON:
        return format_zoned(context, *value, fn == Fn::ZonedDateTimeToString ? first : Value{},
                            span);
    case Fn::ZonedDateTimeStartOfDay:
    case Fn::ZonedDateTimeWithPlainTime: {
        local.time = {};
        if (fn == Fn::ZonedDateTimeWithPlainTime && !first.is_Undefined()) {
            auto read = rstd_try(plain_time::read(context, first, Value{}, local, false, span));
            if (read.abrupt())
                return Ok(rstd::move(read));
        }
        return from_local(context, local, zone, Disambiguation::Compatible,
                          fn == Fn::ZonedDateTimeStartOfDay || first.is_Undefined());
    }
    case Fn::ZonedDateTimeWithTimeZone: {
        auto read = rstd_try(fields::time_zone(context, first, zone));
        if (read.abrupt())
            return Ok(rstd::move(read));
        return create(context, {value->instant, zone, value->calendar});
    }
    case Fn::ZonedDateTimeWithCalendar: {
        auto cal = rstd_try(fields::calendar(context, first, false, value->calendar));
        if (cal.abrupt())
            return Ok(rstd::move(cal));
        return create(context, *value);
    }
    case Fn::ZonedDateTimeWith: {
        fields::Prepared out{local, value};
        auto read = rstd_try(fields::prepare(context, first, options, out, span,
                                             fields::Target::Zoned, fields::Use::With));
        if (read.abrupt())
            return Ok(rstd::move(read));
        return create(context, *out.zoned);
    }
    case Fn::ZonedDateTimeUntil:
    case Fn::ZonedDateTimeSince:
    case Fn::ZonedDateTimeEquals: {
        fields::Prepared other;
        auto read = rstd_try(parse(first, Value{}, other));
        if (read.abrupt())
            return Ok(rstd::move(read));
        if (fn == Fn::ZonedDateTimeEquals)
            return normal(Value::Boolean(value->instant.compare(other.zoned->instant) == 0 &&
                                         zone == other.zoned->zone &&
                                         value->calendar == other.zoned->calendar));
        return difference(context, *value, *other.zoned, fn == Fn::ZonedDateTimeSince, options,
                          span);
    }
    case Fn::ZonedDateTimeAdd:
    case Fn::ZonedDateTimeSubtract: {
        Duration delta;
        auto read = rstd_try(duration::convert(context, first, delta, false, span));
        if (read.abrupt())
            return Ok(rstd::move(read));
        bool constrain = true;
        auto opt = rstd_try(fields::overflow(context, options, constrain, span));
        if (opt.abrupt())
            return Ok(rstd::move(opt));
        auto result = add_zoned(*value, delta, fn == Fn::ZonedDateTimeAdd ? 1 : -1, constrain);
        if (!result)
            return Ok(context.range_error("date-time outside supported range"_str));
        return create(context, *result);
    }
    case Fn::ZonedDateTimeRound: {
        Precision precision;
        auto read = rstd_try(
            read_options(context, first, Operation::RoundDateTime, false, precision, span));
        if (read.abrupt())
            return Ok(rstd::move(read));
        if (precision.increment == day) {
            auto bounds = day_bounds(local.date, zone);
            if (!bounds)
                return Ok(context.range_error("day boundary outside supported range"_str));
            auto passed =
                value->instant.nanoseconds().subtract(bounds->start.instant.nanoseconds());
            auto half = passed.add(passed).compare(JsBigInt::from_i64(bounds->length()));
            return create(context, round_up(!passed.is_zero(), half, precision.mode, false)
                                       ? bounds->end
                                       : bounds->start);
        }
        auto rounded = local.rounded(precision.increment, precision.mode, true);
        if (!rounded)
            return Ok(context.range_error("rounded date-time outside supported range"_str));
        auto result =
            ZonedFields{*rounded, zone, Some(value->offset())}.resolve(OffsetMode::Prefer);
        if (!result)
            return Ok(context.range_error("rounded instant outside supported range"_str));
        return create(context, *result);
    }
    default:
        return Ok(context.type_error("cannot convert temporal value to a primitive number"_str));
    }
}
template <class Context> void initialize(Context &context, ObjectId ns, ObjectId now_id) {
    auto &heap = context.heap();
    auto ctor = context.make_function(Fn::TemporalZonedDateTime, "ZonedDateTime"_str, 2);
    auto id = ctor.value().as_Object().id;
    auto proto = context.intrinsics().zoned_date_time_prototype;
    data(heap, ns, "ZonedDateTime"_str, ctor.value());
    (void)heap
        .define_data_property(id,
                              {text("prototype"_str), Value::Object(proto), false, false, false})
        .unwrap();
    data(heap, proto, "constructor"_str, ctor.value());
    (void)heap
        .define_data_property(proto, {context.symbols().well_known(WellKnownSymbol::ToStringTag),
                                      Value::String(text("Temporal.ZonedDateTime"_str)), false,
                                      false, true})
        .unwrap();
    plain_date::properties(context, proto, Fn::ZonedDateTimeCalendarId);
    auto getter = [&](Fn fn, ref<str> name) {
        auto label = rstd::format("get {}", name);
        auto get = context.make_function(fn, label.as_str(), 0);
        (void)heap.define_accessor_property(proto, {text(name), get.value(), Value{}, false, true})
            .unwrap();
    };
    getter(Fn::ZonedDateTimeHour, "hour"_str);
    getter(Fn::ZonedDateTimeMinute, "minute"_str);
    getter(Fn::ZonedDateTimeSecond, "second"_str);
    getter(Fn::ZonedDateTimeMillisecond, "millisecond"_str);
    getter(Fn::ZonedDateTimeMicrosecond, "microsecond"_str);
    getter(Fn::ZonedDateTimeNanosecond, "nanosecond"_str);
    getter(Fn::ZonedDateTimeHoursInDay, "hoursInDay"_str);
    getter(Fn::ZonedDateTimeOffset, "offset"_str);
    getter(Fn::ZonedDateTimeOffsetNanoseconds, "offsetNanoseconds"_str);
    getter(Fn::ZonedDateTimeTimeZoneId, "timeZoneId"_str);
    getter(Fn::ZonedDateTimeEpochMilliseconds, "epochMilliseconds"_str);
    getter(Fn::ZonedDateTimeEpochNanoseconds, "epochNanoseconds"_str);
    method(context, id, Fn::ZonedDateTimeFrom, "from"_str, 1);
    method(context, id, Fn::ZonedDateTimeCompare, "compare"_str, 2);
    method(context, proto, Fn::ZonedDateTimeWith, "with"_str, 1);
    method(context, proto, Fn::ZonedDateTimeWithCalendar, "withCalendar"_str, 1);
    method(context, proto, Fn::ZonedDateTimeWithTimeZone, "withTimeZone"_str, 1);
    method(context, proto, Fn::ZonedDateTimeWithPlainTime, "withPlainTime"_str, 0);
    method(context, proto, Fn::ZonedDateTimeStartOfDay, "startOfDay"_str, 0);
    method(context, proto, Fn::ZonedDateTimeGetTimeZoneTransition, "getTimeZoneTransition"_str, 1);
    method(context, proto, Fn::ZonedDateTimeAdd, "add"_str, 1);
    method(context, proto, Fn::ZonedDateTimeSubtract, "subtract"_str, 1);
    method(context, proto, Fn::ZonedDateTimeEquals, "equals"_str, 1);
    method(context, proto, Fn::ZonedDateTimeRound, "round"_str, 1);
    method(context, proto, Fn::ZonedDateTimeUntil, "until"_str, 1);
    method(context, proto, Fn::ZonedDateTimeSince, "since"_str, 1);
    method(context, proto, Fn::ZonedDateTimeToInstant, "toInstant"_str, 0);
    method(context, proto, Fn::ZonedDateTimeToPlainTime, "toPlainTime"_str, 0);
    method(context, proto, Fn::ZonedDateTimeToPlainDate, "toPlainDate"_str, 0);
    method(context, proto, Fn::ZonedDateTimeToPlainDateTime, "toPlainDateTime"_str, 0);
    method(context, proto, Fn::ZonedDateTimeToString, "toString"_str, 0);
    method(context, proto, Fn::ZonedDateTimeToJSON, "toJSON"_str, 0);
    method(context, proto, Fn::ZonedDateTimeToLocaleString, "toLocaleString"_str, 0);
    method(context, proto, Fn::ZonedDateTimeValueOf, "valueOf"_str, 0);
    method(context, now_id, Fn::NowPlainDateISO, "plainDateISO"_str, 0);
    method(context, now_id, Fn::NowPlainTimeISO, "plainTimeISO"_str, 0);
    method(context, now_id, Fn::NowPlainDateTimeISO, "plainDateTimeISO"_str, 0);
    method(context, now_id, Fn::NowZonedDateTimeISO, "zonedDateTimeISO"_str, 0);
    method(context, now_id, Fn::NowTimeZoneId, "timeZoneId"_str, 0);
    method(context, context.intrinsics().instant_prototype, Fn::InstantToZonedDateTimeISO,
           "toZonedDateTimeISO"_str, 1);
    method(context, context.intrinsics().plain_date_prototype, Fn::PlainDateToZonedDateTime,
           "toZonedDateTime"_str, 1);
    method(context, context.intrinsics().plain_date_time_prototype,
           Fn::PlainDateTimeToZonedDateTime, "toZonedDateTime"_str, 1);
}
} // namespace vecjs::builtins::temporal::zoned
