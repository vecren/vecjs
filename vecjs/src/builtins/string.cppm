module;
#include <rstd/macro.hpp>

export module vecjs:builtins.string;
import :builtins.common;
import :builtins.intl;
import :builtins.intl_collator;
import :core.value.number;
import liintl;
import liunicode;
import rstd;
import :builtins.regexp;
using namespace rstd::prelude;
using namespace rstd::literals;

export namespace vecjs::builtins::string_factory {
inline auto handles(NativeFunction function) -> bool {
    return function >= NativeFunction::StringFromCharCode && function <= NativeFunction::StringRaw;
}
inline auto code_unit(double value) -> u16 {
    return u16(static_cast<rstd::uint16_t>(number::to_uint32(value)));
}
inline auto from_char_code(double value) -> JsString {
    return JsString::from_code_unit(code_unit(value));
}
template <class Context, class Finish>
auto with_char_codes(Context &context, slice<Value> args, Span span, Finish finish)
    -> Result<decltype(finish(JsString{})), Diagnostic> {
    if (args.len() == usize(1)) {
        rstd_try(context.tick(span));
        return Ok(finish(from_char_code(args[usize()].as_Number().value)));
    }
    auto text = rstd_try(JsString::from_bounded_units<Diagnostic>(
        args.len(), [&](auto &units) -> Result<rstd::empty, Diagnostic> {
            for (const auto &value : args) {
                rstd_try(context.tick(span));
                units.push(code_unit(value.as_Number().value));
            }
            return Ok(rstd::empty{});
        }));
    return Ok(finish(rstd::move(text)));
}
template <class Context, class Finish>
auto from_char_codes(Context &context, slice<Value> args, Span span, Finish finish)
    -> Result<decltype(finish(Value{})), Diagnostic> {
    return with_char_codes(context, args, span, [&](JsString value) {
        return finish(Value::String(rstd::move(value)));
    });
}
template <class Context>
auto from_char_codes(Context &context, slice<Value> args, Span span)
    -> Result<ValueResult, Diagnostic> {
    return from_char_codes(context, args, span, ValueResult::normal);
}
template <class Context>
auto invoke(Context &context, NativeFunction function, slice<Value> args, Span span)
    -> Result<Completion, Diagnostic> {
    Vec<Root> arguments;
    for (const auto &value : args)
        arguments.push(context.heap().root(value).unwrap());
    if (function != NativeFunction::StringRaw) {
        Vec<u16> units;
        for (const auto &value : args) {
            rstd_try(context.tick(span));
            auto converted = rstd_try(coercion::to_number(context, value, span));
            if (converted.abrupt())
                return Ok(rstd::move(converted));
            auto number = converted.value()->as_Number().value;
            if (function == NativeFunction::StringFromCharCode) {
                units.push(code_unit(number));
            } else {
                if (!(number >= 0 && number <= 0x10ffff &&
                      f64(number).trunc().to_primitive() == number))
                    return Ok(context.range_error("invalid string code point"_str));
                JsString::append_code_point(units, static_cast<rstd::uint32_t>(number));
            }
        }
        return normal(Value::String(JsString::from_units(rstd::move(units))));
    }
    auto cooked = rstd_try(context.to_object(argument(args, 0), span));
    if (cooked.abrupt())
        return Ok(rstd::move(cooked));
    auto template_object = context.heap().root(*cooked.value()).unwrap();
    auto read = rstd_try(context.get(template_object.value(), text("raw"_str), span));
    if (read.abrupt())
        return Ok(rstd::move(read));
    auto raw = context.heap().root(*read.value()).unwrap();
    auto boxed = rstd_try(context.to_object(raw.value(), span));
    if (boxed.abrupt())
        return Ok(rstd::move(boxed));
    auto literals = context.heap().root(*boxed.value()).unwrap();
    auto length = rstd_try(coercion::length_of_array_like(context, literals.value(), span));
    if (length.abrupt())
        return Ok(rstd::move(length));
    auto count = length.value()->as_Number().value;
    auto substitution_count = args.len() > usize() ? args.len() - usize(1) : usize();
    JsString result;
    for (double index = 0; index < count; ++index) {
        rstd_try(context.tick(span));
        auto literal = rstd_try(context.get(literals.value(), number::to_string(index), span));
        if (literal.abrupt())
            return Ok(rstd::move(literal));
        auto converted = rstd_try(coercion::to_string(context, *literal.value(), span));
        if (converted.abrupt())
            return Ok(rstd::move(converted));
        result = result.concat(converted.value()->as_String().value);
        if (index + 1 < count && index < static_cast<double>(substitution_count.to_primitive())) {
            auto value = args[usize(static_cast<rstd::size_t>(index)) + usize(1)];
            auto substitution = rstd_try(coercion::to_string(context, value, span));
            if (substitution.abrupt())
                return Ok(rstd::move(substitution));
            result = result.concat(substitution.value()->as_String().value);
        }
    }
    return normal(Value::String(rstd::move(result)));
}
template <class Context> void initialize(Context &context, ObjectId constructor) {
    method(context, constructor, NativeFunction::StringFromCharCode, "fromCharCode"_str, 1);
    method(context, constructor, NativeFunction::StringFromCodePoint, "fromCodePoint"_str, 1);
    method(context, constructor, NativeFunction::StringRaw, "raw"_str, 1);
}
} // namespace vecjs::builtins::string_factory
export namespace vecjs::builtins::string {
inline auto handles(NativeFunction function) -> bool {
    return function >= NativeFunction::StringAt && function <= NativeFunction::StringSup;
}
struct HtmlMethod {
    NativeFunction function;
    ref<str> name;
    ref<str> tag;
    ref<str> attribute{""_str};
};
inline constexpr HtmlMethod html_methods[] = {
    {NativeFunction::StringAnchor, "anchor"_str, "a"_str, "name"_str},
    {NativeFunction::StringBig, "big"_str, "big"_str},
    {NativeFunction::StringBlink, "blink"_str, "blink"_str},
    {NativeFunction::StringBold, "bold"_str, "b"_str},
    {NativeFunction::StringFixed, "fixed"_str, "tt"_str},
    {NativeFunction::StringFontColor, "fontcolor"_str, "font"_str, "color"_str},
    {NativeFunction::StringFontSize, "fontsize"_str, "font"_str, "size"_str},
    {NativeFunction::StringItalics, "italics"_str, "i"_str},
    {NativeFunction::StringLink, "link"_str, "a"_str, "href"_str},
    {NativeFunction::StringSmall, "small"_str, "small"_str},
    {NativeFunction::StringStrike, "strike"_str, "strike"_str},
    {NativeFunction::StringSub, "sub"_str, "sub"_str},
    {NativeFunction::StringSup, "sup"_str, "sup"_str},
};
template <class Context>
auto create_html(Context &context, const HtmlMethod &spec, const JsString &input, Value argument,
                 Span span) -> Result<Completion, Diagnostic> {
    Vec<u16> output;
    auto append = [&](ref<str> ascii) {
        for (auto byte : ascii.bytes())
            output.push(u16(byte.to_primitive()));
    };
    append("<"_str);
    append(spec.tag);
    if (!spec.attribute.is_empty()) {
        auto attr = rstd_try(coercion::to_string(context, argument, span));
        if (attr.abrupt())
            return Ok(rstd::move(attr));
        append(" "_str);
        append(spec.attribute);
        append("=\""_str);
        for (auto unit : attr.value()->as_String().value.units()) {
            if (unit == u16('"'))
                append("&quot;"_str);
            else
                output.push(rstd::move(unit));
        }
        append("\""_str);
    }
    append(">"_str);
    output.extend_from_slice(input.units());
    append("</"_str);
    append(spec.tag);
    append(">"_str);
    return normal(Value::String(JsString::from_units(rstd::move(output))));
}
template <class Context>
auto require_global_regexp(Context &context, Value search, Span span)
    -> Result<Completion, Diagnostic> {
    auto regexp = rstd_try(coercion::is_regexp(context, search, span));
    if (regexp.abrupt())
        return Ok(rstd::move(regexp));
    if (!regexp.value()->to_boolean())
        return normal(Value{});
    auto flags = rstd_try(context.get(search, text("flags"_str), span));
    if (flags.abrupt())
        return Ok(rstd::move(flags));
    if (flags.value()->is_Undefined() || flags.value()->is_Null())
        return Ok(context.type_error("RegExp flags are null or undefined"_str));
    auto flags_root = context.heap().root(*flags.value()).unwrap();
    auto converted = rstd_try(coercion::to_string(context, flags_root.value(), span));
    if (converted.abrupt())
        return Ok(rstd::move(converted));
    if (!regexp::contains_code_unit(converted.value()->as_String().value, 'g'))
        return Ok(context.type_error("global RegExp required"_str));
    return normal(Value{});
}
inline auto clamp_index(double value, double length) -> usize {
    // Truncate only after clipping to the unsigned range. NaN maps to zero.
    if (!(value > 0))
        return usize();
    return usize(static_cast<rstd::size_t>(value > length ? length : value));
}
template <class Emit>
inline auto with_substring(const JsString &value, double position, double end, Emit emit) {
    const auto count = static_cast<double>(value.length().to_primitive());
    auto start = clamp_index(position, count);
    auto finish = clamp_index(end, count);
    if (finish < start)
        rstd::swap(start, finish);
    return emit(start, finish);
}
inline auto substring(const JsString &value, double position, double end) -> JsString {
    return with_substring(value, position, end, [&](usize start, usize finish) {
        return value.substring(start, finish);
    });
}
template <class Context>
auto regexp_method(Context &context, Value receiver, Value pattern, WellKnownSymbol symbol,
                   Span span) -> Result<Completion, Diagnostic> {
    auto &heap = context.heap();
    auto receiver_root = heap.root(receiver).unwrap();
    auto pattern_root = heap.root(pattern).unwrap();
    auto key = context.symbols().well_known(symbol);
    if (pattern_root.value().is_Object()) {
        auto method = rstd_try(context.get(pattern_root.value(), key, span));
        if (method.abrupt())
            return Ok(rstd::move(method));
        if (!method.value()->is_Undefined() && !method.value()->is_Null()) {
            auto method_root = heap.root(*method.value()).unwrap();
            if (!context.is_callable(method_root.value()))
                return Ok(context.type_error("RegExp symbol method must be callable"_str));
            Vec<Value> arguments;
            arguments.push(receiver_root.value());
            return context.call(method_root.value(), pattern_root.value(), arguments.as_slice(),
                                span);
        }
    }
    auto string = rstd_try(coercion::to_string(context, receiver_root.value(), span));
    if (string.abrupt())
        return Ok(rstd::move(string));
    auto input = string.value()->as_String().value;
    auto created = rstd_try(regexp::create(context, pattern_root.value(), span));
    if (created.abrupt())
        return Ok(rstd::move(created));
    auto rx = heap.root(*created.value()).unwrap();
    auto method = rstd_try(context.get(rx.value(), key, span));
    if (method.abrupt())
        return Ok(rstd::move(method));
    auto matcher = heap.root(*method.value()).unwrap();
    if (!context.is_callable(matcher.value()))
        return Ok(context.type_error("RegExp symbol method must be callable"_str));
    Vec<Value> arguments;
    arguments.push(Value::String(input));
    return context.call(matcher.value(), rx.value(), arguments.as_slice(), span);
}
template <class Context>
auto invoke(Context &context, NativeFunction function, Value receiver, slice<Value> args, Span span)
    -> Result<Completion, Diagnostic> {
    if (receiver.is_Undefined() || receiver.is_Null())
        return Ok(context.type_error("string receiver is null or undefined"_str));
    auto retained_receiver = context.heap().root(receiver).unwrap();
    Vec<Root> retained_args;
    for (const auto &arg : args)
        retained_args.push(context.heap().root(arg).unwrap());
    if (function == NativeFunction::StringMatchAll) {
        auto pattern = argument(args, 0);
        auto key = context.symbols().well_known(WellKnownSymbol::MatchAll);
        if (pattern.is_Object()) {
            auto validated = rstd_try(require_global_regexp(context, pattern, span));
            if (validated.abrupt())
                return Ok(rstd::move(validated));
            auto method = rstd_try(context.get(pattern, key, span));
            if (method.abrupt())
                return Ok(rstd::move(method));
            if (!method.value()->is_Undefined() && !method.value()->is_Null()) {
                auto retained_method = context.heap().root(*method.value()).unwrap();
                if (!context.is_callable(retained_method.value()))
                    return Ok(context.type_error("matchAll method must be callable"_str));
                Vec<Value> arguments;
                arguments.push(retained_receiver.value());
                return context.call(retained_method.value(), pattern, arguments.as_slice(), span);
            }
        }
        auto converted = rstd_try(coercion::to_string(context, retained_receiver.value(), span));
        if (converted.abrupt())
            return Ok(rstd::move(converted));
        auto input = converted.value()->as_String().value;
        auto created =
            rstd_try(regexp::create(context, pattern, Value::String(text("g"_str)), span));
        if (created.abrupt())
            return Ok(rstd::move(created));
        auto rx = context.heap().root(*created.value()).unwrap();
        auto method = rstd_try(context.get(rx.value(), key, span));
        if (method.abrupt())
            return Ok(rstd::move(method));
        auto matcher = context.heap().root(*method.value()).unwrap();
        if (!context.is_callable(matcher.value()))
            return Ok(context.type_error("matchAll method must be callable"_str));
        Vec<Value> arguments;
        arguments.push(Value::String(input));
        return context.call(matcher.value(), rx.value(), arguments.as_slice(), span);
    }
    if (function == NativeFunction::StringSplit) {
        auto separator = argument(args, 0);
        auto limit = argument(args, 1);
        if (separator.is_Object()) {
            auto method = rstd_try(
                context.get(separator, context.symbols().well_known(WellKnownSymbol::Split), span));
            if (method.abrupt())
                return Ok(rstd::move(method));
            if (!method.value()->is_Undefined() && !method.value()->is_Null()) {
                auto retained_method = context.heap().root(*method.value()).unwrap();
                if (!context.is_callable(retained_method.value()))
                    return Ok(context.type_error("split method must be callable"_str));
                Vec<Value> arguments;
                arguments.push(retained_receiver.value());
                arguments.push(Value(limit));
                return context.call(retained_method.value(), separator, arguments.as_slice(), span);
            }
        }
        auto converted = rstd_try(coercion::to_string(context, retained_receiver.value(), span));
        if (converted.abrupt())
            return Ok(rstd::move(converted));
        auto input = converted.value()->as_String().value;
        rstd::uint32_t maximum = 0xffffffffu;
        if (!limit.is_Undefined()) {
            auto converted_limit = rstd_try(coercion::to_number(context, limit, span));
            if (converted_limit.abrupt())
                return Ok(rstd::move(converted_limit));
            maximum = number::to_uint32(converted_limit.value()->as_Number().value);
        }
        auto converted_separator = rstd_try(coercion::to_string(context, separator, span));
        if (converted_separator.abrupt())
            return Ok(rstd::move(converted_separator));
        auto needle = converted_separator.value()->as_String().value;
        Vec<Value> elements;
        if (maximum > 0) {
            if (separator.is_Undefined()) {
                elements.push(Value::String(input));
            } else if (needle.empty()) {
                auto length = input.length();
                for (usize index{}; index < length && elements.len().to_primitive() < maximum;
                     ++index) {
                    rstd_try(context.tick(span));
                    elements.push(Value::String(input.substring(index, index + usize(1))));
                }
            } else {
                usize from;
                auto found = input.index_of(needle, from);
                while (found.is_some() && elements.len().to_primitive() < maximum) {
                    rstd_try(context.tick(span));
                    elements.push(Value::String(input.substring(from, *found)));
                    from = *found + needle.length();
                    found = input.index_of(needle, from);
                }
                if (elements.len().to_primitive() < maximum)
                    elements.push(Value::String(input.substring(from, input.length())));
            }
        }
        auto array = context.heap()
                         .make_array(static_cast<rstd::uint32_t>(elements.len().to_primitive()),
                                     Some(context.intrinsics().array_prototype))
                         .unwrap();
        auto id = array.value().as_Object().id;
        for (usize index{}; index < elements.len(); ++index)
            (void)context.heap()
                .define_data_property(id,
                                      {number::to_string(static_cast<double>(index.to_primitive())),
                                       elements[index], true, true, true})
                .unwrap();
        return normal(array.value());
    }
    if (function == NativeFunction::StringReplace || function == NativeFunction::StringReplaceAll) {
        bool all = function == NativeFunction::StringReplaceAll;
        auto search = argument(args, 0);
        auto replacement = argument(args, 1);
        if (search.is_Object()) {
            if (all) {
                auto validated = rstd_try(require_global_regexp(context, search, span));
                if (validated.abrupt())
                    return Ok(rstd::move(validated));
            }
            auto method = rstd_try(
                context.get(search, context.symbols().well_known(WellKnownSymbol::Replace), span));
            if (method.abrupt())
                return Ok(rstd::move(method));
            if (!method.value()->is_Undefined() && !method.value()->is_Null()) {
                auto method_root = context.heap().root(*method.value()).unwrap();
                if (!context.is_callable(method_root.value()))
                    return Ok(context.type_error("replace method must be callable"_str));
                Vec<Value> arguments;
                arguments.push(retained_receiver.value());
                arguments.push(Value(replacement));
                return context.call(method_root.value(), search, arguments.as_slice(), span);
            }
        }
        auto input_value = rstd_try(coercion::to_string(context, retained_receiver.value(), span));
        if (input_value.abrupt())
            return Ok(rstd::move(input_value));
        auto input = input_value.value()->as_String().value;
        auto search_value = rstd_try(coercion::to_string(context, search, span));
        if (search_value.abrupt())
            return Ok(rstd::move(search_value));
        auto needle = search_value.value()->as_String().value;
        bool functional = context.is_callable(replacement);
        JsString replacement_text;
        if (!functional) {
            auto converted = rstd_try(coercion::to_string(context, replacement, span));
            if (converted.abrupt())
                return Ok(rstd::move(converted));
            replacement_text = converted.value()->as_String().value;
        }
        Vec<usize> positions;
        auto position = input.index_of(needle, usize());
        while (position.is_some()) {
            rstd_try(context.tick(span));
            positions.push(usize(*position));
            if (!all)
                break;
            auto advance = needle.length() > usize() ? needle.length() : usize(1);
            position = input.index_of(needle, *position + advance);
        }
        if (positions.is_empty())
            return normal(Value::String(rstd::move(input)));
        JsString output;
        usize end_of_last_match;
        for (auto found : positions) {
            rstd_try(context.tick(span));
            output = output.concat(input.substring(end_of_last_match, found));
            JsString inserted;
            if (functional) {
                Vec<Value> arguments;
                arguments.push(Value::String(needle));
                arguments.push(Value::Number(static_cast<double>(found.to_primitive())));
                arguments.push(Value::String(input));
                auto result =
                    rstd_try(context.call(replacement, Value{}, arguments.as_slice(), span));
                if (result.abrupt())
                    return Ok(rstd::move(result));
                auto result_root = context.heap().root(*result.value()).unwrap();
                auto converted = rstd_try(coercion::to_string(context, result_root.value(), span));
                if (converted.abrupt())
                    return Ok(rstd::move(converted));
                inserted = converted.value()->as_String().value;
            } else {
                Vec<Option<JsString>> captures;
                auto substituted =
                    rstd_try(get_substitution(context, needle, input, found, captures.as_slice(),
                                              Value{}, replacement_text, span));
                if (substituted.abrupt())
                    return Ok(rstd::move(substituted));
                inserted = substituted.value()->as_String().value;
            }
            output = output.concat(inserted);
            end_of_last_match = found + needle.length();
        }
        if (end_of_last_match < input.length())
            output = output.concat(input.substring(end_of_last_match, input.length()));
        return normal(Value::String(rstd::move(output)));
    }
    if (function == NativeFunction::StringSearch || function == NativeFunction::StringMatch)
        return regexp_method(context, retained_receiver.value(), argument(args, 0),
                             function == NativeFunction::StringSearch ? WellKnownSymbol::Search
                                                                      : WellKnownSymbol::Match,
                             span);
    auto converted = rstd_try(coercion::to_string(context, retained_receiver.value(), span));
    if (converted.abrupt())
        return Ok(rstd::move(converted));
    auto value = converted.value()->as_String().value;
    double count = static_cast<double>(value.length().to_primitive());
    if (function >= NativeFunction::StringAnchor)
        for (const auto &spec : html_methods)
            if (function == spec.function)
                return create_html(context, spec, value, argument(args, 0), span);
    if (function == NativeFunction::StringIsWellFormed)
        return normal(Value::Boolean(value.is_well_formed()));
    if (function == NativeFunction::StringToWellFormed)
        return normal(Value::String(value.to_well_formed()));
    if (function == NativeFunction::StringToLowerCase)
        return normal(Value::String(value.to_lowercase()));
    if (function == NativeFunction::StringToUpperCase)
        return normal(Value::String(value.to_uppercase()));
    if (function == NativeFunction::StringToLocaleLowerCase ||
        function == NativeFunction::StringToLocaleUpperCase) {
        Vec<liintl::Locale> locales;
        auto parsed = rstd_try(intl::canonicalize(context, argument(args, 0), locales, span));
        if (parsed.abrupt())
            return Ok(rstd::move(parsed));
        bool lower = function == NativeFunction::StringToLocaleLowerCase;
        if (locales.is_empty())
            return normal(Value::String(value.case_convert(lower)));
        auto points = value.code_points();
        auto mode = lower ? liunicode::Case::Lower : liunicode::Case::Upper;
        auto mapped = liintl::locale_case(locales[usize()], points.as_slice(), mode).unwrap();
        return normal(Value::String(JsString::from_code_points(mapped.as_slice())));
    }
    if (function == NativeFunction::StringLocaleCompare) {
        auto that = rstd_try(coercion::to_string(context, argument(args, 0), span));
        if (that.abrupt())
            return Ok(rstd::move(that));
        return intl_collator::locale_compare(context, value, that.value()->as_String().value,
                                             argument(args, 1), argument(args, 2), span);
    }
    if (function == NativeFunction::StringNormalize) {
        auto form = NormalizationForm::NFC;
        if (!argument(args, 0).is_Undefined()) {
            auto converted_form = rstd_try(coercion::to_string(context, argument(args, 0), span));
            if (converted_form.abrupt())
                return Ok(rstd::move(converted_form));
            auto name = converted_form.value()->as_String().value;
            if (name == text("NFD"_str))
                form = NormalizationForm::NFD;
            else if (name == text("NFKC"_str))
                form = NormalizationForm::NFKC;
            else if (name == text("NFKD"_str))
                form = NormalizationForm::NFKD;
            else if (!(name == text("NFC"_str)))
                return Ok(context.range_error("invalid normalization form"_str));
        }
        return normal(Value::String(value.normalize(form)));
    }
    if (function == NativeFunction::StringTrim || function == NativeFunction::StringTrimStart ||
        function == NativeFunction::StringTrimEnd) {
        auto space = [](unsigned cp) { return whitespace(cp) || line_terminator(cp); };
        usize start;
        auto end = value.length();
        if (function != NativeFunction::StringTrimEnd)
            while (start < end && space(value.at(start).to_primitive()))
                ++start;
        if (function != NativeFunction::StringTrimStart)
            while (end > start && space(value.at(end - usize(1)).to_primitive()))
                --end;
        return normal(Value::String(value.substring(start, end)));
    }
    if (function == NativeFunction::StringRepeat) {
        auto converted_count = rstd_try(coercion::to_integer(context, argument(args, 0), span));
        if (converted_count.abrupt())
            return Ok(rstd::move(converted_count));
        double copies = converted_count.value()->as_Number().value;
        if (copies < 0 || !f64(copies).is_finite())
            return Ok(context.range_error("invalid repeat count"_str));
        if (copies == 0 || value.empty())
            return normal(Value::String(JsString{}));
        Vec<u16> units;
        for (double index = 0; index < copies; ++index)
            for (auto unit : value.units()) {
                rstd_try(context.tick(span));
                units.push(u16(unit.to_primitive()));
            }
        return normal(Value::String(JsString::from_units(rstd::move(units))));
    }
    if (function == NativeFunction::StringPadStart || function == NativeFunction::StringPadEnd) {
        auto converted_length = rstd_try(coercion::to_number(context, argument(args, 0), span));
        if (converted_length.abrupt())
            return Ok(rstd::move(converted_length));
        double length = number::to_length(converted_length.value()->as_Number().value);
        if (length <= count)
            return normal(Value::String(rstd::move(value)));
        JsString filler = text(" "_str);
        if (!argument(args, 1).is_Undefined()) {
            auto converted_filler = rstd_try(coercion::to_string(context, argument(args, 1), span));
            if (converted_filler.abrupt())
                return Ok(rstd::move(converted_filler));
            filler = converted_filler.value()->as_String().value;
        }
        if (filler.empty())
            return normal(Value::String(rstd::move(value)));
        Vec<u16> units;
        for (double index = 0; index < length - count; ++index) {
            rstd_try(context.tick(span));
            auto offset = usize(static_cast<rstd::size_t>(index)) % filler.length();
            units.push(u16(filler.at(offset).to_primitive()));
        }
        auto padding = JsString::from_units(rstd::move(units));
        return normal(Value::String(function == NativeFunction::StringPadStart
                                        ? padding.concat(value)
                                        : value.concat(padding)));
    }
    if (function == NativeFunction::StringConcat) {
        for (const auto &arg : retained_args) {
            rstd_try(context.tick(span));
            auto part = rstd_try(coercion::to_string(context, arg.value(), span));
            if (part.abrupt())
                return Ok(rstd::move(part));
            value = value.concat(part.value()->as_String().value);
        }
        return normal(Value::String(rstd::move(value)));
    }
    if (function == NativeFunction::StringEndsWith || function == NativeFunction::StringIncludes ||
        function == NativeFunction::StringStartsWith) {
        auto search_value = argument(args, 0);
        auto regexp = rstd_try(coercion::is_regexp(context, search_value, span));
        if (regexp.abrupt())
            return Ok(rstd::move(regexp));
        if (regexp.value()->to_boolean())
            return Ok(context.type_error("search string cannot be a RegExp"_str));
        auto converted_search = rstd_try(coercion::to_string(context, search_value, span));
        if (converted_search.abrupt())
            return Ok(rstd::move(converted_search));
        auto search = converted_search.value()->as_String().value;
        auto raw_position = argument(args, 1);
        double position = function == NativeFunction::StringEndsWith ? count : 0;
        if (function == NativeFunction::StringIncludes || !raw_position.is_Undefined()) {
            auto converted_position = rstd_try(coercion::to_integer(context, raw_position, span));
            if (converted_position.abrupt())
                return Ok(rstd::move(converted_position));
            position = converted_position.value()->as_Number().value;
        }
        auto start = clamp_index(position, count);
        if (function == NativeFunction::StringIncludes)
            return normal(Value::Boolean(value.index_of(search, start).is_some()));
        if (search.empty())
            return normal(Value::Boolean(true));
        if (function == NativeFunction::StringEndsWith) {
            if (search.length() > start)
                return normal(Value::Boolean(false));
            start -= search.length();
        } else if (search.length() > value.length() - start) {
            return normal(Value::Boolean(false));
        }
        auto found = value.index_of(search, start);
        return normal(Value::Boolean(found.is_some() && *found == start));
    }
    if (function == NativeFunction::StringIndexOf ||
        function == NativeFunction::StringLastIndexOf) {
        auto search = rstd_try(coercion::to_string(context, argument(args, 0), span));
        if (search.abrupt())
            return Ok(rstd::move(search));
        auto position = rstd_try(coercion::to_number(context, argument(args, 1), span));
        if (position.abrupt())
            return Ok(rstd::move(position));
        double pos = position.value()->as_Number().value;
        bool reverse = function == NativeFunction::StringLastIndexOf;
        pos = reverse && f64(pos).is_nan() ? number::infinity() : number::to_integer(pos);
        auto start = clamp_index(pos, count);
        auto result = reverse ? value.last_index_of(search.value()->as_String().value, start)
                              : value.index_of(search.value()->as_String().value, start);
        return normal(
            Value::Number(result.is_some() ? static_cast<double>(result->to_primitive()) : -1));
    }
    auto first = rstd_try(coercion::to_integer(context, argument(args, 0), span));
    if (first.abrupt())
        return Ok(rstd::move(first));
    auto position = first.value()->as_Number().value;
    if (function == NativeFunction::StringSlice || function == NativeFunction::StringSubstring ||
        function == NativeFunction::StringSubstr) {
        double end = count;
        if (!argument(args, 1).is_Undefined()) {
            auto last = rstd_try(coercion::to_integer(context, argument(args, 1), span));
            if (last.abrupt())
                return Ok(rstd::move(last));
            end = last.value()->as_Number().value;
        }
        if (function == NativeFunction::StringSubstring)
            return normal(Value::String(substring(value, position, end)));
        auto start = clamp_index(position < 0 ? count + position : position, count);
        if (function == NativeFunction::StringSubstr) {
            auto finish = clamp_index(start.to_primitive() + (end > 0 ? end : 0), count);
            return normal(Value::String(value.substring(start, finish)));
        }
        auto finish = clamp_index(end < 0 ? count + end : end, count);
        if (finish < start)
            return normal(Value::String(JsString{}));
        return normal(Value::String(value.substring(start, finish)));
    }
    if (function == NativeFunction::StringAt && position < 0)
        position = count + position;
    if (position < 0 || position >= count) {
        if (function == NativeFunction::StringCharAt)
            return normal(Value::String(JsString{}));
        if (function == NativeFunction::StringCharCodeAt)
            return normal(Value::Number(number::nan()));
        return normal(Value{});
    }
    auto index = usize(static_cast<rstd::size_t>(position));
    if (function == NativeFunction::StringCharCodeAt)
        return normal(Value::Number(value.at(index).to_primitive()));
    if (function == NativeFunction::StringCodePointAt)
        return normal(Value::Number(value.code_point_at(index)));
    return normal(Value::String(value.substring(index, index + usize(1))));
}
template <class Context> void initialize(Context &context, ObjectId prototype) {
    method(context, prototype, NativeFunction::StringAt, "at"_str, 1);
    method(context, prototype, NativeFunction::StringCharAt, "charAt"_str, 1);
    method(context, prototype, NativeFunction::StringCharCodeAt, "charCodeAt"_str, 1);
    method(context, prototype, NativeFunction::StringCodePointAt, "codePointAt"_str, 1);
    method(context, prototype, NativeFunction::StringConcat, "concat"_str, 1);
    method(context, prototype, NativeFunction::StringEndsWith, "endsWith"_str, 1);
    method(context, prototype, NativeFunction::StringIncludes, "includes"_str, 1);
    method(context, prototype, NativeFunction::StringIndexOf, "indexOf"_str, 1);
    method(context, prototype, NativeFunction::StringLastIndexOf, "lastIndexOf"_str, 1);
    method(context, prototype, NativeFunction::StringSlice, "slice"_str, 2);
    method(context, prototype, NativeFunction::StringStartsWith, "startsWith"_str, 1);
    method(context, prototype, NativeFunction::StringSubstring, "substring"_str, 2);
    method(context, prototype, NativeFunction::StringSubstr, "substr"_str, 2);
    method(context, prototype, NativeFunction::StringSearch, "search"_str, 1);
    method(context, prototype, NativeFunction::StringMatch, "match"_str, 1);
    method(context, prototype, NativeFunction::StringReplace, "replace"_str, 2);
    method(context, prototype, NativeFunction::StringReplaceAll, "replaceAll"_str, 2);
    method(context, prototype, NativeFunction::StringSplit, "split"_str, 2);
    method(context, prototype, NativeFunction::StringMatchAll, "matchAll"_str, 1);
    method(context, prototype, NativeFunction::StringRepeat, "repeat"_str, 1);
    method(context, prototype, NativeFunction::StringPadStart, "padStart"_str, 1);
    method(context, prototype, NativeFunction::StringPadEnd, "padEnd"_str, 1);
    method(context, prototype, NativeFunction::StringTrim, "trim"_str, 0);
    auto start = context.make_function(NativeFunction::StringTrimStart, "trimStart"_str, 0);
    auto end = context.make_function(NativeFunction::StringTrimEnd, "trimEnd"_str, 0);
    data(context.heap(), prototype, "trimStart"_str, start.value());
    data(context.heap(), prototype, "trimEnd"_str, end.value());
    data(context.heap(), prototype, "trimLeft"_str, start.value());
    data(context.heap(), prototype, "trimRight"_str, end.value());
    method(context, prototype, NativeFunction::StringIsWellFormed, "isWellFormed"_str, 0);
    method(context, prototype, NativeFunction::StringToWellFormed, "toWellFormed"_str, 0);
    method(context, prototype, NativeFunction::StringToLowerCase, "toLowerCase"_str, 0);
    method(context, prototype, NativeFunction::StringToUpperCase, "toUpperCase"_str, 0);
    method(context, prototype, NativeFunction::StringLocaleCompare, "localeCompare"_str, 1);
    method(context, prototype, NativeFunction::StringToLocaleLowerCase, "toLocaleLowerCase"_str, 0);
    method(context, prototype, NativeFunction::StringToLocaleUpperCase, "toLocaleUpperCase"_str, 0);
    method(context, prototype, NativeFunction::StringNormalize, "normalize"_str, 0);
    for (const auto &spec : html_methods)
        method(context, prototype, spec.function, spec.name, spec.attribute.is_empty() ? 0 : 1);
}
} // namespace vecjs::builtins::string
