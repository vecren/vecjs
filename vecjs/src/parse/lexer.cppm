export module vecjs:parse.lexer;
export import :parse.token;
import :core.value.number;
import :core.unicode.query;
import rstd;
import rstd.parse;

using rstd::ascii::digit_value;
using rstd::parse::Cursor;
using rstd::parse::Input;
using namespace rstd::prelude;
using namespace rstd::literals;

export namespace vecjs {

class Lexer {
    const Source &source_;
    Cursor<u16> cursor_;
    bool module_;

    auto peek(unsigned ahead = 0) const -> unsigned {
        auto value = cursor_.peek(usize(ahead));
        return value.is_some() ? value->get().to_primitive() : 0x110000;
    }
    auto take() -> unsigned {
        auto value = peek();
        (void)cursor_.advance(usize(1));
        return value;
    }
    auto match(unsigned cp) -> bool {
        if (peek() != cp)
            return false;
        take();
        return true;
    }
    auto cp() const -> unsigned {
        auto first = peek();
        if (first >= 0xd800 && first <= 0xdbff && peek(1) >= 0xdc00 && peek(1) <= 0xdfff)
            return 0x10000 + ((first - 0xd800) << 10) + peek(1) - 0xdc00;
        return first;
    }
    auto take_cp() -> unsigned {
        auto value = cp();
        take();
        if (value > 0xffff && value <= 0x10ffff)
            take();
        return value;
    }
    static void append(Vec<u16> &output, unsigned value) {
        if (value <= 0xffff)
            output.push(u16(static_cast<rstd::uint16_t>(value)));
        else {
            value -= 0x10000;
            output.push(u16(static_cast<rstd::uint16_t>(0xd800 + (value >> 10))));
            output.push(u16(static_cast<rstd::uint16_t>(0xdc00 + (value & 0x3ff))));
        }
    }
    auto error(usize begin, ref<str> message) const -> Diagnostic {
        return {DiagnosticKind::SyntaxError, {begin, cursor_.position()}, message};
    }
    auto peek_digit(unsigned radix, unsigned ahead = 0) const -> Option<u8> {
        return rstd::try_from<u8>(peek(ahead)).ok().and_then([radix](u8 byte) {
            return digit_value(byte, u8(radix));
        });
    }
    auto unicode_escape() -> Result<unsigned, Diagnostic> {
        auto start = cursor_.position();
        if (!match('u'))
            return Err(error(start, "expected Unicode escape"_str));
        if (match('{')) {
            unsigned value = 0, count = 0;
            while (auto digit = peek_digit(16)) {
                if (value > 0x10ffff / 16)
                    return Err(error(start, "Unicode escape out of range"_str));
                value = value * 16 + digit->to_primitive();
                take();
                ++count;
            }
            if (!count || !match('}') || value > 0x10ffff)
                return Err(error(start, "invalid Unicode escape"_str));
            return Ok(rstd::move(value));
        }
        unsigned value = 0;
        for (unsigned i = 0; i < 4; ++i) {
            auto digit = peek_digit(16);
            if (digit.is_none())
                return Err(error(start, "expected four hexadecimal digits"_str));
            value = value * 16 + digit->to_primitive();
            take();
        }
        return Ok(rstd::move(value));
    }
    auto trivia() -> Result<bool, Diagnostic> {
        const bool first = cursor_.position() == usize();
        bool newline = false;
        for (;;) {
            if (whitespace(peek())) {
                take();
                continue;
            }
            if (line_terminator(peek())) {
                newline = true;
                take();
                continue;
            }
            bool hashbang = cursor_.position() == usize() && peek() == '#' && peek(1) == '!';
            const bool html =
                !module_ &&
                ((peek() == '<' && peek(1) == '!' && peek(2) == '-' && peek(3) == '-') ||
                 ((first || newline) && peek() == '-' && peek(1) == '-' && peek(2) == '>'));
            if ((peek() == '/' && peek(1) == '/') || hashbang || html) {
                take();
                take();
                while (!cursor_.is_eof() && !line_terminator(peek()))
                    take();
                continue;
            }
            if (peek() == '/' && peek(1) == '*') {
                auto begin = cursor_.position();
                take();
                take();
                while (!(peek() == '*' && peek(1) == '/')) {
                    if (cursor_.is_eof())
                        return Err(error(begin, "unterminated comment"_str));
                    newline |= line_terminator(take());
                }
                take();
                take();
                continue;
            }
            return Ok(rstd::move(newline));
        }
    }
    auto identifier(bool private_name) -> Result<TokenData, Diagnostic> {
        auto begin = cursor_.position();
        if (private_name)
            take();
        const auto start = cursor_.position();
        Vec<u16> value;
        bool escaped = false, first = true;
        for (;;) {
            unsigned point = cp();
            if (point == '\\') {
                if (!escaped)
                    value.extend_from_slice(
                        source_.text().units().subslice(start, cursor_.position() - start));
                take();
                auto parsed = unicode_escape();
                if (parsed.is_err())
                    return Err(parsed.unwrap_err());
                point = parsed.unwrap();
                if (!(first ? unicode::identifier_start(point)
                            : unicode::identifier_continue(point)))
                    return Err(error(begin, "invalid identifier escape"_str));
                escaped = true;
            } else if (!(first ? unicode::identifier_start(point)
                               : unicode::identifier_continue(point))) {
                break;
            } else {
                (void)cursor_.advance(usize(point > 0xffff ? 2 : 1));
            }
            if (escaped)
                append(value, point);
            first = false;
        }
        if (first)
            return Err(error(begin, "expected identifier"_str));
        auto text = escaped ? JsString::from_units(rstd::move(value))
                            : source_.slice({start, cursor_.position()});
        if (private_name)
            return Ok(TokenData::PrivateIdentifier(rstd::move(text)));
        return Ok(TokenData::Identifier(rstd::move(text), escaped));
    }
    auto digits(String &output, unsigned radix, bool separators = true)
        -> Result<unsigned, Diagnostic> {
        unsigned count = 0;
        bool previous_digit = false;
        while (peek_digit(radix).is_some() || peek() == '_') {
            auto begin = cursor_.position();
            if (match('_')) {
                if (!separators || !previous_digit || peek_digit(radix).is_none())
                    return Err(error(begin, "invalid numeric separator"_str));
                previous_digit = false;
            } else {
                output.push_ascii(static_cast<char>(take()));
                ++count;
                previous_digit = true;
            }
        }
        return Ok(rstd::move(count));
    }
    auto numeric() -> Result<TokenData, Diagnostic> {
        auto begin = cursor_.position();
        String text;
        unsigned radix = 10;
        bool legacy = false, fraction = false, exponent = false;
        if (peek() == '0' && (peek(1) == 'x' || peek(1) == 'X' || peek(1) == 'b' ||
                              peek(1) == 'B' || peek(1) == 'o' || peek(1) == 'O')) {
            take();
            auto marker = take() | 0x20;
            radix = marker == 'x' ? 16 : marker == 'b' ? 2 : 8;
            auto count = digits(text, radix);
            if (count.is_err())
                return Err(count.unwrap_err());
            if (!count.unwrap())
                return Err(error(begin, "expected radix digits"_str));
        } else {
            bool leading_zero = peek() == '0';
            if (leading_zero) {
                text.push_ascii(static_cast<char>(take()));
                if (peek() == '_')
                    return Err(error(begin, "separator after leading zero"_str));
                legacy = peek_digit(10).is_some();
            }
            auto count = digits(text, 10, !legacy);
            if (count.is_err())
                return Err(count.unwrap_err());
            bool octal = legacy;
            for (auto c : text.as_str().bytes())
                if (c == u8('8') || c == u8('9'))
                    octal = false;
            if (!octal && match('.')) {
                fraction = true;
                text.push_ascii('.');
                auto part = digits(text, 10);
                if (part.is_err())
                    return Err(part.unwrap_err());
            }
            if (!octal && (peek() == 'e' || peek() == 'E')) {
                exponent = true;
                text.push_ascii(static_cast<char>(take()));
                if (peek() == '+' || peek() == '-')
                    text.push_ascii(static_cast<char>(take()));
                auto part = digits(text, 10);
                if (part.is_err())
                    return Err(part.unwrap_err());
                if (!part.unwrap())
                    return Err(error(begin, "expected exponent digits"_str));
            }
            if (octal)
                radix = 8;
        }
        bool bigint = match('n');
        if (bigint && (fraction || exponent || legacy))
            return Err(error(begin, "invalid BigInt literal"_str));
        if (unicode::identifier_start(cp()) || peek_digit(10).is_some() || peek() == '\\')
            return Err(error(begin, "invalid character after numeric literal"_str));
        if (bigint)
            return Ok(TokenData::BigInt(JsString::from_utf8(text.as_str()), radix));
        if (radix != 10)
            return Ok(TokenData::Number(number::radix_integer(text.as_str(), radix), legacy));
        auto value = number::decimal(text.as_str());
        if (value.is_err())
            return Err(error(begin, "invalid decimal literal"_str));
        return Ok(TokenData::Number(value.unwrap(), legacy));
    }
    auto escape(Vec<u16> &output, bool &legacy) -> Result<rstd::empty, Diagnostic> {
        auto begin = cursor_.position();
        if (cursor_.is_eof())
            return Err(error(begin, "unterminated escape"_str));
        if (peek() == 'u') {
            auto point = unicode_escape();
            if (point.is_err())
                return Err(point.unwrap_err());
            append(output, point.unwrap());
            return Ok(rstd::empty{});
        }
        auto c = take();
        if (line_terminator(c)) {
            if (c == '\r')
                match('\n');
            return Ok(rstd::empty{});
        }
        switch (c) {
        case 'b':
            c = '\b';
            break;
        case 'f':
            c = '\f';
            break;
        case 'n':
            c = '\n';
            break;
        case 'r':
            c = '\r';
            break;
        case 't':
            c = '\t';
            break;
        case 'v':
            c = '\v';
            break;
        case 'x': {
            c = 0;
            for (unsigned i = 0; i < 2; ++i) {
                auto digit = peek_digit(16);
                if (digit.is_none())
                    return Err(error(begin, "expected two hexadecimal digits"_str));
                c = c * 16 + digit->to_primitive();
                take();
            }
            break;
        }
        default:
            if (auto octal = rstd::try_from<u8>(c).ok().and_then(
                    [](u8 byte) { return digit_value(byte, u8(8)); })) {
                unsigned value = octal->to_primitive();
                unsigned limit = c <= '3' ? 3 : 2;
                legacy |= c != '0' || peek_digit(10).is_some();
                for (unsigned i = 1; i < limit; ++i) {
                    auto digit = peek_digit(8);
                    if (digit.is_none())
                        break;
                    value = value * 8 + digit->to_primitive();
                    take();
                }
                c = value;
            } else if (c == '8' || c == '9')
                legacy = true;
            break;
        }
        append(output, c);
        return Ok(rstd::empty{});
    }
    auto string() -> Result<TokenData, Diagnostic> {
        auto begin = cursor_.position();
        auto quote = take();
        Vec<u16> value;
        bool legacy = false;
        while (peek() != quote) {
            if (cursor_.is_eof() || peek() == '\r' || peek() == '\n')
                return Err(error(begin, "unterminated string"_str));
            if (match('\\')) {
                auto parsed = escape(value, legacy);
                if (parsed.is_err())
                    return Err(parsed.unwrap_err());
            } else
                append(value, take());
        }
        take();
        return Ok(TokenData::String(JsString::from_units(rstd::move(value)), legacy));
    }
    auto template_(bool head, usize begin) -> Result<TokenData, Diagnostic> {
        Vec<u16> raw, cooked;
        bool valid = true;
        while (true) {
            if (cursor_.is_eof())
                return Err(error(begin, "unterminated template"_str));
            if (peek() == '`' || (peek() == '$' && peek(1) == '{')) {
                bool tail = take() == '`';
                if (!tail)
                    take();
                Option<JsString> value =
                    valid ? Some(JsString::from_units(rstd::move(cooked))) : None<JsString>();
                return Ok(TokenData::Template(JsString::from_units(rstd::move(raw)),
                                              rstd::move(value), head, tail));
            }
            auto start = cursor_.position();
            if (match('\\')) {
                bool legacy = false;
                auto result = escape(cooked, legacy);
                valid &= result.is_ok() && !legacy;
            } else {
                auto c = take();
                if (c == '\r') {
                    match('\n');
                    c = '\n';
                }
                append(cooked, c);
            }
            for (auto i = start; i < cursor_.position(); ++i) {
                auto c = source_.text().at(i).to_primitive();
                if (c == '\r') {
                    if (i + usize(1) < cursor_.position() &&
                        source_.text().at(i + usize(1)) == u16('\n'))
                        ++i;
                    c = '\n';
                }
                append(raw, c);
            }
        }
    }
    auto regexp() -> Result<TokenData, Diagnostic> {
        auto begin = cursor_.position();
        take();
        Vec<u16> pattern, flags;
        bool character_class = false;
        while (true) {
            if (cursor_.is_eof() || line_terminator(peek()))
                return Err(error(begin, "unterminated regular expression"_str));
            if (peek() == '/' && !character_class) {
                take();
                break;
            }
            auto c = take();
            append(pattern, c);
            if (c == '\\') {
                if (cursor_.is_eof() || line_terminator(peek()))
                    return Err(error(begin, "unterminated regular expression escape"_str));
                append(pattern, take());
            } else if (c == '[')
                character_class = true;
            else if (c == ']')
                character_class = false;
        }
        while (unicode::identifier_continue(cp()))
            append(flags, take_cp());
        return Ok(TokenData::RegExp(JsString::from_units(rstd::move(pattern)),
                                    JsString::from_units(rstd::move(flags))));
    }
    auto jsx_entity() -> unsigned {
        // Leave unrecognized references as literal text, starting with the consumed '&'.
        auto start = cursor_.checkpoint();
        if (match('#')) {
            unsigned radix = match('x') || match('X') ? 16 : 10;
            unsigned point = 0;
            auto first = cursor_.position();
            while (auto digit = peek_digit(radix)) {
                point = point * radix + digit->to_primitive();
                take();
                if (point > 0x10ffff)
                    break;
            }
            if (first != cursor_.position() && point <= 0x10ffff && match(';'))
                return point;
        } else {
            struct Named {
                ref<str> name;
                unsigned point;
            };
            static constexpr Named names[] = {{"amp;"_str, '&'},   {"lt;"_str, '<'},
                                              {"gt;"_str, '>'},    {"quot;"_str, '"'},
                                              {"apos;"_str, '\''}, {"nbsp;"_str, 0xa0}};
            for (auto &entry : names) {
                unsigned index = 0;
                for (auto byte : entry.name.as_bytes()) {
                    if (peek(index) != byte.to_primitive())
                        break;
                    ++index;
                }
                if (usize(index) == entry.name.len()) {
                    (void)cursor_.advance(usize(index));
                    return entry.point;
                }
            }
        }
        cursor_.rewind(start);
        return '&';
    }
    auto jsx_text(unsigned quote = 0) -> Result<TokenData, Diagnostic> {
        auto begin = cursor_.position();
        Vec<u16> value;
        bool indent = false;
        usize spaces{};
        if (quote)
            take();
        while (!cursor_.is_eof()) {
            auto ch = peek();
            if (quote) {
                if (ch == quote)
                    break;
            } else {
                if (ch == '<' || ch == '{')
                    break;
                if (ch == '}' || ch == '>')
                    return Err(error(cursor_.position(), "unescaped JSX text delimiter"_str));
                if (ch == '\r' || ch == '\n') {
                    take();
                    indent = true;
                    spaces = value.is_empty() ? usize() : usize(1);
                    continue;
                }
                if (ch == ' ' || ch == '\t') {
                    take();
                    if (!indent)
                        ++spaces;
                    continue;
                }
                indent = false;
                while (spaces != usize()) {
                    value.push(u16(' '));
                    --spaces;
                }
            }
            take();
            append(value, ch == '&' ? jsx_entity() : ch);
        }
        if (quote && !match(quote))
            return Err(error(begin, "unterminated JSX attribute string"_str));
        if (!indent)
            for (usize i{}; i < spaces; ++i)
                value.push(u16(' '));
        return Ok(TokenData::String(JsString::from_units(rstd::move(value)), false));
    }
    auto jsx_tag() -> Result<TokenData, Diagnostic> {
        if (match('>'))
            return Ok(TokenData::Punctuator(Punctuator::Greater));
        if (peek() == '"' || peek() == '\'')
            return jsx_text(peek());
        if (!unicode::identifier_start(cp()))
            return punctuator();
        auto begin = cursor_.position();
        take_cp();
        while (unicode::identifier_continue(cp()) || peek() == '-')
            take_cp();
        return Ok(TokenData::Identifier(source_.slice({begin, cursor_.position()}), false));
    }
    auto punctuator() -> Result<TokenData, Diagnostic>;

