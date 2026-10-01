export module vecjs:core.regexp.escape;
export import :parse.source;
import rstd;
using rstd::ascii::is_alnum;
using namespace rstd::prelude;

export namespace vecjs::regexp {
inline auto syntax_character(unsigned cp) -> bool {
    switch (cp) {
    case '^':
    case '$':
    case '\\':
    case '.':
    case '*':
    case '+':
    case '?':
    case '(':
    case ')':
    case '[':
    case ']':
    case '{':
    case '}':
    case '|':
    case '/':
        return true;
    default:
        return false;
    }
}
inline auto other_punctuator(unsigned cp) -> bool {
    switch (cp) {
    case ',':
    case '-':
    case '=':
    case '<':
    case '>':
    case '#':
    case '&':
    case '!':
    case '%':
    case ':':
    case ';':
    case '@':
    case '~':
    case '\'':
    case '`':
    case '"':
        return true;
    default:
        return false;
    }
}
inline void append_ascii(Vec<u16> &output, unsigned cp) {
    output.push(u16(static_cast<rstd::uint16_t>(cp)));
}
inline void append_hex(Vec<u16> &output, unsigned cp, bool unicode) {
    const char digits[] = "0123456789abcdef";
    append_ascii(output, '\\');
    append_ascii(output, unicode ? 'u' : 'x');
    if (unicode) {
        append_ascii(output, digits[(cp >> 12) & 15]);
        append_ascii(output, digits[(cp >> 8) & 15]);
    }
    append_ascii(output, digits[(cp >> 4) & 15]);
    append_ascii(output, digits[cp & 15]);
}
inline void encode(Vec<u16> &output, unsigned cp) {
    if (syntax_character(cp)) {
        append_ascii(output, '\\');
        append_ascii(output, cp);
        return;
    }
    if (cp >= 9 && cp <= 13) {
        const char escapes[] = "tnvfr";
        append_ascii(output, '\\');
        append_ascii(output, escapes[cp - 9]);
        return;
    }
    if (other_punctuator(cp) || whitespace(cp) || line_terminator(cp) ||
        (cp >= 0xd800 && cp <= 0xdfff)) {
        if (cp <= 0xff)
            append_hex(output, cp, false);
        else
            append_hex(output, cp, true);
        return;
    }
    JsString::append_code_point(output, cp);
}
auto escape(const JsString &input) -> JsString {
    Vec<u16> output;
    auto units = input.units();
    for (usize index{}; index < units.len(); ++index) {
        unsigned cp = units[index].to_primitive();
        if (cp >= 0xd800 && cp <= 0xdbff && index + usize(1) < units.len()) {
            unsigned trail = units[index + usize(1)].to_primitive();
            if (trail >= 0xdc00 && trail <= 0xdfff) {
                cp = 0x10000 + ((cp - 0xd800) << 10) + trail - 0xdc00;
                ++index;
            }
        }
        if (output.is_empty() && rstd::try_from<u8>(cp).ok().is_some_and(is_alnum))
            append_hex(output, cp, false);
        else
            encode(output, cp);
    }
    return JsString::from_units(rstd::move(output));
}
} // namespace vecjs::regexp
