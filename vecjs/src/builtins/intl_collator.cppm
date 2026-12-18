module;
#include <rstd/macro.hpp>
export module vecjs:builtins.intl_collator;
import :builtins.common;
import :builtins.intl;
import liintl;
import rstd;
using namespace rstd::prelude;
using namespace rstd::literals;

export namespace vecjs::builtins::intl_collator {
using Fn = NativeFunction;
using Text = ref<str>;

template <class Context>
auto prepare(Context &context, liintl::Collator &collator, Value locales, Value options, Span span)
    -> Result<Completion, Diagnostic> {
    Vec<liintl::Locale> requested;
    auto canonical = rstd_try(intl::canonicalize(context, locales, requested, span));
    if (canonical.abrupt())
        return Ok(rstd::move(canonical));
    if (!options.is_Undefined() && !options.is_Object()) {
        auto boxed = rstd_try(context.to_object(options, span));
        if (boxed.abrupt())
            return Ok(rstd::move(boxed));
        options = *boxed.value();
    }
    auto retained = context.heap().root(options).unwrap();
    auto field = [&](Text name) -> Result<Completion, Diagnostic> {
        if (options.is_Undefined())
            return normal(Value{});
        return context.get(retained.value(), text(name), span);
    };
    auto select = [&](Text name, const auto &choices, Text &out) -> Result<Completion, Diagnostic> {
        auto v = rstd_try(field(name));
        if (v.abrupt() || v.value()->is_Undefined())
            return Ok(rstd::move(v));
        auto s = rstd_try(coercion::to_string(context, *v.value(), span));
        if (s.abrupt())
            return Ok(rstd::move(s));
        for (auto choice : choices)
            if (s.value()->as_String().value.equals_ascii(choice)) {
                out = choice;
                return normal(Value{});
            }
        return Ok(context.range_error("invalid collation option"_str));
    };
    liintl::CollationOptions parsed;
    constexpr Text usages[] = {"sort"_str, "search"_str};
    constexpr Text matchers[] = {"best fit"_str, "lookup"_str};
    constexpr Text cases[] = {"upper"_str, "lower"_str, "false"_str};
    constexpr Text sensitivity[] = {"base"_str, "accent"_str, "case"_str, "variant"_str};
    Text usage, matcher;
    auto use = rstd_try(select("usage"_str, usages, usage));
    if (use.abrupt())
        return Ok(rstd::move(use));
    parsed.search = usage == "search"_str;
    auto match = rstd_try(select("localeMatcher"_str, matchers, matcher));
    if (match.abrupt())
        return Ok(rstd::move(match));
    auto collation = rstd_try(field("collation"_str));
    if (collation.abrupt())
        return Ok(rstd::move(collation));
    liintl::Locale keywords;
    if (!collation.value()->is_Undefined()) {
        auto value = rstd_try(coercion::to_string(context, *collation.value(), span));
        if (value.abrupt())
            return Ok(rstd::move(value));
        if (!keywords.set_keyword("co"_str, value.value()->as_String().value.to_utf8_lossy()))
            return Ok(context.range_error("invalid collation name"_str));
        parsed.collation = *keywords.keyword("co"_str);
    }
    auto numeric = rstd_try(field("numeric"_str));
    if (numeric.abrupt())
        return Ok(rstd::move(numeric));
    if (!numeric.value()->is_Undefined())
        parsed.numeric = Some(numeric.value()->to_boolean());
    auto first = rstd_try(select("caseFirst"_str, cases, parsed.case_first));
    if (first.abrupt())
        return Ok(rstd::move(first));
    auto locale = intl::resolve_locale(requested, liintl::supports_collation_locale);
    auto level = rstd_try(select("sensitivity"_str, sensitivity, parsed.sensitivity));
    if (level.abrupt())
        return Ok(rstd::move(level));
    auto ignore = rstd_try(field("ignorePunctuation"_str));
    if (ignore.abrupt())
        return Ok(rstd::move(ignore));
    if (!ignore.value()->is_Undefined())
        parsed.ignore_punctuation = Some(ignore.value()->to_boolean());
    collator = liintl::Collator::resolve(locale, parsed);
    return normal(Value{});
}

inline auto compare(const liintl::Collator &collator, const JsString &a, const JsString &b)
    -> Result<Completion, Diagnostic> {
    auto x = a.code_points(), y = b.code_points();
    return normal(Value::Number(collator.compare(x.as_slice(), y.as_slice()).unwrap()));
}

template <class Context>
auto locale_compare(Context &context, const JsString &a, const JsString &b, Value locales,
                    Value options, Span span) -> Result<Completion, Diagnostic> {
    liintl::Collator collator;
    auto result = rstd_try(prepare(context, collator, locales, options, span));
    if (result.abrupt())
        return Ok(rstd::move(result));
    return compare(collator, a, b);
}

template <class Context>
auto invoke(Context &context, Fn fn, Value receiver, slice<Value> args, Value target, Span span)
    -> Result<Completion, Diagnostic> {
    auto a = argument(args, 0), b = argument(args, 1);
    auto &heap = context.heap();
    if (fn == Fn::CollatorSupportedLocalesOf)
        return intl::supported_locales(context, a, b, span, liintl::supports_collation_locale);
    if (fn == Fn::IntlCollator) {
        auto proto = context.intrinsics().collator_prototype;
        if (!target.is_Undefined()) {
            auto selected = rstd_try(prototype_from_constructor(
                context, target, PrototypeIntrinsic::IntlCollator, span));
            if (selected.abrupt())
                return Ok(rstd::move(selected));
            proto = selected.value()->as_Object().id;
        }
        CollatorState state;
        auto result = rstd_try(prepare(context, state.collator, a, b, span));
        if (result.abrupt())
            return Ok(rstd::move(result));
        return normal(heap.make_collator(proto, rstd::move(state)).unwrap().value());
    }
    auto state = heap.collator(receiver);
    if (!state)
        return Ok(context.type_error("expected an Intl.Collator"_str));
    if (fn == Fn::CollatorGetCompare)
        return intl::bound_format(context, receiver, state->bound, Fn::CollatorCompare, span, 2);
    const auto &c = state->collator;
    if (fn == Fn::CollatorResolvedOptions) {
        auto result = heap.make_object(Some(context.intrinsics().object_prototype)).unwrap();
        auto id = result.value().as_Object().id;
        data(heap, id, "locale"_str, Value::String(text(c.locale.to_string())), true);
        data(heap, id, "usage"_str, Value::String(text(c.search ? "search"_str : "sort"_str)),
             true);
        data(heap, id, "sensitivity"_str, Value::String(text(c.sensitivity)), true);
        data(heap, id, "ignorePunctuation"_str, Value::Boolean(c.ignore_punctuation), true);
        data(heap, id, "collation"_str, Value::String(text(c.collation)), true);
        data(heap, id, "numeric"_str, Value::Boolean(c.numeric), true);
        data(heap, id, "caseFirst"_str, Value::String(text(c.case_first)), true);
        return normal(result.value());
    }
    auto left = rstd_try(coercion::to_string(context, a, span));
    if (left.abrupt())
        return Ok(rstd::move(left));
    auto right = rstd_try(coercion::to_string(context, b, span));
    if (right.abrupt())
        return Ok(rstd::move(right));
    return compare(c, left.value()->as_String().value, right.value()->as_String().value);
}

template <class Context> void initialize(Context &context, ObjectId ns) {
    auto &heap = context.heap();
    auto ctor = context.make_function(Fn::IntlCollator, "Collator"_str, 0);
    auto proto = context.intrinsics().collator_prototype;
    auto id = ctor.value().as_Object().id;
    data(heap, ns, "Collator"_str, ctor.value());
    (void)heap
        .define_data_property(id,
                              {text("prototype"_str), Value::Object(proto), false, false, false})
        .unwrap();
    data(heap, proto, "constructor"_str, ctor.value());
    (void)heap
        .define_data_property(proto, {context.symbols().well_known(WellKnownSymbol::ToStringTag),
                                      Value::String(text("Intl.Collator"_str)), false, false, true})
        .unwrap();
    auto get = context.make_function(Fn::CollatorGetCompare, "get compare"_str, 0);
    (void)heap
        .define_accessor_property(proto, {text("compare"_str), get.value(), Value{}, false, true})
        .unwrap();
    method(context, id, Fn::CollatorSupportedLocalesOf, "supportedLocalesOf"_str, 1);
    method(context, proto, Fn::CollatorResolvedOptions, "resolvedOptions"_str, 0);
}
} // namespace vecjs::builtins::intl_collator