  public:
    explicit Lexer(const Source &source, bool module = false)
        : source_(source), cursor_(Input<u16>(source.text().units())), module_(module) {}

    Lexer(Source &&, bool = false) = delete;

    static auto requires_separator(unsigned last, unsigned next) -> bool;

    auto checkpoint() const -> Cursor<u16>::checkpoint_type { return cursor_.checkpoint(); }
    void rewind(Cursor<u16>::checkpoint_type point) { cursor_.rewind(point); }

    auto continue_template(const Token &closing) -> Result<Token, Diagnostic> {
        if (!closing.data.is_Punctuator() ||
            closing.data.as_Punctuator().value != Punctuator::RightBrace ||
            closing.span.end != cursor_.position())
            return Err(error(cursor_.position(), "invalid template continuation"_str));
        auto data = template_(false, closing.span.begin);
        if (data.is_err())
            return Err(data.unwrap_err());
        return Ok(Token{{closing.span.begin, cursor_.position()}, false, data.unwrap()});
    }

    auto next(LexicalGoal goal = LexicalGoal::Div) -> Result<Token, Diagnostic> {
        auto trivia_result =
            goal == LexicalGoal::JSXChild ? Result<bool, Diagnostic>(Ok(false)) : trivia();
        if (trivia_result.is_err())
            return Err(trivia_result.unwrap_err());
        bool newline = trivia_result.unwrap();
        auto begin = cursor_.position();
        auto scan = [&]() -> Result<TokenData, Diagnostic> {
            if (cursor_.is_eof())
                return Ok(TokenData::End());
            if (goal == LexicalGoal::JSXChild) {
                if (match('<'))
                    return Ok(TokenData::Punctuator(Punctuator::Less));
                if (match('{'))
                    return Ok(TokenData::Punctuator(Punctuator::LeftBrace));
                return jsx_text();
            }
            if (goal == LexicalGoal::JSXTag)
                return jsx_tag();
            if (goal == LexicalGoal::Type && match('>'))
                return Ok(TokenData::Punctuator(Punctuator::Greater));
            if (unicode::identifier_start(cp()) || peek() == '\\')
                return identifier(false);
            if (peek() == '#')
                return identifier(true);
            if (peek_digit(10).is_some() || (peek() == '.' && peek_digit(10, 1).is_some()))
                return numeric();
            if (peek() == '\'' || peek() == '"')
                return string();
            if (peek() == '`') {
                take();
                return template_(true, begin);
            }
            if (peek() == '}' &&
                (goal == LexicalGoal::TemplateTail || goal == LexicalGoal::RegExpOrTemplateTail)) {
                take();
                return template_(false, begin);
            }
            if (peek() == '/' &&
                (goal == LexicalGoal::RegExp || goal == LexicalGoal::RegExpOrTemplateTail))
                return regexp();
            return punctuator();
        };
        auto result = scan();
        if (result.is_err())
            return Err(result.unwrap_err());
        return Ok(Token{{begin, cursor_.position()}, newline, result.unwrap()});
    }
};

} // namespace vecjs

