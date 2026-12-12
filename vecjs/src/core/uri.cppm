module;
#include <rstd/macro.hpp>
export module vecjs:core.uri;
export import :core.value.string;
import rstd;
using rstd::ascii::digit_value;
using rstd::ascii::is_alnum;
using namespace rstd::prelude;

export namespace vecjs::uri {
enum class Error { Malformed };
}
namespace vecjs::uri {
inline auto reserved(unsigned c) -> bool {
    for (auto value : ";/?:@&=+$,#")
        if (c == static_cast<unsigned>(value) && value != '\0')
            return true;
    return false;
}
inline auto unescaped(unsigned c) -> bool {
    if (rstd::try_from<u8>(c).ok().is_some_and(is_alnum))
        return true;
    for (auto value : "-_.!~*'()")
        if (c == static_cast<unsigned>(value) && value != '\0')
            return true;
    return false;
}
inline void append_octet(Vec<u16> &out, unsigned byte) {
    constexpr char hex[] = "0123456789ABCDEF";
    out.push(u16('%'));
    out.push(u16(hex[byte >> 4]));
    out.push(u16(hex[byte & 15]));
}
} // namespace vecjs::uri
export namespace vecjs::uri {
inline auto encode(const JsString &input, bool component) -> Result<JsString, Error> {
    const auto units = input.units();
    Vec<u16> out;
    for (usize i{}; i < units.len(); ++i) {
        unsigned cp = units[i].to_primitive();
        if (unescaped(cp) || (!component && reserved(cp))) {
            out.push(u16(cp));
            continue;
        }
        if (cp >= 0xD800 && cp <= 0xDBFF) {
            if (++i == units.len())
                return Err(Error::Malformed);
            unsigned low = units[i].to_primitive();
            if (low < 0xDC00 || low > 0xDFFF)
                return Err(Error::Malformed);
            cp = 0x10000 + ((cp - 0xD800) << 10) + low - 0xDC00;
        } else if (cp >= 0xDC00 && cp <= 0xDFFF)
            return Err(Error::Malformed);
        if (cp < 0x80)
            append_octet(out, cp);
        else if (cp < 0x800) {
            append_octet(out, 0xC0 | (cp >> 6));
            append_octet(out, 0x80 | (cp & 63));
        } else if (cp < 0x10000) {
            append_octet(out, 0xE0 | (cp >> 12));
            append_octet(out, 0x80 | ((cp >> 6) & 63));
            append_octet(out, 0x80 | (cp & 63));
        } else {
            append_octet(out, 0xF0 | (cp >> 18));
            append_octet(out, 0x80 | ((cp >> 12) & 63));
            append_octet(out, 0x80 | ((cp >> 6) & 63));
            append_octet(out, 0x80 | (cp & 63));
        }
    }
    return Ok(JsString::from_units(rstd::move(out)));
}
} // namespace vecjs::uri
namespace vecjs::uri {
inline auto read_octet(slice<u16> input, usize &i) -> Result<unsigned, Error> {
    if (i >= input.len() || input.len() - i < usize(3) || input[i] != u16('%'))
        return Err(Error::Malformed);
    auto high = rstd::try_from<u8>(input[i + usize(1)]).ok().and_then([](u8 byte) {
        return digit_value(byte, u8(16));
    });
    auto low = rstd::try_from<u8>(input[i + usize(2)]).ok().and_then([](u8 byte) {
        return digit_value(byte, u8(16));
    });
    if (high.is_none() || low.is_none())
        return Err(Error::Malformed);
    i += usize(3);
    return Ok(static_cast<unsigned>((high->to_primitive() << 4) | low->to_primitive()));
}
inline auto decode_into(slice<u16> input, bool component, auto &out) -> Result<rstd::empty, Error> {
    for (usize i{}; i < input.len();) {
        if (input[i] != u16('%')) {
            out.push(u16(input[i++]));
            continue;
        }
        auto begin = i;
        unsigned first = rstd_try(read_octet(input, i));
        if (first < 0x80) {
            if (!component && reserved(first))
                out.extend_from_slice(input.subslice(begin, i - begin));
            else
                out.push(u16(first));
            continue;
        }
        unsigned count, cp, minimum;
        if (first >= 0xC2 && first <= 0xDF) {
            count = 2;
            cp = first & 31;
            minimum = 0x80;
        } else if (first >= 0xE0 && first <= 0xEF) {
            count = 3;
            cp = first & 15;
            minimum = 0x800;
        } else if (first >= 0xF0 && first <= 0xF4) {
            count = 4;
            cp = first & 7;
            minimum = 0x10000;
        } else
            return Err(Error::Malformed);
        for (unsigned j = 1; j < count; ++j) {
            unsigned next = rstd_try(read_octet(input, i));
            if ((next & 0xC0) != 0x80)
                return Err(Error::Malformed);
            cp = (cp << 6) | (next & 63);
        }
        if (cp < minimum || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF))
            return Err(Error::Malformed);
        JsString::append_code_point(out, cp);
    }
    return Ok(rstd::empty{});
}
} // namespace vecjs::uri
export namespace vecjs::uri {
inline auto decode(const JsString &text, bool component) -> Result<JsString, Error> {
    const auto input = text.units();
    return JsString::from_bounded_units<Error>(
        input.len(), [&](auto &out) { return decode_into(input, component, out); });
}
} // namespace vecjs::uri
