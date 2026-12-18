module;
#include <rstd/macro.hpp>

export module vecjs:builtins.intl_segmenter;
import :builtins.common;
import :builtins.intl;
import :core.array.iterator.core;
import :execution.coercion;
import liintl;
import liunicode;
import rstd;
using namespace rstd::prelude;
using namespace rstd::literals;

export namespace vecjs::builtins::intl_segmenter {
using Fn = NativeFunction;

template <class Context>
auto construct(Context &context, Value target, Value locales, Value options, Span span)
    -> Result<Completion, Diagnostic> {
    if (target.is_Undefined())
        return Ok(context.type_error("Intl.Segmenter requires new"_str));
    auto proto = rstd_try(
        prototype_from_constructor(context, target, PrototypeIntrinsic::IntlSegmenter, span));
    if (proto.abrupt())
        return Ok(rstd::move(proto));
    auto parent = context.heap().root(*proto.value()).unwrap();
    Vec<liintl::Locale> requested;
    auto parsed = rstd_try(intl::canonicalize(context, locales, requested, span));
    if (parsed.abrupt())
        return Ok(rstd::move(parsed));
    if (!options.is_Undefined() && !options.is_Object())
        return Ok(context.type_error("expected Intl.Segmenter options"_str));
    constexpr ref<str> matchers[] = {"lookup"_str, "best fit"_str};
    ref<str> matcher;
    auto matched = rstd_try(
        intl::string_option(context, options, "localeMatcher"_str, matchers, matcher, span));
    if (matched.abrupt())
        return Ok(rstd::move(matched));
    auto locale = intl::resolve_locale(requested, liintl::supports_segmenter_locale);
    constexpr ref<str> units[] = {"grapheme"_str, "word"_str, "sentence"_str};
    SegmenterState state{text(locale.base_name()), units[0]};
    auto unit = rstd_try(
        intl::string_option(context, options, "granularity"_str, units, state.granularity, span));
    if (unit.abrupt())
        return Ok(rstd::move(unit));
    return normal(context.heap()
                      .make_segmenter(parent.value().as_Object().id, rstd::move(state))
                      .unwrap()
                      .value());
}

inline auto split(Value segmenter, JsString input, ref<str> granularity) -> SegmentList {
    auto points = input.code_points();
    auto parts = liunicode::segment(points.as_slice(),
                                    {granularity == "grapheme"_str, granularity == "word"_str,
                                     granularity == "sentence"_str})
                     .unwrap();
    SegmentList result{segmenter, rstd::move(input), {}, {}};
    if (granularity == "word"_str) {
        result.boundaries.push(usize());
        for (const auto &word : parts.words) {
            result.boundaries.push(usize(word.end));
            result.word_like.push(word.is_word());
        }
    } else {
        result.boundaries = granularity == "sentence"_str ? rstd::move(parts.sentences)
                                                          : rstd::move(parts.graphemes);
    }
    // Translate ordered code point boundaries in one pass, retaining unpaired surrogates.
    usize index{}, units{};
    for (auto &end : result.boundaries) {
        while (index < end)
            units += usize(points[index++] > 0xffff ? 2 : 1);
        end = units;
    }
    return result;
}

template <class Context>
auto segment_data(Context &context, const SegmentList &list, usize index) -> Value {
    auto &heap = context.heap();
    auto item = heap.make_object(Some(context.intrinsics().object_prototype)).unwrap();
    auto id = item.value().as_Object().id;
    auto start = list.boundaries[index];
    auto end = list.boundaries[index + usize(1)];
    data(heap, id, "segment"_str, Value::String(list.input.substring(start, end)), true);
    data(heap, id, "index"_str, Value::Number(double(start.to_primitive())), true);
    data(heap, id, "input"_str, Value::String(list.input), true);
    if (!list.word_like.is_empty())
        data(heap, id, "isWordLike"_str, Value::Boolean(list.word_like[index]), true);
    return item.value();
}

template <class Context>
auto invoke(Context &context, Fn fn, Value receiver, slice<Value> args, Value new_target, Span span)
    -> Result<Completion, Diagnostic> {
    auto first = argument(args, 0);
    if (fn == Fn::IntlSegmenter)
        return construct(context, new_target, first, argument(args, 1), span);
    if (fn == Fn::SegmenterSupportedLocalesOf)
        return intl::supported_locales(context, first, argument(args, 1), span,
                                       liintl::supports_segmenter_locale);
    auto &heap = context.heap();
    if (fn == Fn::SegmentIteratorNext) {
        usize index{};
        auto list = heap.next_segment(receiver, index);
        if (!list)
            return Ok(context.type_error("invalid segment iterator"_str));
        bool done = index + usize(1) >= (**list).boundaries.len();
        return Ok(iteration::result(heap, context.intrinsics().object_prototype,
                                    done ? Value{} : segment_data(context, **list, index), done));
    }
    if (fn == Fn::SegmentsContaining || fn == Fn::SegmentsIterator) {
        auto list = heap.segments(receiver);
        if (!list)
            return Ok(context.type_error("invalid Segments receiver"_str));
        if (fn == Fn::SegmentsIterator)
            return normal(
                heap.make_segment_iterator(context.intrinsics().segment_iterator_prototype,
                                           rstd::move(*list))
                    .unwrap()
                    .value());
        auto position = rstd_try(coercion::to_integer(context, first, span));
        if (position.abrupt())
            return Ok(rstd::move(position));
        auto value = position.value()->as_Number().value;
        const auto &items = **list;
        if (value < 0 || value >= double(items.input.length().to_primitive()))
            return normal(Value{});
        usize lo{}, hi = items.boundaries.len() - usize(1);
        while (hi - lo > usize(1)) {
            auto mid = lo + (hi - lo) / usize(2);
            if (items.boundaries[mid] <= usize(value))
                lo = mid;
            else
                hi = mid;
        }
        return normal(segment_data(context, items, lo));
    }
    auto state = heap.segmenter(receiver);
    if (!state)
        return Ok(context.type_error("invalid Intl.Segmenter receiver"_str));
    if (fn == Fn::SegmenterResolvedOptions) {
        auto object = heap.make_object(Some(context.intrinsics().object_prototype)).unwrap();
        auto id = object.value().as_Object().id;
        data(heap, id, "locale"_str, Value::String(state->locale), true);
        data(heap, id, "granularity"_str, Value::String(text(state->granularity)), true);
        return normal(object.value());
    }
    auto granularity = state->granularity;
    auto string = rstd_try(coercion::to_string(context, first, span));
    if (string.abrupt())
        return Ok(rstd::move(string));
    auto list = split(receiver, string.value()->as_String().value, granularity);
    return normal(heap.make_segments(context.intrinsics().segments_prototype, rstd::move(list))
                      .unwrap()
                      .value());
}

template <class Context> void initialize(Context &context, ObjectId owner) {
    const auto &i = context.intrinsics();
    auto id = intl::register_constructor(context, owner, i.segmenter_prototype, Fn::IntlSegmenter,
                                         "Segmenter"_str, 0);
    method(context, id, Fn::SegmenterSupportedLocalesOf, "supportedLocalesOf"_str, 1);
    method(context, i.segmenter_prototype, Fn::SegmenterResolvedOptions, "resolvedOptions"_str, 0);
    method(context, i.segmenter_prototype, Fn::SegmenterSegment, "segment"_str, 1);
    method(context, i.segments_prototype, Fn::SegmentsContaining, "containing"_str, 1);
    auto iterator = context.make_function(Fn::SegmentsIterator, "[Symbol.iterator]"_str, 0);
    (void)context.heap()
        .define_data_property(
            i.segments_prototype,
            {JsSymbol::well_known(WellKnownSymbol::Iterator), iterator.value(), true, false, true})
        .unwrap();
    method(context, i.segment_iterator_prototype, Fn::SegmentIteratorNext, "next"_str, 0);
    (void)context.heap()
        .define_data_property(i.segment_iterator_prototype,
                              {JsSymbol::well_known(WellKnownSymbol::ToStringTag),
                               Value::String(text("Segmenter String Iterator"_str)), false, false,
                               true})
        .unwrap();
}
} // namespace vecjs::builtins::intl_segmenter
