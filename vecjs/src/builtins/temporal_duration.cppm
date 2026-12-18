module;
#include <rstd/macro.hpp>
export module vecjs:builtins.temporal_duration;
export import :builtins.temporal_options;
import :builtins.common;
import :core.temporal_calendar;
import rstd;
using namespace rstd::prelude;
using namespace rstd::literals;

export namespace vecjs::builtins::temporal::duration {
using namespace vecjs::temporal;
template <class Context>
auto create(Context &context, Duration value, Value target, Span span)
    -> Result<Completion, Diagnostic> {
    if (!value.valid())
        return Ok(context.range_error("invalid duration"_str));
    auto proto = context.intrinsics().duration_prototype;
    if (!target.is_Undefined()) {
        auto selected = rstd_try(prototype_from_constructor(
            context, target, PrototypeIntrinsic::TemporalDuration, span));
        if (selected.abrupt())
            return Ok(rstd::move(selected));
        proto = selected.value()->as_Object().id;
    }
    return normal(context.heap().make_duration(value, proto).unwrap().value());
}

template <class Context>
auto read_field(Context &context, Value input, double &field, Span span)
    -> Result<Completion, Diagnostic> {
    auto n = rstd_try(coercion::to_number(context, input, span));
    if (n.abrupt())
        return Ok(rstd::move(n));
    auto number = f64(n.value()->as_Number().value);
    if (!number.is_finite() || number.trunc() != number)
        return Ok(context.range_error("duration field must be integral"_str));
    field = number == f64() ? 0 : number.to_primitive();
    return normal(Value{});
}

template <class Context>
auto convert(Context &context, Value input, Duration &out, bool partial, Span span)
    -> Result<Completion, Diagnostic> {
    if (!partial) {
        if (auto existing = context.heap().duration_value(input)) {
            out = *existing;
            return normal(Value{});
        }
        if (input.is_String()) {
            auto parsed = parse_duration(input.as_String().value);
            if (!parsed)
                return Ok(context.range_error("invalid ISO duration"_str));
            out = *parsed;
            return normal(Value{});
        }
    }
    if (!input.is_Object())
        return Ok(context.type_error("expected a duration object"_str));
    constexpr unsigned order[] = {3, 4, 8, 7, 5, 1, 9, 6, 2, 0};
    bool any = false;
    for (auto index : order) {
        auto value = rstd_try(context.get(input, text(duration_fields[index]), span));
        if (value.abrupt())
            return Ok(rstd::move(value));
        if (value.value()->is_Undefined())
            continue;
        auto field = rstd_try(read_field(context, *value.value(), out.fields[index], span));
        if (field.abrupt())
            return Ok(rstd::move(field));
        any = true;
    }
    if (!any)
        return Ok(context.type_error("missing duration fields"_str));
    if (!out.valid())
        return Ok(context.range_error("invalid duration"_str));
    return normal(Value{});
}

template <class Context>
auto invoke(Context &context, Fn fn, Value receiver, slice<Value> args, Value target, Span span)
    -> Result<Completion, Diagnostic> {
    auto first = argument(args, 0);
    if (fn == Fn::TemporalDuration) {
        if (target.is_Undefined())
            return Ok(context.type_error("Temporal.Duration requires new"_str));
        Duration result;
        for (unsigned i = 0; i < 10; ++i) {
            auto v = argument(args, i);
            if (v.is_Undefined())
                continue;
            auto field = rstd_try(read_field(context, v, result.fields[i], span));
            if (field.abrupt())
                return Ok(rstd::move(field));
        }
        return create(context, result, target, span);
    }
    if (fn == Fn::DurationCompare) {
        Duration left, right;
        auto a = rstd_try(convert(context, first, left, false, span));
        if (a.abrupt())
            return Ok(rstd::move(a));
        auto b = rstd_try(convert(context, argument(args, 1), right, false, span));
        if (b.abrupt())
            return Ok(rstd::move(b));
        auto options = argument(args, 2);
        if (!options.is_Undefined() && !options.is_Object())
            return Ok(context.type_error("expected comparison options"_str));
        Option<RelativeDate> origin;
        auto relative = rstd_try(relative_to(context, options, origin, span));
        if (relative.abrupt())
            return Ok(rstd::move(relative));
        bool equal = true;
        for (unsigned i = 0; i < 10; ++i)
            equal &= left.fields[i] == right.fields[i];
        if (equal)
            return normal(Value::Number(0));
        if (left.largest() < 3 || right.largest() < 3 ||
            (origin && origin->utc_time && (left.largest() == 3 || right.largest() == 3))) {
            if (!origin)
                return Ok(context.range_error("calendar units require a relative date"_str));
            auto x = DateSpan::from_duration(*origin, left);
            auto y = DateSpan::from_duration(*origin, right);
            if (!x || !y)
                return Ok(context.range_error("relative date outside supported range"_str));
            return normal(Value::Number(x->total().compare(y->total())));
        }
        return normal(Value::Number(left.total().compare(right.total())));
    }
    if (fn == Fn::DurationFrom) {
        Duration result;
        auto read = rstd_try(convert(context, first, result, false, span));
        if (read.abrupt())
            return Ok(rstd::move(read));
        return create(context, result, Value{}, span);
    }
    auto value = context.heap().duration_value(receiver);
    if (!value)
        return Ok(context.type_error("incompatible Temporal.Duration receiver"_str));
    if (fn >= Fn::DurationYears && fn <= Fn::DurationNanoseconds)
        return normal(Value::Number(value->fields[unsigned(fn) - unsigned(Fn::DurationYears)]));
    switch (fn) {
    case Fn::DurationTotal: {
        if (!first.is_String() && !first.is_Object())
            return Ok(context.type_error("expected a unit or total options"_str));
        Option<RelativeDate> origin;
        auto relative = rstd_try(relative_to(context, first, origin, span));
        if (relative.abrupt())
            return Ok(rstd::move(relative));
        auto field = rstd_try(first.is_String() ? normal(first)
                                                : context.get(first, text("unit"_str), span));
        if (field.abrupt())
            return Ok(rstd::move(field));
        auto name = rstd_try(coercion::to_string(context, *field.value(), span));
        if (name.abrupt())
            return Ok(rstd::move(name));
        auto unit = parse_unit(name.value()->as_String().value, true);
        if (unit && origin) {
            if (!origin->utc_time && value->sign() == 0)
                return normal(Value::Number(0));
            auto range = DateSpan::from_duration(*origin, *value);
            if (!range)
                return Ok(context.range_error("relative date outside supported range"_str));
            auto total = range->total_in(unit->index);
            if (!total)
                return Ok(context.range_error("calendar total outside supported range"_str));
            return normal(Value::Number(*total));
        }
        if (!unit || unit->index < 3 || value->largest() < 3)
            return Ok(context.range_error("expected fixed-length units"_str));
        return normal(Value::Number(total_in_units(value->total(), unit->length())));
    }
    case Fn::DurationRound: {
        Precision precision;
        precision.largest = value->largest();
        auto read = rstd_try(read_options(context, first, Operation::RoundDuration,
                                          value->sign() < 0, precision, span));
        if (read.abrupt())
            return Ok(rstd::move(read));
        if (precision.relative) {
            if (!precision.relative->utc_time && value->sign() == 0)
                return create(context, Duration{}, Value{}, span);
            auto range = DateSpan::from_duration(*precision.relative, *value);
            if (!range)
                return Ok(context.range_error("relative date outside supported range"_str));
            auto result = range->rounded(precision.largest, precision.smallest,
                                         precision.smallest <= 3 ? precision.calendar_increment
                                                                 : precision.increment,
                                         precision.mode);
            if (!result)
                return Ok(context.range_error("calendar rounding outside supported range"_str));
            return create(context, *result, Value{}, span);
        }
        Duration result;
        auto total = value->total();
        result.balance(
            rounded_total(total, precision.increment, precision.mode, precision.calendar_increment),
            precision.largest);
        return create(context, result, Value{}, span);
    }
    case Fn::DurationBlank:
        return normal(Value::Boolean(value->sign() == 0));
    case Fn::DurationSign:
        return normal(Value::Number(value->sign()));
    case Fn::DurationWith: {
        auto result = rstd_try(convert(context, first, *value, true, span));
        if (result.abrupt())
            return Ok(rstd::move(result));
        return create(context, *value, Value{}, span);
    }
    case Fn::DurationAbs:
    case Fn::DurationNegated:
        if (fn == Fn::DurationNegated || value->sign() < 0)
            value->negate();
        return create(context, *value, Value{}, span);
    case Fn::DurationAdd:
    case Fn::DurationSubtract: {
        Duration other;
        auto read = rstd_try(convert(context, first, other, false, span));
        if (read.abrupt())
            return Ok(rstd::move(read));
        auto largest = value->largest() < other.largest() ? value->largest() : other.largest();
        if (largest < 3)
            return Ok(context.range_error("calendar units require a relative date"_str));
        auto ns = value->total();
        auto delta = other.total();
        Duration result;
        result.balance(fn == Fn::DurationAdd ? ns.add(delta) : ns.subtract(delta), largest);
        return create(context, result, Value{}, span);
    }
    case Fn::DurationToString: {
        Precision precision;
        auto read = rstd_try(read_options(context, first, Operation::FormatDuration,
                                          value->sign() < 0, precision, span));
        if (read.abrupt())
            return Ok(rstd::move(read));
        if (precision.increment > 1) {
            auto largest = value->largest();
            auto start = largest < 3 ? 3 : largest > 6 ? 6 : largest;
            value->balance(rounded_total(value->total(start), precision.increment, precision.mode),
                           start);
            if (!value->valid())
                return Ok(context.range_error("rounded duration outside range"_str));
        }
        return normal(Value::String(format_duration(*value, precision.digits)));
    }
    case Fn::DurationToJSON:
    case Fn::DurationToLocaleString:
        return normal(Value::String(format_duration(*value, -1)));
    default:
        return Ok(context.type_error("cannot convert Temporal.Duration to a primitive number"_str));
    }
}

template <class Context> void initialize(Context &context, ObjectId ns) {
    auto &heap = context.heap();
    auto ctor = context.make_function(Fn::TemporalDuration, "Duration"_str, 0);
    auto id = ctor.value().as_Object().id;
    auto proto = context.intrinsics().duration_prototype;
    data(heap, ns, "Duration"_str, ctor.value());
    (void)heap
        .define_data_property(id,
                              {text("prototype"_str), Value::Object(proto), false, false, false})
        .unwrap();
    data(heap, proto, "constructor"_str, ctor.value());
    (void)heap
        .define_data_property(proto,
                              {context.symbols().well_known(WellKnownSymbol::ToStringTag),
                               Value::String(text("Temporal.Duration"_str)), false, false, true})
        .unwrap();
    method(context, id, Fn::DurationCompare, "compare"_str, 2);
    method(context, proto, Fn::DurationRound, "round"_str, 1);
    method(context, proto, Fn::DurationTotal, "total"_str, 1);
    method(context, id, Fn::DurationFrom, "from"_str, 1);
    auto getter = [&](ref<str> name, Fn fn) {
        auto label = rstd::format("get {}", name);
        auto get = context.make_function(fn, label.as_str(), 0);
        (void)heap.define_accessor_property(proto, {text(name), get.value(), Value{}, false, true})
            .unwrap();
    };
    for (unsigned i = 0; i < 10; ++i)
        getter(duration_fields[i], static_cast<Fn>(unsigned(Fn::DurationYears) + i));
    getter("sign"_str, Fn::DurationSign);
    getter("blank"_str, Fn::DurationBlank);
    method(context, proto, Fn::DurationWith, "with"_str, 1);
    method(context, proto, Fn::DurationAbs, "abs"_str, 0);
    method(context, proto, Fn::DurationNegated, "negated"_str, 0);
    method(context, proto, Fn::DurationAdd, "add"_str, 1);
    method(context, proto, Fn::DurationSubtract, "subtract"_str, 1);
    method(context, proto, Fn::DurationToString, "toString"_str, 0);
    method(context, proto, Fn::DurationToJSON, "toJSON"_str, 0);
    method(context, proto, Fn::DurationToLocaleString, "toLocaleString"_str, 0);
    method(context, proto, Fn::DurationValueOf, "valueOf"_str, 0);
}
} // namespace vecjs::builtins::temporal::duration
