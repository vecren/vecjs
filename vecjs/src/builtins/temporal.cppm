module;
#include <rstd/macro.hpp>

export module vecjs:builtins.temporal;
import :builtins.common;
import :builtins.intl_date;
import :core.temporal_iso;
import :builtins.temporal_duration;
import :builtins.temporal_date;
import :builtins.temporal_time;
import :builtins.temporal_zoned;
import :builtins.temporal_reference;
import rstd;
using namespace rstd::prelude;
using namespace rstd::literals;

export namespace vecjs::builtins::temporal {
using namespace vecjs::temporal;

template <class Context>
auto create(Context &context, Instant instant, Value target = {}, Span span = {})
    -> Result<Completion, Diagnostic> {
    auto proto = context.intrinsics().instant_prototype;
    if (!target.is_Undefined()) {
        auto selected = rstd_try(
            prototype_from_constructor(context, target, PrototypeIntrinsic::TemporalInstant, span));
        if (selected.abrupt())
            return Ok(rstd::move(selected));
        proto = selected.value()->as_Object().id;
    }
    return normal(context.heap().make_instant(instant, proto).unwrap().value());
}

template <class Context>
auto convert(Context &context, Value input, Instant &out, Span span)
    -> Result<Completion, Diagnostic> {
    if (auto value = context.heap().instant_value(input)) {
        out = *value;
        return normal(Value{});
    }
    if (auto value = context.heap().zoned_date_time_value(input)) {
        out = value->instant;
        return normal(Value{});
    }
    auto primitive = rstd_try(coercion::to_primitive(context, input, coercion::Hint::String, span));
    if (primitive.abrupt())
        return Ok(rstd::move(primitive));
    if (!primitive.value()->is_String())
        return Ok(context.type_error("expected an Instant or ISO string"_str));
    auto instant = parse_instant(primitive.value()->as_String().value);
    if (!instant)
        return Ok(context.range_error("invalid Instant string"_str));
    out = *instant;
    return normal(Value{});
}

template <class Context>
auto invoke(Context &context, Fn fn, Value receiver, slice<Value> args, Value target, Span span)
    -> Result<Completion, Diagnostic> {
    if (fn >= Fn::TemporalPlainYearMonth && fn <= Fn::PlainDateToPlainMonthDay)
        return reference::invoke(context, fn, receiver, args, target, span);
    if (fn == Fn::ZonedDateTimeToInstant) {
        auto value = context.heap().zoned_date_time_value(receiver);
        if (!value)
            return Ok(context.type_error("incompatible Temporal.ZonedDateTime receiver"_str));
        return create(context, value->instant);
    }
    if (fn >= Fn::TemporalZonedDateTime && fn <= Fn::NowZonedDateTimeISO)
        return zoned::invoke(context, fn, receiver, args, target, span);
    if (fn >= Fn::PlainDateToPlainDateTime && fn <= Fn::PlainDateTimeToPlainDate)
        return plain_time::invoke(context, fn, receiver, args, target, span);
    if (fn >= Fn::TemporalPlainDate && fn <= Fn::PlainDateInLeapYear)
        return plain_date::invoke(context, fn, receiver, args, target, span);
    if (fn >= Fn::TemporalDuration && fn <= Fn::DurationNanoseconds)
        return duration::invoke(context, fn, receiver, args, target, span);
    auto first = argument(args, 0);
    if (fn == Fn::TemporalInstant || fn == Fn::InstantFromEpochNanoseconds) {
        if (fn == Fn::TemporalInstant && target.is_Undefined())
            return Ok(context.type_error("Temporal.Instant requires new"_str));
        auto ns = rstd_try(coercion::to_bigint(context, first, span));
        if (ns.abrupt())
            return Ok(rstd::move(ns));
        auto value = Instant::from_nanoseconds(ns.value()->as_BigInt().value);
        if (!value)
            return Ok(context.range_error("instant outside supported range"_str));
        return create(context, *value, target, span);
    }
    if (fn == Fn::NowInstant) {
        auto value = zoned::current_instant();
        if (!value)
            return Ok(context.range_error("system time outside supported range"_str));
        return create(context, *value);
    }
    if (fn == Fn::InstantFromEpochMilliseconds || fn == Fn::DateToTemporalInstant) {
        double ms;
        if (fn == Fn::DateToTemporalInstant) {
            if (!receiver.is_Object())
                return Ok(context.type_error("incompatible Date receiver"_str));
            auto date = context.heap().date_value(receiver.as_Object().id).unwrap();
            if (!date)
                return Ok(context.type_error("incompatible Date receiver"_str));
            ms = *date;
        } else {
            auto n = rstd_try(coercion::to_number(context, first, span));
            if (n.abrupt())
                return Ok(rstd::move(n));
            ms = n.value()->as_Number().value;
        }
        auto value = Instant::from_milliseconds(ms);
        if (!value)
            return Ok(context.range_error("invalid epoch milliseconds"_str));
        return create(context, *value);
    }
    if (fn == Fn::InstantFrom || fn == Fn::InstantCompare) {
        auto left = Instant::from_parts(0, 0).unwrap();
        auto result = rstd_try(convert(context, first, left, span));
        if (result.abrupt())
            return Ok(rstd::move(result));
        if (fn == Fn::InstantFrom)
            return create(context, left);
        auto right = left;
        auto other = rstd_try(convert(context, argument(args, 1), right, span));
        if (other.abrupt())
            return Ok(rstd::move(other));
        return normal(Value::Number(left.compare(right)));
    }
    auto value = context.heap().instant_value(receiver);
    if (!value)
        return Ok(context.type_error("incompatible Temporal.Instant receiver"_str));
    switch (fn) {
    case Fn::InstantEpochNanoseconds:
        return normal(Value::BigInt(value->nanoseconds()));
    case Fn::InstantEpochMilliseconds:
        return normal(Value::Number(double(value->milliseconds())));
    case Fn::InstantEquals: {
        auto right = *value;
        auto other = rstd_try(convert(context, first, right, span));
        if (other.abrupt())
            return Ok(rstd::move(other));
        return normal(Value::Boolean(value->compare(right) == 0));
    }
    case Fn::InstantRound:
    case Fn::InstantToString: {
        Precision precision;
        bool round = fn == Fn::InstantRound;
        auto read = rstd_try(
            read_options(context, first, round ? Operation::RoundInstant : Operation::FormatInstant,
                         false, precision, span));
        if (read.abrupt())
            return Ok(rstd::move(read));
        auto result = value->rounded(precision.increment, precision.mode);
        if (round)
            return create(context, result);
        return normal(Value::String(format(result, precision.digits, precision.time_zone)));
    }
    case Fn::InstantAdd:
    case Fn::InstantSubtract: {
        Duration delta;
        auto read = rstd_try(duration::convert(context, first, delta, false, span));
        if (read.abrupt())
            return Ok(rstd::move(read));
        if (delta.largest() < 4)
            return Ok(context.range_error("calendar units cannot be added to an Instant"_str));
        auto ns = delta.total();
        auto start = value->nanoseconds();
        auto result =
            Instant::from_nanoseconds(fn == Fn::InstantAdd ? start.add(ns) : start.subtract(ns));
        if (!result)
            return Ok(context.range_error("instant outside supported range"_str));
        return create(context, *result);
    }
    case Fn::InstantSince:
    case Fn::InstantUntil: {
        auto other = *value;
        auto converted = rstd_try(convert(context, first, other, span));
        if (converted.abrupt())
            return Ok(rstd::move(converted));
        auto ns = other.nanoseconds().subtract(value->nanoseconds());
        if (fn == Fn::InstantSince)
            ns = ns.negate();
        Precision precision;
        auto read = rstd_try(read_options(context, argument(args, 1), Operation::Difference,
                                          ns.negative(), precision, span));
        if (read.abrupt())
            return Ok(rstd::move(read));
        Duration result;
        result.balance(rounded_total(ns, precision.increment, precision.mode), precision.largest);
        return duration::create(context, result, Value{}, span);
    }
    case Fn::InstantToLocaleString:
        return intl_date::to_locale_string(context, receiver, args, intl_date::Kind::Instant, span);
    case Fn::InstantToJSON:
        return normal(Value::String(format(*value, -1, None())));
    default:
        return Ok(context.type_error("cannot convert Temporal.Instant to a primitive number"_str));
    }
}

template <class Context> void initialize(Context &context, ObjectId global) {
    auto &heap = context.heap();
    auto object = context.intrinsics().object_prototype;
    auto ns = heap.make_object(Some(object)).unwrap();
    auto now = heap.make_object(Some(object)).unwrap();
    auto ctor = context.make_function(Fn::TemporalInstant, "Instant"_str, 1);
    auto id = ctor.value().as_Object().id;
    auto proto = context.intrinsics().instant_prototype;
    auto tag = [&](ObjectId owner, ref<str> name) {
        (void)heap
            .define_data_property(owner,
                                  {context.symbols().well_known(WellKnownSymbol::ToStringTag),
                                   Value::String(text(name)), false, false, true})
            .unwrap();
    };
    auto ns_id = ns.value().as_Object().id;
    auto now_id = now.value().as_Object().id;
    duration::initialize(context, ns_id);
    plain_date::initialize(context, ns_id);
    plain_time::initialize(context, ns_id);
    reference::initialize(context, ns_id);
    zoned::initialize(context, ns_id, now_id);
    tag(ns_id, "Temporal"_str);
    tag(now_id, "Temporal.Now"_str);
    tag(proto, "Temporal.Instant"_str);
    data(heap, global, "Temporal"_str, ns.value());
    data(heap, ns_id, "Instant"_str, ctor.value());
    data(heap, ns_id, "Now"_str, now.value());
    method(context, now_id, Fn::NowInstant, "instant"_str, 0);
    method(context, context.intrinsics().date_prototype, Fn::DateToTemporalInstant,
           "toTemporalInstant"_str, 0);
    (void)heap
        .define_data_property(id,
                              {text("prototype"_str), Value::Object(proto), false, false, false})
        .unwrap();
    data(heap, proto, "constructor"_str, ctor.value());
    method(context, id, Fn::InstantFrom, "from"_str, 1);
    method(context, id, Fn::InstantFromEpochMilliseconds, "fromEpochMilliseconds"_str, 1);
    method(context, id, Fn::InstantFromEpochNanoseconds, "fromEpochNanoseconds"_str, 1);
    method(context, id, Fn::InstantCompare, "compare"_str, 2);
    auto accessor = [&](ref<str> name, ref<str> getter_name, Fn fn) {
        auto getter = context.make_function(fn, getter_name, 0);
        (void)heap
            .define_accessor_property(proto, {text(name), getter.value(), Value{}, false, true})
            .unwrap();
    };
    accessor("epochMilliseconds"_str, "get epochMilliseconds"_str, Fn::InstantEpochMilliseconds);
    accessor("epochNanoseconds"_str, "get epochNanoseconds"_str, Fn::InstantEpochNanoseconds);
    method(context, proto, Fn::InstantAdd, "add"_str, 1);
    method(context, proto, Fn::InstantSubtract, "subtract"_str, 1);
    method(context, proto, Fn::InstantSince, "since"_str, 1);
    method(context, proto, Fn::InstantUntil, "until"_str, 1);
    method(context, proto, Fn::InstantEquals, "equals"_str, 1);
    method(context, proto, Fn::InstantRound, "round"_str, 1);
    method(context, proto, Fn::InstantToJSON, "toJSON"_str, 0);
    method(context, proto, Fn::InstantToString, "toString"_str, 0);
    method(context, proto, Fn::InstantToLocaleString, "toLocaleString"_str, 0);
    method(context, proto, Fn::InstantValueOf, "valueOf"_str, 0);
}
} // namespace vecjs::builtins::temporal
