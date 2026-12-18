module;
#include <rstd/macro.hpp>

export module vecjs:builtins.intl_plural;
import :builtins.common;
import :builtins.intl;
import :builtins.intl_digits;
import :core.value.number;
import :execution.object.list;
import liintl;
import rstd;
using namespace rstd::prelude;
using namespace rstd::literals;

export namespace vecjs::builtins::intl_plural {
using Fn = NativeFunction;
template <class Context>
auto construct(Context &context, Value target, Value locales, Value options, Span span)
    -> Result<Completion, Diagnostic> {
    if (target.is_Undefined())
        return Ok(context.type_error("Intl.PluralRules requires new"_str));
    auto proto = rstd_try(
        prototype_from_constructor(context, target, PrototypeIntrinsic::IntlPluralRules, span));
    if (proto.abrupt())
        return Ok(rstd::move(proto));
    auto &heap = context.heap();
    auto parent = heap.root(*proto.value()).unwrap();
    Vec<liintl::Locale> requested;
    auto parsed = rstd_try(intl::canonicalize(context, locales, requested, span));
    if (parsed.abrupt())
        return Ok(rstd::move(parsed));
    if (!options.is_Undefined() && !options.is_Object())
        return Ok(context.type_error("expected Intl.PluralRules options"_str));
    constexpr ref<str> matchers[] = {"lookup"_str, "best fit"_str};
    constexpr ref<str> types[] = {"cardinal"_str, "ordinal"_str};
    constexpr ref<str> notations[] = {"standard"_str, "compact"_str, "scientific"_str,
                                      "engineering"_str};
    constexpr ref<str> displays[] = {"short"_str, "long"_str};
    PluralRulesState state;
    ref<str> matcher;
    auto matched = rstd_try(
        intl::string_option(context, options, "localeMatcher"_str, matchers, matcher, span));
    if (matched.abrupt())
        return Ok(rstd::move(matched));
    auto type =
        rstd_try(intl::string_option(context, options, "type"_str, types, state.type, span));
    if (type.abrupt())
        return Ok(rstd::move(type));
    auto notation = rstd_try(
        intl::string_option(context, options, "notation"_str, notations, state.notation, span));
    if (notation.abrupt())
        return Ok(rstd::move(notation));
    auto compact = rstd_try(
        intl::string_option(context, options, "compactDisplay"_str, displays, state.compact, span));
    if (compact.abrupt())
        return Ok(rstd::move(compact));
    auto digits = rstd_try(intl::digit_options(context, options, state.digits, 0, 3,
                                               state.notation == "compact"_str, span));
    if (digits.abrupt())
        return Ok(rstd::move(digits));
    state.locale = intl::resolve_locale(requested, liintl::supports_plural_locale);
    return normal(
        heap.make_plural_rules(parent.value().as_Object().id, rstd::move(state)).unwrap().value());
}

template <class Context>
auto resolved(Context &context, const PluralRulesState &state, const liintl::PluralRules &rules,
              Span span) -> Result<Completion, Diagnostic> {
    auto &heap = context.heap();
    auto object = heap.make_object(Some(context.intrinsics().object_prototype)).unwrap();
    auto id = object.value().as_Object().id;
    data(heap, id, "locale"_str, Value::String(text(state.locale.base_name())), true);
    data(heap, id, "type"_str, Value::String(text(state.type)), true);
    data(heap, id, "notation"_str, Value::String(text(state.notation)), true);
    if (state.notation == "compact"_str)
        data(heap, id, "compactDisplay"_str, Value::String(text(state.compact)), true);
    intl::resolved_digits(heap, id, state.digits);
    Vec<Value> names;
    unsigned i = 0;
    for (auto name : liintl::plural_categories)
        if (rules.includes(liintl::PluralCategory(i++)))
            names.push(Value::String(text(name)));
    auto categories = rstd_try(array_from_list(context, names.as_slice(), span));
    data(heap, id, "pluralCategories"_str, categories.value(), true);
    intl::resolved_rounding(heap, id, state.digits);
    return normal(object.value());
}

struct Selection {
    liintl::PluralCategory category;
    liintl::Decimal rounded;
    int exponent{};
    bool finite{};
};
inline auto select(const PluralRulesState &state, const liintl::PluralRules &rules,
                   const Value &input) -> Selection {
    if (input.is_Number() && !f64(input.as_Number().value).is_finite())
        return {liintl::PluralCategory::Other, {}};
    auto source = input.is_BigInt() ? input.as_BigInt().value.to_string().to_utf8_lossy()
                                    : number::to_string(input.as_Number().value).to_utf8_lossy();
    auto exponent = liintl::notation_exponent(state.locale, state.notation, source);
    auto decimal = liintl::round_decimal(source, state.digits, -exponent);
    auto category = rules.select(decimal.digits, decimal.point, exponent);
    return {category, rstd::move(decimal), exponent, true};
}

template <class Context>
auto invoke(Context &context, Fn fn, Value receiver, slice<Value> args, Value new_target, Span span)
    -> Result<Completion, Diagnostic> {
    auto first = argument(args, 0), second = argument(args, 1);
    if (fn == Fn::IntlPluralRules)
        return construct(context, new_target, first, second, span);
    if (fn == Fn::PluralRulesSupportedLocalesOf)
        return intl::supported_locales(context, first, second, span,
                                       liintl::supports_plural_locale);
    auto state = context.heap().plural_rules(receiver);
    if (!state)
        return Ok(context.type_error("invalid Intl.PluralRules receiver"_str));
    liintl::PluralRules rules(state->locale, state->type == "ordinal"_str);
    if (fn == Fn::PluralRulesResolvedOptions)
        return resolved(context, *state, rules, span);
    if (fn == Fn::PluralRulesSelect) {
        auto input = rstd_try(coercion::to_number(context, first, span));
        if (input.abrupt())
            return Ok(rstd::move(input));
        return normal(Value::String(
            text(liintl::plural_name(select(*state, rules, *input.value()).category))));
    }
    if (first.is_Undefined() || second.is_Undefined())
        return Ok(context.type_error("expected both range endpoints"_str));
    auto start = rstd_try(coercion::to_numeric(context, first, span));
    if (start.abrupt())
        return Ok(rstd::move(start));
    auto end = rstd_try(coercion::to_numeric(context, second, span));
    if (end.abrupt())
        return Ok(rstd::move(end));
    auto nan = [](const Value &v) { return v.is_Number() && f64(v.as_Number().value).is_nan(); };
    if (nan(*start.value()) || nan(*end.value()))
        return Ok(context.range_error("invalid plural range"_str));
    auto a = select(*state, rules, *start.value());
    auto b = select(*state, rules, *end.value());
    bool same = a.finite && b.finite && a.exponent == b.exponent &&
                a.rounded.negative == b.rounded.negative && a.rounded.point == b.rounded.point &&
                a.rounded.digits.as_str() == b.rounded.digits.as_str();
    return normal(Value::String(
        text(liintl::plural_name(same ? a.category : rules.range(a.category, b.category)))));
}

template <class Context> void initialize(Context &context, ObjectId owner) {
    auto proto = context.intrinsics().plural_rules_prototype;
    auto id = intl::register_constructor(context, owner, proto, Fn::IntlPluralRules,
                                         "PluralRules"_str, 0);
    method(context, id, Fn::PluralRulesSupportedLocalesOf, "supportedLocalesOf"_str, 1);
    method(context, proto, Fn::PluralRulesResolvedOptions, "resolvedOptions"_str, 0);
    method(context, proto, Fn::PluralRulesSelect, "select"_str, 1);
    method(context, proto, Fn::PluralRulesSelectRange, "selectRange"_str, 2);
}
} // namespace vecjs::builtins::intl_plural
