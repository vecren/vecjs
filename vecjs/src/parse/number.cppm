module vecjs:parse.number;
import :core.value.number;
import :core.value.bigint;
import :parse.source;

using rstd::ascii::digit_value;
using rstd::ascii::is_digit;
using namespace rstd::prelude;
using namespace rstd::literals;

namespace vecjs::number {
auto blank(unsigned cp) -> bool { return whitespace(cp) || line_terminator(cp); }
auto start(const JsString &input) -> usize {
    usize begin;
    while (begin < input.length() && blank(input.at(begin).to_primitive()))
        ++begin;
    return begin;
}
auto decimal_prefix(const JsString &input, usize begin) -> usize {
    auto at = [&](usize i) -> unsigned {
        return i < input.length() ? input.at(i).to_primitive() : 0;
    };
    auto digit = [&](usize i) { return rstd::try_from<u8>(at(i)).ok().is_some_and(is_digit); };
    auto i = begin;
    if (at(i) == '+' || at(i) == '-')
        ++i;
    auto infinity_start = i;
    for (auto c : "Infinity"_str.bytes()) {
        if (at(i) != c.to_primitive())
            break;
        ++i;
    }
    if (i - infinity_start == usize(8))
        return i;
    i = infinity_start;
    auto integer_start = i;
    while (digit(i))
        ++i;
    bool has_digits = i != integer_start;
    if (at(i) == '.') {
        ++i;
        auto fraction_start = i;
        while (digit(i))
            ++i;
        has_digits |= i != fraction_start;
    }
    if (!has_digits)
        return begin;
    auto end = i;
    if (at(i) == 'e' || at(i) == 'E') {
        ++i;
        if (at(i) == '+' || at(i) == '-')
            ++i;
        auto exponent_start = i;
        while (digit(i))
            ++i;
        if (i != exponent_start)
            end = i;
    }
    return end;
}
auto decimal_text(const JsString &input, usize begin, usize end) -> String {
    String text;
    for (auto i = begin; i < end; ++i)
        text.push_ascii(static_cast<char>(input.at(i).to_primitive()));
    return text;
}
auto decimal_value(ref<str> text) -> double {
    if (text == "Infinity"_str || text == "+Infinity"_str)
        return infinity();
    if (text == "-Infinity"_str)
        return -infinity();
    auto value = decimal(text);
    return value.is_ok() ? value.unwrap() : nan();
}
struct NumericLiteral {
    usize begin, end;
    unsigned radix;
};
auto numeric_literal(const JsString &input) -> NumericLiteral {
    auto begin = start(input), end = input.length();
    while (end > begin && blank(input.at(end - usize(1)).to_primitive()))
        --end;
    if (end - begin >= usize(2) && input.at(begin) == u16('0')) {
        auto marker = input.at(begin + usize(1)).to_primitive() | 0x20;
        if (marker == 'x' || marker == 'b' || marker == 'o')
            return {begin + usize(2), end, marker == 'x' ? 16u : marker == 'b' ? 2u : 8u};
    }
    return {begin, end, 10};
}
static auto parse_number_string(const JsString &input) -> double {
    auto [begin, end, radix] = numeric_literal(input);
    if (begin == end)
        return radix == 10 ? 0 : nan();
    if (radix != 10) {
        String digits;
        for (auto i = begin; i < end; ++i) {
            auto c = input.at(i).to_primitive();
            auto digit = rstd::try_from<u8>(c).ok().and_then(
                [radix](u8 byte) { return digit_value(byte, u8(radix)); });
            if (digit.is_none())
                return nan();
            digits.push_ascii(static_cast<char>(c));
        }
        return radix_integer(digits.as_str(), radix);
    }
    if (decimal_prefix(input, begin) != end)
        return nan();
    return decimal_value(decimal_text(input, begin, end));
}
auto from_string(const JsString &input) -> double {
    // Keep one expensive conversion per thread without pinning arbitrarily large strings.
    if (input.length() <= usize(15) || input.length() > usize(256))
        return parse_number_string(input);
    struct Conversion {
        JsString text;
        double value{};
    };
    static thread_local Conversion last;
    if (last.text != input)
        last = Conversion{input, parse_number_string(input)};
    return last.value;
}
auto mathematical_value(const JsString &input) -> String {
    auto [begin, end, radix] = numeric_literal(input);
    if (radix != 10) {
        auto integer = JsBigInt::parse_digits(input.substring(begin, end), radix);
        return integer ? integer->to_string().to_utf8_lossy() : String::make("NaN"_str);
    }
    if (begin == end)
        return String::make("0"_str);
    if (decimal_prefix(input, begin) != end)
        return String::make("NaN"_str);
    auto source = decimal_text(input, begin, end);
    auto value = decimal_value(source);
    if (!f64(value).is_finite())
        return to_string(value).to_utf8_lossy();
    if (value == 0)
        return String::make(f64(value).is_sign_negative() ? "-0"_str : "0"_str);
    return source;
}
auto parse_float(const JsString &input) -> double {
    auto begin = start(input), end = decimal_prefix(input, begin);
    return begin == end ? nan() : decimal_value(decimal_text(input, begin, end));
}
auto parse_integer(const JsString &input, rstd::int32_t radix) -> double {
    if (radix != 0 && (radix < 2 || radix > 36))
        return nan();
    auto begin = start(input), end = input.length();
    bool negative = begin < end && input.at(begin) == u16('-');
    if (begin < end && (input.at(begin) == u16('-') || input.at(begin) == u16('+')))
        ++begin;
    bool strip_prefix = radix == 0 || radix == 16;
    if (radix == 0)
        radix = 10;
    if (strip_prefix && end - begin >= usize(2) && input.at(begin) == u16('0') &&
        (input.at(begin + usize(1)).to_primitive() | 0x20) == 'x') {
        radix = 16;
        begin += usize(2);
    }
    String digits;
    for (auto i = begin; i < end; ++i) {
        auto c = input.at(i).to_primitive();
        auto digit = rstd::try_from<u8>(c).ok().and_then(
            [radix](u8 byte) { return digit_value(byte, u8(radix)); });
        if (digit.is_none())
            break;
        digits.push_ascii(static_cast<char>(c));
    }
    if (digits.as_str().size() == usize())
        return nan();
    auto value = radix_integer(digits.as_str(), static_cast<unsigned>(radix));
    return negative ? -value : value;
}
} // namespace vecjs::number
