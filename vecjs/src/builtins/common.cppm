module;
#include <rstd/macro.hpp>

export module vecjs:builtins.common;
export import :core.heap.core;
export import :execution.coercion;
import rstd;
using namespace rstd::prelude;
using namespace rstd::literals;

export namespace vecjs::builtins {
enum class PrototypeIntrinsic {
    Object,
    Function,
    GeneratorFunction,
    AsyncFunction,
    AsyncGeneratorFunction,
    Array,
    ArrayBuffer,
    SharedArrayBuffer,
    DataView,
    Boolean,
    Number,
    Date,
    TemporalDuration,
    TemporalPlainTime,
    TemporalZonedDateTime,
    TemporalPlainYearMonth,
    TemporalPlainMonthDay,
    TemporalPlainDateTime,
    TemporalPlainDate,
    TemporalInstant,
    String,
    Iterator,
    Promise,
    Map,
    Set,
    WeakMap,
    WeakSet,
    WeakRef,
    FinalizationRegistry,
    RegExp,
    Error,
    EvalError,
    RangeError,
    ReferenceError,
    SyntaxError,
    TypeError,
    URIError,
    AggregateError,
    SuppressedError,
    IntlNumberFormat,
    DisposableStack,
    AsyncDisposableStack,
    IntlCollator,
    IntlDateTimeFormat,
    ShadowRealm,
    IntlLocale,
    IntlPluralRules,
    IntlDisplayNames,
    IntlDurationFormat,
    IntlSegmenter,
    IntlListFormat,
    IntlRelativeTimeFormat,
    Int8Array,
    Uint8Array,
    Uint8ClampedArray,
    Int16Array,
    Uint16Array,
    Int32Array,
    Uint32Array,
    Float16Array,
    Float32Array,
    Float64Array,
    BigInt64Array,
    BigUint64Array
};
struct Intrinsics {
    ObjectId object_prototype;
    ObjectId function_prototype;
    ObjectId array_prototype;
    ObjectId array_buffer_prototype;
    ObjectId array_buffer_constructor;
    ObjectId shared_array_buffer_prototype;
    ObjectId shared_array_buffer_constructor;
    ObjectId data_view_prototype;
    ObjectId typed_array_prototype;
    ObjectId typed_array_prototypes[12];
    ObjectId typed_array_constructors[12];
    ObjectId boolean_prototype;
    ObjectId number_prototype;
    ObjectId bigint_prototype;
    ObjectId date_prototype;
    ObjectId duration_prototype;
    ObjectId plain_time_prototype;
    ObjectId zoned_date_time_prototype;
    ObjectId plain_year_month_prototype;
    ObjectId plain_month_day_prototype;
    ObjectId plain_date_time_prototype;
    ObjectId plain_date_prototype;
    ObjectId instant_prototype;
    ObjectId string_prototype;
    ObjectId symbol_prototype;
    ObjectId iterator_prototype;
    ObjectId array_iterator_prototype;
    ObjectId string_iterator_prototype;
    ObjectId regexp_string_iterator_prototype;
    ObjectId iterator_wrapper_prototype;
    ObjectId iterator_helper_prototype;
    ObjectId array_values;
    ObjectId iterator_constructor;
    ObjectId promise_constructor;
    ObjectId promise_prototype;
    ObjectId error_prototypes[9];
    ObjectId async_from_sync_prototype;
    ObjectId map_prototype;
    ObjectId map_iterator_prototype;
    ObjectId set_prototype;
    ObjectId set_iterator_prototype;
    ObjectId weak_map_prototype;
    ObjectId weak_set_prototype;
    ObjectId weak_ref_prototype;
    ObjectId finalization_prototype;
    ObjectId regexp_prototype;
    ObjectId regexp_constructor;
    ObjectId array_constructor;
    ObjectId number_format_prototype;
    ObjectId disposable_prototype;
    ObjectId async_disposable_prototype;
    ObjectId async_iterator_prototype;
    JsSymbol intl_fallback;
    ObjectId collator_prototype;
    ObjectId date_time_format_prototype;
    ObjectId shadow_realm_prototype;
    ObjectId locale_prototype;
    ObjectId plural_rules_prototype;
    ObjectId display_names_prototype;
    ObjectId duration_format_prototype;
    ObjectId segmenter_prototype;
    ObjectId segments_prototype;
    ObjectId segment_iterator_prototype;
    ObjectId list_format_prototype;
    ObjectId relative_time_format_prototype;
};
inline auto text(ref<str> value) -> JsString { return JsString::from_utf8(value); }
inline auto normal(Value value) -> Result<Completion, Diagnostic> {
    return Ok(Completion::normal(rstd::move(value)));
}
inline auto argument(slice<Value> values, unsigned index) -> Value {
    return usize(index) < values.len() ? values[usize(index)] : Value{};
}
inline void data(Heap &heap, ObjectId object, ref<str> key, Value value, bool enumerable = false) {
    (void)heap.define_data_property(object, {text(key), rstd::move(value), true, enumerable, true})
        .unwrap();
}
template <class Context>
auto has_prototype(Context &context, Value value, ObjectId prototype, Span span)
    -> Result<Completion, Diagnostic> {
    if (!value.is_Object())
        return normal(Value::Boolean(false));
    auto &heap = context.heap();
    auto owner = heap.root(Value::Object(prototype)).unwrap();
    auto current = heap.root(value).unwrap();
    for (;;) {
        rstd_try(context.tick(span));
        auto proto = rstd_try(context.get_prototype(current.value(), span));
        if (proto.abrupt())
            return Ok(rstd::move(proto));
        if (proto.value()->is_Null())
            return normal(Value::Boolean(false));
        if (same_value(*proto.value(), owner.value()))
            return normal(Value::Boolean(true));
        current = heap.root(*proto.value()).unwrap();
    }
}

template <class Context>
auto define(Context &context, ObjectId object, const PropertyKey &key,
            const PropertyDescriptor &desc, Span span) -> Result<Completion, Diagnostic> {
    auto result = rstd_try(context.define(object, key, desc, span));
    if (result.abrupt())
        return Ok(rstd::move(result));
    if (!result.value()->as_Boolean().value)
        return Ok(context.type_error("cannot define property"_str));
    return normal(Value::Object(object));
}
template <class Context>
auto set_ignoring_prototype(Context &context, Value receiver, PropertyKey key, Value value,
                            Span span) -> Result<Completion, Diagnostic> {
    auto queried = rstd_try(context.own_property(receiver, key, span));
    if (queried.is_Abrupt())
        return Ok(rstd::move(queried.as_Abrupt().value));
    const auto &own = queried.as_Property().value;
    auto written = own.is_none() ? rstd_try(define(context, receiver.as_Object().id, key,
                                                   {.value = Some(Value(value)),
                                                    .writable = Some(true),
                                                    .enumerable = Some(true),
                                                    .configurable = Some(true)},
                                                   span))
                                 : rstd_try(context.set(receiver, key, Value(value), span));
    if (written.abrupt())
        return Ok(rstd::move(written));
    return normal(Value{});
}
template <class Context>
void method(Context &context, ObjectId owner, NativeFunction function, ref<str> name,
            unsigned length) {
    auto value = context.make_function(function, name, length);
    data(context.heap(), owner, name, value.value());
}
template <class Context>
auto copy_name_and_length(Context &context, Value destination, Value receiver, ref<str> prefix,
                          usize offset, Span span) -> Result<Completion, Diagnostic> {
    auto &heap = context.heap();
    double length = 0;
    auto own_length = rstd_try(context.own_property(receiver, text("length"_str), span));
    if (own_length.is_Abrupt())
        return Ok(rstd::move(own_length.as_Abrupt().value));
    if (own_length.as_Property().value.is_some()) {
        auto value = rstd_try(context.get(receiver, text("length"_str), span));
        if (value.abrupt())
            return Ok(rstd::move(value));
        if (value.value()->is_Number()) {
            auto target_length = f64(value.value()->as_Number().value);
            if (!target_length.is_nan() && target_length > f64()) {
                length = target_length.trunc().to_primitive() -
                         static_cast<double>(offset.to_primitive());
                if (length < 0)
                    length = 0;
            }
        }
    }
    (void)heap
        .define_data_property(destination.as_Object().id,
                              {text("length"_str), Value::Number(length), false, false, true})
        .unwrap();
    auto name = rstd_try(context.get(receiver, text("name"_str), span));
    if (name.abrupt())
        return Ok(rstd::move(name));
    auto suffix = name.value()->is_String() ? name.value()->as_String().value : JsString{};
    (void)heap
        .define_data_property(
            destination.as_Object().id,
            {text("name"_str), Value::String(text(prefix).concat(suffix)), false, false, true})
        .unwrap();
    return normal(destination);
}
template <class Context>
auto prototype_from_constructor(Context &context, Value target, PrototypeIntrinsic fallback,
                                Span span) -> Result<Completion, Diagnostic> {
    auto result = rstd_try(context.get(target, text("prototype"_str), span));
    if (result.abrupt() || result.value()->is_Object())
        return Ok(rstd::move(result));
    return context.constructor_intrinsic(target, fallback, span);
}
template <class Context>
auto species_constructor(Context &context, Value object, Value fallback, Span span)
    -> Result<Completion, Diagnostic> {
    auto constructor = rstd_try(context.get(object, text("constructor"_str), span));
    if (constructor.abrupt())
        return Ok(rstd::move(constructor));
    if (constructor.value()->is_Undefined())
        return normal(fallback);
    if (!constructor.value()->is_Object())
        return Ok(context.type_error("constructor is not an object"_str));
    auto root = context.heap().root(*constructor.value()).unwrap();
    auto species =
        rstd_try(context.get(root.value(), JsSymbol::well_known(WellKnownSymbol::Species), span));
    if (species.abrupt())
        return Ok(rstd::move(species));
    if (species.value()->is_Undefined() || species.value()->is_Null())
        return normal(fallback);
    if (!context.is_constructor(*species.value()))
        return Ok(context.type_error("species is not a constructor"_str));
    return Ok(rstd::move(species));
}
template <class Context>
auto get_substitution(Context &context, const JsString &matched, const JsString &input,
                      usize position, slice<Option<JsString>> captures, Value named_captures,
                      const JsString &replacement, Span span) -> Result<Completion, Diagnostic> {
    auto named_root = context.heap().root(named_captures).unwrap();
    Vec<JsString> parts;
    usize literal{};
    auto append = [&](JsString part) { parts.push(rstd::move(part)); };
    auto units = replacement.units();
    for (usize index{}; index < units.len(); ++index) {
        unsigned current = units[index].to_primitive();
        if (current != '$' || index + usize(1) == units.len())
            continue;
        if (index != literal)
            append(replacement.substring(literal, index));
        literal = index;
        unsigned next = units[index + usize(1)].to_primitive();
        if (next == '$') {
            ++literal;
            ++index;
            continue;
        } else if (next == '&') {
            append(matched);
            ++index;
        } else if (next == '`') {
            append(input.substring(usize(), position));
            ++index;
        } else if (next == '\'') {
            auto tail = position + matched.length();
            if (tail > input.length())
                tail = input.length();
            append(input.substring(tail, input.length()));
            ++index;
        } else if (next >= '0' && next <= '9') {
            unsigned number = next - '0';
            unsigned digits = 1;
            if (index + usize(2) < units.len()) {
                unsigned second = units[index + usize(2)].to_primitive();
                if (second >= '0' && second <= '9') {
                    number = number * 10 + second - '0';
                    digits = 2;
                }
            }
            if (number > captures.len().to_primitive() && digits == 2) {
                number = next - '0';
                digits = 1;
            }
            if (number != 0 && number <= captures.len().to_primitive()) {
                const auto &capture = captures[usize(number - 1)];
                if (capture.is_some())
                    append(*capture);
                index += usize(digits);
            } else {
                continue;
            }
        } else if (next == '<' && !named_root.value().is_Undefined()) {
            auto end = index + usize(2);
            while (end < units.len() && units[end].to_primitive() != '>')
                ++end;
            if (end == units.len())
                continue;
            auto name = replacement.substring(index + usize(2), end);
            auto capture = rstd_try(context.get(named_root.value(), name, span));
            if (capture.abrupt())
                return Ok(rstd::move(capture));
            if (!capture.value()->is_Undefined()) {
                auto capture_root = context.heap().root(*capture.value()).unwrap();
                auto converted = rstd_try(coercion::to_string(context, capture_root.value(), span));
                if (converted.abrupt())
                    return Ok(rstd::move(converted));
                append(converted.value()->as_String().value);
            }
            index = end;
        } else {
            continue;
        }
        literal = index + usize(1);
    }
    if (literal < units.len())
        append(replacement.substring(literal, units.len()));
    // Resolve each observable capture once, then allocate the final UTF-16 buffer once.
    usize length{};
    for (const auto &part : parts) {
        if (part.length() > usize::MAX - length)
            return Ok(context.range_error("invalid string length"_str));
        length += part.length();
    }
    Vec<u16> output;
    if (output.try_reserve_exact(length).is_err())
        return Ok(context.range_error("invalid string length"_str));
    for (const auto &part : parts)
        output.extend_from_slice(part.units());
    return normal(Value::String(JsString::from_units(rstd::move(output))));
}
} // namespace vecjs::builtins