namespace vecjs {
struct PunctuatorTable {
    struct Entry {
        ref<str> text;
        Punctuator kind;
    };
    static constexpr Entry entries[] = {
        {">>>="_str, Punctuator::UnsignedRightShiftAssign},
        {"==="_str, Punctuator::StrictEqual},
        {"!=="_str, Punctuator::StrictNotEqual},
        {"**="_str, Punctuator::PowerAssign},
        {"<<="_str, Punctuator::LeftShiftAssign},
        {">>="_str, Punctuator::RightShiftAssign},
        {">>>"_str, Punctuator::UnsignedRightShift},
        {"&&="_str, Punctuator::AndAssign},
        {"||="_str, Punctuator::OrAssign},
        {"??="_str, Punctuator::NullishAssign},
        {"..."_str, Punctuator::Spread},
        {"=>"_str, Punctuator::Arrow},
        {"=="_str, Punctuator::Equal},
        {"!="_str, Punctuator::NotEqual},
        {"<="_str, Punctuator::LessEqual},
        {">="_str, Punctuator::GreaterEqual},
        {"++"_str, Punctuator::Increment},
        {"--"_str, Punctuator::Decrement},
        {"**"_str, Punctuator::Power},
        {"<<"_str, Punctuator::LeftShift},
        {">>"_str, Punctuator::RightShift},
        {"&&"_str, Punctuator::And},
        {"||"_str, Punctuator::Or},
        {"??"_str, Punctuator::Nullish},
        {"+="_str, Punctuator::PlusAssign},
        {"-="_str, Punctuator::MinusAssign},
        {"*="_str, Punctuator::StarAssign},
        {"/="_str, Punctuator::SlashAssign},
        {"%="_str, Punctuator::PercentAssign},
        {"&="_str, Punctuator::BitAndAssign},
        {"|="_str, Punctuator::BitOrAssign},
        {"^="_str, Punctuator::BitXorAssign},
        {"?."_str, Punctuator::OptionalChain},
        {"{"_str, Punctuator::LeftBrace},
        {"}"_str, Punctuator::RightBrace},
        {"("_str, Punctuator::LeftParen},
        {")"_str, Punctuator::RightParen},
        {"["_str, Punctuator::LeftBracket},
        {"]"_str, Punctuator::RightBracket},
        {"."_str, Punctuator::Dot},
        {"@"_str, Punctuator::At},
        {";"_str, Punctuator::Semicolon},
        {","_str, Punctuator::Comma},
        {"<"_str, Punctuator::Less},
        {">"_str, Punctuator::Greater},
        {"+"_str, Punctuator::Plus},
        {"-"_str, Punctuator::Minus},
        {"*"_str, Punctuator::Star},
        {"/"_str, Punctuator::Slash},
        {"%"_str, Punctuator::Percent},
        {"&"_str, Punctuator::BitAnd},
        {"|"_str, Punctuator::BitOr},
        {"^"_str, Punctuator::BitXor},
        {"~"_str, Punctuator::BitNot},
        {"!"_str, Punctuator::Not},
        {"?"_str, Punctuator::Question},
        {":"_str, Punctuator::Colon},
        {"="_str, Punctuator::Assign},
    };
    static constexpr auto by_initial = [] {
        constexpr auto count = sizeof(entries) / sizeof(entries[0]);
        struct Index {
            unsigned first[128]{};
            unsigned next[count]{};
        } index;
        // Build one-based chains in reverse to keep longer spellings first.
        for (auto i = count; i; --i) {
            const auto initial = entries[i - 1].text[usize()].to_primitive();
            index.next[i - 1] = index.first[initial];
            index.first[initial] = static_cast<unsigned>(i);
        }
        return index;
    }();
};

auto Lexer::requires_separator(unsigned last, unsigned next) -> bool {
    auto word = [](unsigned c) {
        return c >= 128 || c == '$' || c == '_' || c == '\\' || (c >= '0' && c <= '9') ||
               (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
    };
    // Identifiers may end in a Unicode escape, numbers in '.', and regexps in '/'.
    if ((word(last) || last == '}' || last == '.' || last == '/') && word(next))
        return true;
    if ((last >= '0' && last <= '9' && next == '.') ||
        (last == '/' && (next == '/' || next == '*')))
        return true;
    const auto &index = PunctuatorTable::by_initial;
    for (auto i = last < 128 ? index.first[last] : 0; i; i = index.next[i - 1]) {
        auto text = PunctuatorTable::entries[i - 1].text;
        if (text.size() > usize(1) && text[usize(1)].to_primitive() == next)
            return true;
    }
    return (last == '<' && next == '!') || (last == '!' && next == '-') ||
           (last == '-' && next == '>');
}

auto Lexer::punctuator() -> Result<TokenData, Diagnostic> {
    const auto &entries = PunctuatorTable::entries;
    const auto &by_initial = PunctuatorTable::by_initial;
    const auto initial = peek();
    for (auto i = initial < 128 ? by_initial.first[initial] : 0; i; i = by_initial.next[i - 1]) {
        const auto &entry = entries[i - 1];
        const auto length = entry.text.size();
        usize n(1);
        while (n < length &&
               peek(static_cast<unsigned>(n.to_primitive())) == entry.text[n].to_primitive())
            ++n;
        if (n != length || (entry.kind == Punctuator::OptionalChain && peek_digit(10, 2).is_some()))
            continue;
        (void)cursor_.advance(length);
        return Ok(TokenData::Punctuator(entry.kind));
    }
    auto begin = cursor_.position();
    take();
    return Err(error(begin, "unexpected source character"_str));
}
} // namespace vecjs
