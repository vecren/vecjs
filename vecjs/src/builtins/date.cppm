module;
#include <rstd/macro.hpp>

export module vecjs:builtins.date;
import :builtins.common;
import :builtins.intl_date;
import :core.date;
import rstd;

using rstd::time::SystemTime;
using namespace rstd::prelude;
using namespace rstd::literals;

export namespace vecjs::builtins::date {
inline auto handles(NativeFunction function) -> bool {
    switch (function) {
    case NativeFunction::Date:
    case NativeFunction::DateNow:
    case NativeFunction::DateParse:
    case NativeFunction::DateUTC:
    case NativeFunction::DateValueOf:
    case NativeFunction::DateToString:
    case NativeFunction::DateToDateString:
    case NativeFunction::DateToTimeString:
    case NativeFunction::DateToLocaleDateString:
    case NativeFunction::DateToLocaleTimeString:
    case NativeFunction::DateToLocaleString:
    case NativeFunction::DateToISOString:
    case NativeFunction::DateToJSON:
    case NativeFunction::DateToUTCString:
    case NativeFunction::DateToPrimitive:
    case NativeFunction::DateGetTime:
    case NativeFunction::DateGetYear:
    case NativeFunction::DateGetTimezoneOffset:
    case NativeFunction::DateGetUTCFullYear:
    case NativeFunction::DateGetUTCMonth:
    case NativeFunction::DateGetUTCDate:
    case NativeFunction::DateGetUTCDay:
    case NativeFunction::DateGetUTCHours:
    case NativeFunction::DateGetUTCMinutes:
    case NativeFunction::DateGetUTCSeconds:
    case NativeFunction::DateGetUTCMilliseconds:
    case NativeFunction::DateGetFullYear:
    case NativeFunction::DateGetMonth:
    case NativeFunction::DateGetDate:
    case NativeFunction::DateGetDay:
    case NativeFunction::DateGetHours:
    case NativeFunction::DateGetMinutes:
    case NativeFunction::DateGetSeconds:
    case NativeFunction::DateGetMilliseconds:
    case NativeFunction::DateSetTime:
    case NativeFunction::DateSetYear:
    case NativeFunction::DateSetFullYear:
    case NativeFunction::DateSetMonth:
    case NativeFunction::DateSetDate:
    case NativeFunction::DateSetHours:
    case NativeFunction::DateSetMinutes:
    case NativeFunction::DateSetSeconds:
    case NativeFunction::DateSetMilliseconds:
    case NativeFunction::DateSetUTCFullYear:
    case NativeFunction::DateSetUTCMonth:
    case NativeFunction::DateSetUTCDate:
    case NativeFunction::DateSetUTCHours:
    case NativeFunction::DateSetUTCMinutes:
    case NativeFunction::DateSetUTCSeconds:
    case NativeFunction::DateSetUTCMilliseconds:
        return true;
    default:
        return false;
    }
}
struct SetterSpec {
    unsigned first;
    unsigned count;
    bool restores_invalid;
};
inline auto setter_spec(NativeFunction function) -> Option<SetterSpec> {
    switch (function) {
    case NativeFunction::DateSetFullYear:
    case NativeFunction::DateSetUTCFullYear:
        return Some(SetterSpec{0, 3, true});
    case NativeFunction::DateSetMonth:
    case NativeFunction::DateSetUTCMonth:
        return Some(SetterSpec{1, 2, false});
    case NativeFunction::DateSetDate:
    case NativeFunction::DateSetUTCDate:
        return Some(SetterSpec{2, 1, false});
    case NativeFunction::DateSetHours:
    case NativeFunction::DateSetUTCHours:
        return Some(SetterSpec{3, 4, false});
    case NativeFunction::DateSetMinutes:
    case NativeFunction::DateSetUTCMinutes:
        return Some(SetterSpec{4, 3, false});
    case NativeFunction::DateSetSeconds:
    case NativeFunction::DateSetUTCSeconds:
        return Some(SetterSpec{5, 2, false});
    case NativeFunction::DateSetMilliseconds:
    case NativeFunction::DateSetUTCMilliseconds:
        return Some(SetterSpec{6, 1, false});
    default:
        return None<SetterSpec>();
    }
}
inline auto timestamp_result(NativeFunction function, double stored) -> double {
    if (function == NativeFunction::DateGetTimezoneOffset && !f64(stored).is_nan())
        return 0;
    return stored;
}
inline auto set_time(Heap &heap, ObjectId id, double time) -> double {
    auto clipped = vecjs::date::time_clip(time);
    (void)heap.set_date_value(id, clipped).unwrap();
    return clipped;
}

inline auto now() -> double {
    auto value = SystemTime::now().as_unix_time();
    return vecjs::date::time_clip(static_cast<double>(value.seconds.to_primitive()) * 1000 +
                                  static_cast<double>(value.nanoseconds.to_primitive() / 1000000));
}
template <class Context>
auto components(Context &context, slice<Value> args, Span span) -> Result<Completion, Diagnostic> {
    double values[7] = {};
    for (unsigned index = 0; index < 7; ++index) {
        if (usize(index) >= args.len()) {
            values[index] = index == 0 ? f64::NAN_.to_primitive() : index == 2 ? 1 : 0;
            continue;
        }
        auto converted = rstd_try(coercion::to_number(context, args[usize(index)], span));
        if (converted.abrupt())
            return Ok(rstd::move(converted));
        values[index] = converted.value()->as_Number().value;
    }
    values[0] = vecjs::date::make_full_year(values[0]);
    auto day = vecjs::date::make_day(values[0], values[1], values[2]);
    auto time = vecjs::date::make_time(values[3], values[4], values[5], values[6]);
    return normal(Value::Number(vecjs::date::time_clip(vecjs::date::make_date(day, time))));
}
template <class Context>
auto invoke(Context &context, NativeFunction function, Value receiver, slice<Value> args,
            Value new_target, Span span) -> Result<Completion, Diagnostic> {
    if (function == NativeFunction::DateNow)
        return normal(Value::Number(now()));
    if (function == NativeFunction::DateParse) {
        auto converted = rstd_try(coercion::to_string(context, argument(args, 0), span));
        if (converted.abrupt())
            return Ok(rstd::move(converted));
        return normal(
            Value::Number(vecjs::date::parse_string(converted.value()->as_String().value)));
    }
    if (function == NativeFunction::DateUTC)
        return components(context, args, span);
    if (function == NativeFunction::Date) {
        if (new_target.is_Undefined())
            return normal(Value::String(vecjs::date::format_utc(now())));
        double value;
        if (args.is_empty()) {
            value = now();
        } else if (args.len() == usize(1)) {
            auto input = args[usize()];
            bool copied_date = false;
            if (input.is_Object()) {
                auto existing = context.heap().date_value(input.as_Object().id).unwrap();
                if (existing.is_some()) {
                    value = *existing;
                    copied_date = true;
                } else {
                    auto primitive = rstd_try(
                        coercion::to_primitive(context, input, coercion::Hint::Default, span));
                    if (primitive.abrupt())
                        return Ok(rstd::move(primitive));
                    input = *primitive.value();
                }
            }
            if (!copied_date) {
                if (input.is_String()) {
                    value = vecjs::date::parse_string(input.as_String().value);
                } else {
                    auto numeric = rstd_try(coercion::to_number(context, input, span));
                    if (numeric.abrupt())
                        return Ok(rstd::move(numeric));
                    value = vecjs::date::time_clip(numeric.value()->as_Number().value);
                }
            }
        } else {
            auto converted = rstd_try(components(context, args, span));
            if (converted.abrupt())
                return Ok(rstd::move(converted));
            value = converted.value()->as_Number().value;
        }
        auto prototype = rstd_try(
            prototype_from_constructor(context, new_target, PrototypeIntrinsic::Date, span));
        if (prototype.abrupt())
            return Ok(rstd::move(prototype));
        return normal(context.heap()
                          .make_date(value, Some(ObjectId(prototype.value()->as_Object().id)))
                          .unwrap()
                          .value());
    }
    if (function == NativeFunction::DateToJSON) {
        auto converted = rstd_try(context.to_object(receiver, span));
        if (converted.abrupt())
            return Ok(rstd::move(converted));
        auto object = context.heap().root(*converted.value()).unwrap();
        auto primitive =
            rstd_try(coercion::to_primitive(context, object.value(), coercion::Hint::Number, span));
        if (primitive.abrupt())
            return Ok(rstd::move(primitive));
        if (primitive.value()->is_Number() &&
            !f64(primitive.value()->as_Number().value).is_finite())
            return normal(Value::Null());
        auto method = rstd_try(context.get(object.value(), text("toISOString"_str), span));
        if (method.abrupt())
            return Ok(rstd::move(method));
        auto callable = context.heap().root(*method.value()).unwrap();
        return context.call(callable.value(), object.value(), {}, span);
    }
    if (function == NativeFunction::DateToPrimitive) {
        if (!receiver.is_Object())
            return Ok(context.type_error("Date receiver is not an object"_str));
        auto hint = argument(args, 0);
        if (!hint.is_String())
            return Ok(context.type_error("invalid Date hint"_str));
        const auto &name = hint.as_String().value;
        auto preferred = name == text("number"_str) ? coercion::Hint::Number
                         : name == text("default"_str) || name == text("string"_str)
                             ? coercion::Hint::String
                             : coercion::Hint::Default;
        if (preferred == coercion::Hint::Default)
            return Ok(context.type_error("invalid Date hint"_str));
        return coercion::ordinary_to_primitive(context, receiver, preferred, span);
    }
    if (!receiver.is_Object())
        return Ok(context.type_error("incompatible Date receiver"_str));
    auto stored = context.heap().date_value(receiver.as_Object().id).unwrap();
    if (stored.is_none())
        return Ok(context.type_error("incompatible Date receiver"_str));
    if (function == NativeFunction::DateValueOf || function == NativeFunction::DateGetTime ||
        function == NativeFunction::DateGetTimezoneOffset)
        return normal(Value::Number(timestamp_result(function, *stored)));
    if (function == NativeFunction::DateToLocaleDateString ||
        function == NativeFunction::DateToLocaleTimeString ||
        function == NativeFunction::DateToLocaleString) {
        if (f64(*stored).is_nan())
            return normal(Value::String(text("Invalid Date"_str)));
        auto kind = function == NativeFunction::DateToLocaleDateString   ? intl_date::Kind::DateOnly
                    : function == NativeFunction::DateToLocaleTimeString ? intl_date::Kind::TimeOnly
                                                                         : intl_date::Kind::Both;
        return intl_date::to_locale_string(context, Value::Number(*stored), args, kind, span);
    }
    if (function == NativeFunction::DateToString)
        return normal(Value::String(vecjs::date::format_utc(*stored)));
    if (function == NativeFunction::DateToDateString)
        return normal(Value::String(vecjs::date::format_date_utc(*stored)));
    if (function == NativeFunction::DateToTimeString)
        return normal(Value::String(vecjs::date::format_time_utc(*stored)));
    if (function == NativeFunction::DateToUTCString)
        return normal(Value::String(vecjs::date::format_utc_string(*stored)));
    if (function == NativeFunction::DateToISOString) {
        if (f64(*stored).is_nan())
            return Ok(context.range_error("invalid Date value"_str));
        return normal(Value::String(vecjs::date::format_iso(*stored)));
    }
    if (function == NativeFunction::DateSetTime) {
        auto converted = rstd_try(coercion::to_number(context, argument(args, 0), span));
        if (converted.abrupt())
            return Ok(rstd::move(converted));
        return normal(Value::Number(set_time(context.heap(), receiver.as_Object().id,
                                             converted.value()->as_Number().value)));
    }
    if (function == NativeFunction::DateSetYear) {
        auto converted = rstd_try(coercion::to_number(context, argument(args, 0), span));
        if (converted.abrupt())
            return Ok(rstd::move(converted));
        auto fields = vecjs::date::components(f64(*stored).is_nan() ? 0 : *stored).unwrap();
        fields.year = vecjs::date::make_full_year(converted.value()->as_Number().value);
        auto value = vecjs::date::compose(fields);
        (void)context.heap().set_date_value(receiver.as_Object().id, value).unwrap();
        return normal(Value::Number(value));
    }
    if (auto spec = setter_spec(function); spec.is_some()) {
        double converted[4] = {};
        unsigned supplied = 1;
        while (supplied < spec->count && usize(supplied) < args.len())
            ++supplied;
        for (unsigned index = 0; index < supplied; ++index) {
            auto result = rstd_try(coercion::to_number(context, argument(args, index), span));
            if (result.abrupt())
                return Ok(rstd::move(result));
            converted[index] = result.value()->as_Number().value;
        }
        if (f64(*stored).is_nan() && !spec->restores_invalid)
            return normal(Value::Number(f64::NAN_.to_primitive()));
        auto fields = vecjs::date::components(f64(*stored).is_nan() ? 0 : *stored).unwrap();
        for (unsigned index = 0; index < supplied; ++index)
            fields.set(spec->first + index, converted[index]);
        auto value = vecjs::date::compose(fields);
        (void)context.heap().set_date_value(receiver.as_Object().id, value).unwrap();
        return normal(Value::Number(value));
    }
    auto parts = vecjs::date::utc_parts(*stored);
    if (parts.is_none())
        return normal(Value::Number(f64::NAN_.to_primitive()));
    double result = 0;
    switch (function) {
    case NativeFunction::DateGetUTCFullYear:
    case NativeFunction::DateGetFullYear:
        result = static_cast<double>(parts->year);
        break;
    case NativeFunction::DateGetYear:
        result = static_cast<double>(parts->year) - 1900;
        break;
    case NativeFunction::DateGetUTCMonth:
    case NativeFunction::DateGetMonth:
        result = parts->month;
        break;
    case NativeFunction::DateGetUTCDate:
    case NativeFunction::DateGetDate:
        result = parts->day;
        break;
    case NativeFunction::DateGetUTCDay:
    case NativeFunction::DateGetDay:
        result = parts->weekday;
        break;
    case NativeFunction::DateGetUTCHours:
    case NativeFunction::DateGetHours:
        result = parts->hour;
        break;
    case NativeFunction::DateGetUTCMinutes:
    case NativeFunction::DateGetMinutes:
        result = parts->minute;
        break;
    case NativeFunction::DateGetUTCSeconds:
    case NativeFunction::DateGetSeconds:
        result = parts->second;
        break;
    case NativeFunction::DateGetUTCMilliseconds:
    case NativeFunction::DateGetMilliseconds:
        result = parts->millisecond;
        break;
    default:
        rstd::panic("invalid Date method");
    }
    return normal(Value::Number(result));
}
template <class Context> void initialize(Context &context, ObjectId global) {
    auto constructor = context.make_function(NativeFunction::Date, "Date"_str, 7);
    auto id = constructor.value().as_Object().id;
    auto prototype = context.intrinsics().date_prototype;
    (void)context.heap()
        .define_data_property(
            id, {text("prototype"_str), Value::Object(prototype), false, false, false})
        .unwrap();
    data(context.heap(), prototype, "constructor"_str, constructor.value());
    data(context.heap(), global, "Date"_str, constructor.value());
    method(context, id, NativeFunction::DateNow, "now"_str, 0);
    method(context, id, NativeFunction::DateParse, "parse"_str, 1);
    method(context, id, NativeFunction::DateUTC, "UTC"_str, 7);
    method(context, prototype, NativeFunction::DateValueOf, "valueOf"_str, 0);
    method(context, prototype, NativeFunction::DateToString, "toString"_str, 0);
    method(context, prototype, NativeFunction::DateToDateString, "toDateString"_str, 0);
    method(context, prototype, NativeFunction::DateToTimeString, "toTimeString"_str, 0);
    method(context, prototype, NativeFunction::DateToLocaleDateString, "toLocaleDateString"_str, 0);
    method(context, prototype, NativeFunction::DateToLocaleTimeString, "toLocaleTimeString"_str, 0);
    method(context, prototype, NativeFunction::DateToLocaleString, "toLocaleString"_str, 0);
    method(context, prototype, NativeFunction::DateToISOString, "toISOString"_str, 0);
    method(context, prototype, NativeFunction::DateToJSON, "toJSON"_str, 1);
    auto utc_string = context.make_function(NativeFunction::DateToUTCString, "toUTCString"_str, 0);
    data(context.heap(), prototype, "toUTCString"_str, utc_string.value());
    data(context.heap(), prototype, "toGMTString"_str, utc_string.value());
    auto to_primitive =
        context.make_function(NativeFunction::DateToPrimitive, "[Symbol.toPrimitive]"_str, 1);
    (void)context.heap()
        .define_data_property(prototype,
                              {context.symbols().well_known(WellKnownSymbol::ToPrimitive),
                               to_primitive.value(), false, false, true})
        .unwrap();
    method(context, prototype, NativeFunction::DateGetTime, "getTime"_str, 0);
    method(context, prototype, NativeFunction::DateGetYear, "getYear"_str, 0);
    method(context, prototype, NativeFunction::DateGetTimezoneOffset, "getTimezoneOffset"_str, 0);
    method(context, prototype, NativeFunction::DateGetUTCFullYear, "getUTCFullYear"_str, 0);
    method(context, prototype, NativeFunction::DateGetUTCMonth, "getUTCMonth"_str, 0);
    method(context, prototype, NativeFunction::DateGetUTCDate, "getUTCDate"_str, 0);
    method(context, prototype, NativeFunction::DateGetUTCDay, "getUTCDay"_str, 0);
    method(context, prototype, NativeFunction::DateGetUTCHours, "getUTCHours"_str, 0);
    method(context, prototype, NativeFunction::DateGetUTCMinutes, "getUTCMinutes"_str, 0);
    method(context, prototype, NativeFunction::DateGetUTCSeconds, "getUTCSeconds"_str, 0);
    method(context, prototype, NativeFunction::DateGetUTCMilliseconds, "getUTCMilliseconds"_str, 0);
    method(context, prototype, NativeFunction::DateGetFullYear, "getFullYear"_str, 0);
    method(context, prototype, NativeFunction::DateGetMonth, "getMonth"_str, 0);
    method(context, prototype, NativeFunction::DateGetDate, "getDate"_str, 0);
    method(context, prototype, NativeFunction::DateGetDay, "getDay"_str, 0);
    method(context, prototype, NativeFunction::DateGetHours, "getHours"_str, 0);
    method(context, prototype, NativeFunction::DateGetMinutes, "getMinutes"_str, 0);
    method(context, prototype, NativeFunction::DateGetSeconds, "getSeconds"_str, 0);
    method(context, prototype, NativeFunction::DateGetMilliseconds, "getMilliseconds"_str, 0);
    method(context, prototype, NativeFunction::DateSetTime, "setTime"_str, 1);
    method(context, prototype, NativeFunction::DateSetYear, "setYear"_str, 1);
    method(context, prototype, NativeFunction::DateSetFullYear, "setFullYear"_str, 3);
    method(context, prototype, NativeFunction::DateSetMonth, "setMonth"_str, 2);
    method(context, prototype, NativeFunction::DateSetDate, "setDate"_str, 1);
    method(context, prototype, NativeFunction::DateSetHours, "setHours"_str, 4);
    method(context, prototype, NativeFunction::DateSetMinutes, "setMinutes"_str, 3);
    method(context, prototype, NativeFunction::DateSetSeconds, "setSeconds"_str, 2);
    method(context, prototype, NativeFunction::DateSetMilliseconds, "setMilliseconds"_str, 1);
    method(context, prototype, NativeFunction::DateSetUTCFullYear, "setUTCFullYear"_str, 3);
    method(context, prototype, NativeFunction::DateSetUTCMonth, "setUTCMonth"_str, 2);
    method(context, prototype, NativeFunction::DateSetUTCDate, "setUTCDate"_str, 1);
    method(context, prototype, NativeFunction::DateSetUTCHours, "setUTCHours"_str, 4);
    method(context, prototype, NativeFunction::DateSetUTCMinutes, "setUTCMinutes"_str, 3);
    method(context, prototype, NativeFunction::DateSetUTCSeconds, "setUTCSeconds"_str, 2);
    method(context, prototype, NativeFunction::DateSetUTCMilliseconds, "setUTCMilliseconds"_str, 1);
}
} // namespace vecjs::builtins::date
