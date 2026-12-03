module;
#include <rstd/macro.hpp>

export module vecjs:parse.regexp;
export import :core.regexp.flags;
export import :core.unicode.query;
import rstd;
using rstd::ascii::digit_value;
using rstd::ascii::is_alpha;
using rstd::ascii::is_digit;
using rstd::collections::HashMap;
using namespace rstd::prelude;

export namespace vecjs::regexp {
enum class PatternErrorKind { Invalid, Unsupported, Limit };
struct PatternError {
    PatternErrorKind kind;
    usize position;
};
enum class NodeKind {
    Empty,
    Literal,
    CharacterClass,
    Any,
    Start,
    End,
    WordBoundary,
    NotWordBoundary,
    PositiveLookahead,
    NegativeLookahead,
    PositiveLookbehind,
    NegativeLookbehind,
    Concatenate,
    Alternate,
    Repeat,
    Capture,
    Backreference,
    NamedBackreference
};
struct NamedCapture {
    JsString name;
    unsigned capture;
    usize node;
};
struct NamedReference {
    JsString name;
    Vec<unsigned> captures;
};
enum class ClassAtomKind {
    Range,
    Digit,
    NotDigit,
    Word,
    NotWord,
    Space,
    NotSpace,
    Property,
    NotProperty,
    StringProperty
};
struct ClassAtom {
    ClassAtomKind kind{ClassAtomKind::Range};
    u32 begin{};
    u32 end{};
    unicode::RegExpProperty property{};
};
struct CharacterClass {
    bool inverted{};
    Vec<ClassAtom> atoms;
    Option<usize> expression;
    usize maximum_length{usize(1)};
};
enum class ClassSetKind { Empty, Atom, String, Union, Intersection, Subtraction, Complement };
struct ClassSetNode {
    ClassSetKind kind;
    ClassAtom atom;
    Vec<u32> string;
    usize left{};
    usize right{};
    usize maximum_length{};
    bool contains_strings{};
    explicit ClassSetNode(ClassSetKind value) : kind(value) {}
};
struct MatchFlags {
    bool ignore_case{};
    bool multiline{};
    bool dot_all{};
};
struct Node {
    NodeKind kind;
    u32 value{};
    usize left{};
    usize right{};
    unsigned minimum{};
    unsigned maximum{};
    bool unbounded{};
    bool greedy{true};
    unsigned capture{};
    unsigned first_capture{};
    unsigned last_capture{};
    MatchFlags match_flags{};
};
class Program {
    friend class PatternParser;

    JsString source_;
    Flags flags_;
    Vec<Node> nodes_;
    Vec<CharacterClass> classes_;
    Vec<ClassSetNode> class_sets_;
    Vec<NamedCapture> names_;
    Vec<NamedReference> references_;
    usize root_;
    unsigned capture_count_{};
    HashMap<u32, usize> minimum_literal_counts_;

  public:
    Program(JsString source, Flags flags, Vec<Node> nodes, Vec<CharacterClass> classes,
            Vec<ClassSetNode> class_sets, Vec<NamedCapture> names, Vec<NamedReference> references,
            usize root, unsigned capture_count)
        : source_(rstd::move(source)), flags_(rstd::move(flags)), nodes_(rstd::move(nodes)),
          classes_(rstd::move(classes)), class_sets_(rstd::move(class_sets)),
          names_(rstd::move(names)), references_(rstd::move(references)), root_(root),
          capture_count_(capture_count) {}
    auto source() const -> const JsString & { return source_; }
    auto flags() const -> const Flags & { return flags_; }
    auto root() const -> usize { return root_; }
    auto capture_count() const -> unsigned { return capture_count_; }
    auto node(usize index) const -> const Node & { return nodes_[index]; }
    auto character_class(usize index) const -> const CharacterClass & { return classes_[index]; }
    auto class_set(usize index) const -> const ClassSetNode & { return class_sets_[index]; }
    auto named_captures() const -> slice<NamedCapture> { return names_.as_slice(); }
    auto named_reference(usize index) const -> const NamedReference & { return references_[index]; }
    auto minimum_literal_counts() const -> const HashMap<u32, usize> & {
        return minimum_literal_counts_;
    }
};
} // namespace vecjs::regexp

namespace vecjs::regexp {
class PatternParser {
    struct Parent {
        usize node;
        bool right;
    };
    struct BracedQuantifier {
        usize minimum_begin;
        usize minimum_end;
        usize maximum_begin;
        usize maximum_end;
        usize end;
        bool unbounded;
    };
    Vec<CodePoint> input_;
    usize position_{};
    Vec<Node> nodes_;
    Vec<CharacterClass> classes_;
    Vec<ClassSetNode> class_sets_;
    Vec<NamedCapture> names_;
    Vec<NamedReference> references_;
    Flags flags_;
    MatchFlags match_flags_;
    unsigned capture_count_{};
    unsigned total_captures_{};
    bool has_named_captures_{};
    unsigned depth_{};

    auto at_end() const -> bool { return position_ == input_.len(); }
    auto peek() const -> unsigned {
        return at_end() ? 0xffffffffu : input_[position_].value.to_primitive();
    }
    auto take() -> unsigned {
        auto value = peek();
        ++position_;
        return value;
    }
    auto at(usize index) const -> unsigned {
        return index < input_.len() ? input_[index].value.to_primitive() : 0xffffffffu;
    }
    auto peek_digit(unsigned radix) const -> Option<u8> {
        return rstd::try_from<u8>(peek()).ok().and_then(
            [radix](u8 byte) { return digit_value(byte, u8(radix)); });
    }
    static auto modifier_bit(unsigned cp) -> unsigned {
        return cp == 'i' ? 1u : cp == 'm' ? 2u : cp == 's' ? 4u : 0u;
    }
    auto count_captures() -> unsigned {
        unsigned count = 0;
        bool in_class = false;
        for (usize index{}; index < input_.len(); ++index) {
            unsigned cp = at(index);
            if (cp == '\\') {
                if (index + usize(1) < input_.len())
                    ++index;
            } else if (in_class) {
                if (cp == ']')
                    in_class = false;
            } else if (cp == '[') {
                in_class = true;
            } else if (cp == '(') {
                bool named = at(index + usize(1)) == '?' && at(index + usize(2)) == '<' &&
                             at(index + usize(3)) != '=' && at(index + usize(3)) != '!';
                has_named_captures_ |= named;
                if ((at(index + usize(1)) != '?' || named) && count < 4097)
                    ++count;
            }
        }
        return count;
    }
    auto braced_quantifier(usize begin) const -> Option<BracedQuantifier> {
        if (at(begin) != '{' ||
            !rstd::try_from<u8>(at(begin + usize(1))).ok().is_some_and(is_digit))
            return None<BracedQuantifier>();
        auto index = begin + usize(1);
        auto minimum_begin = index;
        while (rstd::try_from<u8>(at(index)).ok().is_some_and(is_digit))
            ++index;
        auto minimum_end = index;
        if (at(index) == '}')
            return Some(BracedQuantifier{minimum_begin, minimum_end, minimum_begin, minimum_end,
                                         index + usize(1), false});
        if (at(index) != ',')
            return None<BracedQuantifier>();
        ++index;
        if (at(index) == '}')
            return Some(
                BracedQuantifier{minimum_begin, minimum_end, index, index, index + usize(1), true});
        if (!rstd::try_from<u8>(at(index)).ok().is_some_and(is_digit))
            return None<BracedQuantifier>();
        auto maximum_begin = index;
        while (rstd::try_from<u8>(at(index)).ok().is_some_and(is_digit))
            ++index;
        if (at(index) != '}')
            return None<BracedQuantifier>();
        return Some(BracedQuantifier{minimum_begin, minimum_end, maximum_begin, index,
                                     index + usize(1), false});
    }
    auto decimal(usize begin, usize end) const -> Result<unsigned, PatternError> {
        unsigned value = 0;
        for (auto index = begin; index < end; ++index) {
            unsigned digit = at(index) - '0';
            if (value > (~0u - digit) / 10)
                return Err(PatternError{PatternErrorKind::Limit, input_[begin].begin});
            value = value * 10 + digit;
        }
        return Ok(value);
    }
    auto decimal_greater(usize left_begin, usize left_end, usize right_begin, usize right_end) const
        -> bool {
        while (left_begin < left_end && at(left_begin) == '0')
            ++left_begin;
        while (right_begin < right_end && at(right_begin) == '0')
            ++right_begin;
        auto left_length = left_end - left_begin;
        auto right_length = right_end - right_begin;
        if (left_length != right_length)
            return left_length > right_length;
        for (usize index{}; index < left_length; ++index) {
            unsigned left = at(left_begin + index);
            unsigned right = at(right_begin + index);
            if (left != right)
                return left > right;
        }
        return false;
    }
    auto error(PatternErrorKind kind) const -> PatternError {
        return {kind, at_end() ? (input_.is_empty() ? usize() : input_[input_.len() - usize(1)].end)
                               : input_[position_].begin};
    }
    auto add(Node node) -> Result<usize, PatternError> {
        if (nodes_.len() >= usize(4096))
            return Err(error(PatternErrorKind::Limit));
        node.match_flags = match_flags_;
        auto index = nodes_.len();
        nodes_.push(rstd::move(node));
        return Ok(index);
    }
    static auto character(unsigned cp) -> ClassAtom {
        return {ClassAtomKind::Range, u32(cp), u32(cp)};
    }
    auto escaped_atom(bool in_class, bool force_unicode = false)
        -> Result<ClassAtom, PatternError> {
        bool unicode_mode = flags_.unicode_mode() || force_unicode;
        take();
        if (at_end())
            return Err(error(PatternErrorKind::Invalid));
        unsigned cp = take();
        switch (cp) {
        case 'd':
            return Ok(ClassAtom{ClassAtomKind::Digit});
        case 'D':
            return Ok(ClassAtom{ClassAtomKind::NotDigit});
        case 'w':
            return Ok(ClassAtom{ClassAtomKind::Word});
        case 'W':
            return Ok(ClassAtom{ClassAtomKind::NotWord});
        case 's':
            return Ok(ClassAtom{ClassAtomKind::Space});
        case 'S':
            return Ok(ClassAtom{ClassAtomKind::NotSpace});
        case 'p':
        case 'P': {
            if (!unicode_mode)
                break;
            if (peek() != '{')
                return Err(error(PatternErrorKind::Invalid));
            take();
            Vec<u16> name;
            Vec<u16> value;
            bool explicit_value = false;
            while (!at_end() && peek() != '}') {
                unsigned next = take();
                if (next == '=') {
                    if (explicit_value || name.is_empty())
                        return Err(error(PatternErrorKind::Invalid));
                    explicit_value = true;
                    continue;
                }
                if (!rstd::try_from<u8>(next).ok().is_some_and(is_alpha) && next != '_' &&
                    (!explicit_value || !rstd::try_from<u8>(next).ok().is_some_and(is_digit)))
                    return Err(error(PatternErrorKind::Invalid));
                auto &part = explicit_value ? value : name;
                if (part.len() >= usize(256))
                    return Err(error(PatternErrorKind::Limit));
                part.push(u16(next));
            }
            if (peek() != '}' || name.is_empty() || (explicit_value && value.is_empty()))
                return Err(error(PatternErrorKind::Invalid));
            take();
            auto property =
                unicode::regexp_property(name.as_slice(), value.as_slice(), explicit_value);
            if (property.is_none())
                return Err(error(PatternErrorKind::Invalid));
            if (property->strings && (!flags_.contains('v') || cp == 'P'))
                return Err(error(PatternErrorKind::Invalid));
            ClassAtom atom{property->strings ? ClassAtomKind::StringProperty
                           : cp == 'p'       ? ClassAtomKind::Property
                                             : ClassAtomKind::NotProperty};
            atom.property = *property;
            return Ok(atom);
        }
        case 'b':
            if (!in_class)
                return Err(error(PatternErrorKind::Unsupported));
            cp = 8;
            break;
        case 'c': {
            unsigned letter = peek();
            if (!rstd::try_from<u8>(letter).ok().is_some_and(is_alpha) &&
                !(in_class && !unicode_mode &&
                  (rstd::try_from<u8>(letter).ok().is_some_and(is_digit) || letter == '_')))
                return Err(error(PatternErrorKind::Invalid));
            cp = take() & 31;
            break;
        }
        case 'B':
            if (!in_class)
                return Err(error(PatternErrorKind::Unsupported));
            if (unicode_mode)
                return Err(error(PatternErrorKind::Invalid));
            break;
        case 'n':
            cp = '\n';
            break;
        case 'r':
            cp = '\r';
            break;
        case 't':
            cp = '\t';
            break;
        case 'v':
            cp = '\v';
            break;
        case 'f':
            cp = '\f';
            break;
        case '0':
            if (unicode_mode && rstd::try_from<u8>(peek()).ok().is_some_and(is_digit))
                return Err(error(PatternErrorKind::Invalid));
            cp = 0;
            if (unicode_mode)
                break;
            for (unsigned index = 0; index < 2; ++index) {
                auto digit = peek_digit(8);
                if (digit.is_none())
                    break;
                cp = cp * 8 + digit->to_primitive();
                take();
            }
            break;
        case '1':
        case '2':
        case '3':
        case '4':
        case '5':
        case '6':
        case '7': {
            if (unicode_mode)
                return Err(error(PatternErrorKind::Invalid));
            unsigned remaining = cp <= '3' ? 2 : 1;
            cp -= '0';
            while (remaining) {
                auto digit = peek_digit(8);
                if (digit.is_none())
                    break;
                cp = cp * 8 + digit->to_primitive();
                take();
                --remaining;
            }
            break;
        }
        case '8':
        case '9':
            if (unicode_mode)
                return Err(error(PatternErrorKind::Invalid));
            break;
        case 'x':
        case 'u': {
            if (cp == 'u' && peek() == '{') {
                if (!unicode_mode)
                    return Ok(character('u'));
                take();
                unsigned value = 0;
                bool has_digit = false;
                while (auto digit = peek_digit(16)) {
                    auto numeric = digit->to_primitive();
                    if (value > (0x10ffffu - numeric) / 16)
                        return Err(error(PatternErrorKind::Invalid));
                    value = value * 16 + numeric;
                    has_digit = true;
                    take();
                }
                if (!has_digit || peek() != '}')
                    return Err(error(PatternErrorKind::Invalid));
                take();
                return Ok(character(value));
            }
            bool unicode_escape = cp == 'u';
            unsigned digits = unicode_escape ? 4 : 2;
            unsigned value = 0;
            auto digits_begin = position_;
            for (unsigned index = 0; index < digits; ++index) {
                auto digit = peek_digit(16);
                if (digit.is_none()) {
                    if (unicode_mode)
                        return Err(error(PatternErrorKind::Invalid));
                    position_ = digits_begin;
                    return Ok(character(cp));
                }
                value = (value << 4) | digit->to_primitive();
                take();
            }
            if (unicode_escape && unicode_mode && value >= 0xd800 && value <= 0xdbff &&
                position_ + usize(6) <= input_.len() &&
                input_[position_].value.to_primitive() == '\\' &&
                input_[position_ + usize(1)].value.to_primitive() == 'u') {
                unsigned trail = 0;
                bool valid = true;
                for (unsigned index = 0; index < 4; ++index) {
                    auto digit = rstd::try_from<u8>(input_[position_ + usize(index + 2)].value)
                                     .ok()
                                     .and_then([](u8 byte) { return digit_value(byte, u8(16)); });
                    if (digit.is_none()) {
                        valid = false;
                        break;
                    }
                    trail = (trail << 4) | digit->to_primitive();
                }
                if (valid && trail >= 0xdc00 && trail <= 0xdfff) {
                    position_ += usize(6);
                    value = 0x10000 + ((value - 0xd800) << 10) + trail - 0xdc00;
                }
            }
            cp = value;
            break;
        }
        case '\\':
        case '/':
        case '^':
        case '$':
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
            break;
        case '-':
            if (unicode_mode && !in_class)
                return Err(error(PatternErrorKind::Invalid));
            break;
        default:
            if (unicode_mode) {
                return Err(error(PatternErrorKind::Invalid));
            }
            if (cp == 'k' && has_named_captures_)
                return Err(error(PatternErrorKind::Invalid));
        }
        return Ok(character(cp));
    }
    auto group_name() -> Result<JsString, PatternError> {
        if (peek() != '<')
            return Err(error(PatternErrorKind::Invalid));
        take();
        Vec<u16> units;
        bool first = true;
        while (!at_end() && peek() != '>') {
            unsigned cp;
            if (peek() == '\\') {
                if (at(position_ + usize(1)) != 'u')
                    return Err(error(PatternErrorKind::Invalid));
                auto begin = position_;
                auto escaped = rstd_try(escaped_atom(false, true));
                if (position_ == begin + usize(2) || escaped.kind != ClassAtomKind::Range)
                    return Err(error(PatternErrorKind::Invalid));
                cp = escaped.begin.to_primitive();
            } else {
                cp = take();
                if (cp >= 0xd800 && cp <= 0xdbff && peek() >= 0xdc00 && peek() <= 0xdfff)
                    cp = 0x10000 + ((cp - 0xd800) << 10) + take() - 0xdc00;
            }
            if (!(first ? unicode::identifier_start(cp) : unicode::identifier_continue(cp)))
                return Err(error(PatternErrorKind::Invalid));
            JsString::append_code_point(units, cp);
            first = false;
        }
        if (first || peek() != '>')
            return Err(error(PatternErrorKind::Invalid));
        take();
        return Ok(JsString::from_units(rstd::move(units)));
    }
    auto escape() -> Result<usize, PatternError> {
        if (at(position_) == '\\' && at(position_ + usize(1)) == 'c' &&
            !rstd::try_from<u8>(at(position_ + usize(2))).ok().is_some_and(is_alpha) &&
            !flags_.unicode_mode()) {
            take();
            return add(Node{NodeKind::Literal, u32('\\')});
        }
        if (at(position_) == '\\' &&
            (at(position_ + usize(1)) == 'b' || at(position_ + usize(1)) == 'B')) {
            take();
            unsigned boundary = take();
            return add(Node{boundary == 'b' ? NodeKind::WordBoundary : NodeKind::NotWordBoundary});
        }
        if (at(position_) == '\\' && at(position_ + usize(1)) == 'k') {
            if (has_named_captures_) {
                take();
                take();
                auto name = rstd_try(group_name());
                auto reference = references_.len();
                references_.push(NamedReference{rstd::move(name), {}});
                Node node{NodeKind::NamedBackreference};
                node.left = reference;
                return add(rstd::move(node));
            }
            if (flags_.unicode_mode())
                return Err(error(PatternErrorKind::Invalid));
            take();
            take();
            return add(Node{NodeKind::Literal, u32('k')});
        }
        if (at(position_) == '\\' && at(position_ + usize(1)) >= '1' &&
            at(position_ + usize(1)) <= '9') {
            auto cursor = position_ + usize(1);
            unsigned reference = 0;
            while (rstd::try_from<u8>(at(cursor)).ok().is_some_and(is_digit)) {
                if (reference <= total_captures_) {
                    rstd::uint64_t next = rstd::uint64_t(reference) * 10 + at(cursor) - '0';
                    reference =
                        next > total_captures_ ? total_captures_ + 1 : static_cast<unsigned>(next);
                }
                ++cursor;
            }
            if (reference <= total_captures_) {
                position_ = cursor;
                Node node{NodeKind::Backreference};
                node.capture = reference;
                return add(rstd::move(node));
            }
            if (flags_.unicode_mode())
                return Err(error(PatternErrorKind::Invalid));
        }
        auto escaped = rstd_try(escaped_atom(false));
        if (escaped.kind == ClassAtomKind::Range)
            return add(Node{NodeKind::Literal, escaped.begin});
        if (classes_.len() >= usize(4096))
            return Err(error(PatternErrorKind::Limit));
        CharacterClass set;
        if (flags_.contains('v')) {
            auto expression = rstd_try(class_set_atom(rstd::move(escaped)));
            set.expression = Some(expression);
            set.maximum_length = class_sets_[expression].maximum_length;
        } else {
            set.atoms.push(rstd::move(escaped));
        }
        auto index = classes_.len();
        classes_.push(rstd::move(set));
        Node node{NodeKind::CharacterClass};
        node.left = index;
        return add(rstd::move(node));
    }
    auto class_atom() -> Result<ClassAtom, PatternError> {
        if (at_end() || peek() == ']')
            return Err(error(PatternErrorKind::Invalid));
        if (peek() == '\\' && at(position_ + usize(1)) == 'c' &&
            !rstd::try_from<u8>(at(position_ + usize(2))).ok().is_some_and(is_alpha) &&
            !rstd::try_from<u8>(at(position_ + usize(2))).ok().is_some_and(is_digit) &&
            at(position_ + usize(2)) != '_' && !flags_.unicode_mode()) {
            take();
            return Ok(character('\\'));
        }
        if (peek() == '\\')
            return escaped_atom(true);
        return Ok(character(take()));
    }
    auto add_class_set(ClassSetNode node) -> Result<usize, PatternError> {
        if (class_sets_.len() >= usize(4096))
            return Err(error(PatternErrorKind::Limit));
        auto index = class_sets_.len();
        class_sets_.push(rstd::move(node));
        return Ok(index);
    }
    auto class_set_atom(ClassAtom atom) -> Result<usize, PatternError> {
        ClassSetNode node{ClassSetKind::Atom};
        node.atom = rstd::move(atom);
        node.maximum_length =
            node.atom.kind == ClassAtomKind::StringProperty
                ? usize(unicode::regexp_property_maximum_length(node.atom.property))
                : usize(1);
        node.contains_strings = node.maximum_length > usize(1);
        return add_class_set(rstd::move(node));
    }
    auto class_set_combine(ClassSetKind kind, usize left, usize right)
        -> Result<usize, PatternError> {
        ClassSetNode node{kind};
        node.left = left;
        node.right = right;
        auto lhs = class_sets_[left].maximum_length;
        auto rhs = class_sets_[right].maximum_length;
        node.maximum_length = kind == ClassSetKind::Intersection  ? (lhs < rhs ? lhs : rhs)
                              : kind == ClassSetKind::Subtraction ? lhs
                                                                  : (lhs > rhs ? lhs : rhs);
        node.contains_strings =
            kind == ClassSetKind::Intersection
                ? class_sets_[left].contains_strings && class_sets_[right].contains_strings
            : kind == ClassSetKind::Subtraction
                ? class_sets_[left].contains_strings
                : class_sets_[left].contains_strings || class_sets_[right].contains_strings;
        return add_class_set(rstd::move(node));
    }
    static auto class_set_syntax(unsigned cp) -> bool {
        switch (cp) {
        case '(':
        case ')':
        case '[':
        case ']':
        case '{':
        case '}':
        case '/':
        case '-':
        case '\\':
        case '|':
            return true;
        default:
            return false;
        }
    }
    static auto class_set_reserved(unsigned cp) -> bool {
        switch (cp) {
        case '&':
        case '-':
        case '!':
        case '#':
        case '%':
        case ',':
        case ':':
        case ';':
        case '<':
        case '=':
        case '>':
        case '@':
        case '`':
        case '~':
            return true;
        default:
            return false;
        }
    }
    static auto class_set_double(unsigned cp) -> bool {
        switch (cp) {
        case '&':
        case '!':
        case '#':
        case '$':
        case '%':
        case '*':
        case '+':
        case ',':
        case '.':
        case ':':
        case ';':
        case '<':
        case '=':
        case '>':
        case '?':
        case '@':
        case '^':
        case '`':
        case '~':
            return true;
        default:
            return false;
        }
    }
    auto class_set_character() -> Result<unsigned, PatternError> {
        if (at_end())
            return Err(error(PatternErrorKind::Invalid));
        if (peek() == '\\') {
            unsigned next = at(position_ + usize(1));
            if (class_set_reserved(next)) {
                take();
                take();
                return Ok(next);
            }
            auto atom = rstd_try(escaped_atom(true));
            if (atom.kind != ClassAtomKind::Range)
                return Err(error(PatternErrorKind::Invalid));
            return Ok(atom.begin.to_primitive());
        }
        unsigned cp = peek();
        if (class_set_syntax(cp) || (cp == at(position_ + usize(1)) && class_set_double(cp)))
            return Err(error(PatternErrorKind::Invalid));
        take();
        return Ok(cp);
    }
    auto class_set_expression() -> Result<usize, PatternError>;
    auto class_set_contents() -> Result<usize, PatternError> {
        if (++depth_ > 256)
            return Err(error(PatternErrorKind::Limit));
        bool inverted = peek() == '^';
        if (inverted)
            take();
        usize root;
        if (peek() == ']') {
            root = rstd_try(add_class_set(ClassSetNode{ClassSetKind::Empty}));
        } else {
            root = rstd_try(class_set_expression());
        }
        if (peek() != ']')
            return Err(error(PatternErrorKind::Invalid));
        take();
        --depth_;
        if (inverted) {
            if (class_sets_[root].contains_strings)
                return Err(error(PatternErrorKind::Invalid));
            ClassSetNode node{ClassSetKind::Complement};
            node.left = root;
            node.maximum_length = usize(1);
            root = rstd_try(add_class_set(rstd::move(node)));
        }
        return Ok(root);
    }
    auto class_set_operand() -> Result<usize, PatternError> {
        if (peek() == '[') {
            take();
            return class_set_contents();
        }
        if (peek() == '\\' && at(position_ + usize(1)) == 'q') {
            take();
            take();
            if (peek() != '{')
                return Err(error(PatternErrorKind::Invalid));
            take();
            Option<usize> result;
            for (;;) {
                ClassSetNode node{ClassSetKind::String};
                while (!at_end() && peek() != '|' && peek() != '}')
                    node.string.push(u32(rstd_try(class_set_character())));
                node.maximum_length = node.string.len();
                node.contains_strings = node.string.len() != usize(1);
                auto index = rstd_try(add_class_set(rstd::move(node)));
                result = Some(result.is_some()
                                  ? rstd_try(class_set_combine(ClassSetKind::Union, *result, index))
                                  : index);
                if (peek() == '}') {
                    take();
                    return Ok(*result);
                }
                if (peek() != '|')
                    return Err(error(PatternErrorKind::Invalid));
                take();
            }
        }
        if (peek() == '\\') {
            unsigned next = at(position_ + usize(1));
            if (next == 'd' || next == 'D' || next == 's' || next == 'S' || next == 'w' ||
                next == 'W' || next == 'p' || next == 'P')
                return class_set_atom(rstd_try(escaped_atom(true)));
        }
        return class_set_atom(character(rstd_try(class_set_character())));
    }
    auto character_class() -> Result<usize, PatternError> {
        if (flags_.contains('v')) {
            auto root = rstd_try(class_set_contents());
            if (classes_.len() >= usize(4096))
                return Err(error(PatternErrorKind::Limit));
            CharacterClass set;
            set.expression = Some(root);
            set.maximum_length = class_sets_[root].maximum_length;
            auto index = classes_.len();
            classes_.push(rstd::move(set));
            Node node{NodeKind::CharacterClass};
            node.left = index;
            return add(rstd::move(node));
        }
        CharacterClass set;
        if (peek() == '^') {
            take();
            set.inverted = true;
        }
        while (!at_end() && peek() != ']') {
            if (set.atoms.len() >= usize(4096))
                return Err(error(PatternErrorKind::Limit));
            auto left = rstd_try(class_atom());
            if (left.kind != ClassAtomKind::Range && flags_.unicode_mode() && peek() == '-' &&
                position_ + usize(1) < input_.len() &&
                input_[position_ + usize(1)].value.to_primitive() != ']')
                return Err(error(PatternErrorKind::Invalid));
            if (left.kind != ClassAtomKind::Range || peek() != '-' ||
                position_ + usize(1) >= input_.len() ||
                input_[position_ + usize(1)].value.to_primitive() == ']') {
                set.atoms.push(rstd::move(left));
                continue;
            }
            take();
            auto right = rstd_try(class_atom());
            if (right.kind != ClassAtomKind::Range) {
                if (flags_.unicode_mode())
                    return Err(error(PatternErrorKind::Invalid));
                set.atoms.push(rstd::move(left));
                set.atoms.push(character('-'));
                set.atoms.push(rstd::move(right));
                continue;
            }
            if (left.begin > right.begin)
                return Err(error(PatternErrorKind::Invalid));
            left.end = right.begin;
            set.atoms.push(rstd::move(left));
        }
        if (at_end())
            return Err(error(PatternErrorKind::Invalid));
        take();
        if (set.atoms.len() > usize(4096))
            return Err(error(PatternErrorKind::Limit));
        if (classes_.len() >= usize(4096))
            return Err(error(PatternErrorKind::Limit));
        auto index = classes_.len();
        classes_.push(rstd::move(set));
        Node node{NodeKind::CharacterClass};
        node.left = index;
        return add(rstd::move(node));
    }
    auto atom() -> Result<usize, PatternError> {
        if (peek() == '{' && braced_quantifier(position_).is_some())
            return Err(error(PatternErrorKind::Invalid));
        unsigned cp = take();
        if (cp == '\\') {
            --position_;
            return escape();
        }
        if (cp == '[')
            return character_class();
        if (cp == '(') {
            bool capturing = true;
            Option<NodeKind> assertion;
            Option<JsString> name;
            auto outer_flags = match_flags_;
            if (peek() == '?') {
                take();
                if (peek() == '=' || peek() == '!') {
                    assertion = Some(peek() == '=' ? NodeKind::PositiveLookahead
                                                   : NodeKind::NegativeLookahead);
                    capturing = false;
                    take();
                } else if (peek() == ':') {
                    capturing = false;
                    take();
                } else if (peek() == '<') {
                    if (at(position_ + usize(1)) == '=' || at(position_ + usize(1)) == '!') {
                        take();
                        assertion = Some(peek() == '=' ? NodeKind::PositiveLookbehind
                                                       : NodeKind::NegativeLookbehind);
                        capturing = false;
                        take();
                    } else {
                        name = Some(rstd_try(group_name()));
                    }
                } else if (modifier_bit(peek()) || peek() == '-') {
                    capturing = false;
                    unsigned add_bits = 0;
                    unsigned remove_bits = 0;
                    while (modifier_bit(peek())) {
                        unsigned bit = modifier_bit(take());
                        if (add_bits & bit)
                            return Err(error(PatternErrorKind::Invalid));
                        add_bits |= bit;
                    }
                    if (peek() == '-') {
                        take();
                        while (modifier_bit(peek())) {
                            unsigned bit = modifier_bit(take());
                            if ((add_bits | remove_bits) & bit)
                                return Err(error(PatternErrorKind::Invalid));
                            remove_bits |= bit;
                        }
                    }
                    if (peek() != ':' || !(add_bits | remove_bits))
                        return Err(error(PatternErrorKind::Invalid));
                    take();
                    match_flags_.ignore_case = (add_bits & 1u)      ? true
                                               : (remove_bits & 1u) ? false
                                                                    : match_flags_.ignore_case;
                    match_flags_.multiline = (add_bits & 2u)      ? true
                                             : (remove_bits & 2u) ? false
                                                                  : match_flags_.multiline;
                    match_flags_.dot_all = (add_bits & 4u)      ? true
                                           : (remove_bits & 4u) ? false
                                                                : match_flags_.dot_all;
                } else {
                    return Err(error(PatternErrorKind::Invalid));
                }
            }
            unsigned capture = capturing ? ++capture_count_ : 0;
            if (++depth_ > 256)
                return Err(error(PatternErrorKind::Limit));
            auto inner = rstd_try(disjunction());
            match_flags_ = outer_flags;
            --depth_;
            if (peek() != ')')
                return Err(error(PatternErrorKind::Invalid));
            take();
            if (assertion.is_some()) {
                Node node{*assertion};
                node.left = inner;
                return add(rstd::move(node));
            }
            if (!capturing)
                return Ok(inner);
            Node node{NodeKind::Capture};
            node.left = inner;
            node.capture = capture;
            auto index = rstd_try(add(rstd::move(node)));
            if (name.is_some())
                names_.push(NamedCapture{rstd::move(*name), capture, index});
            return Ok(index);
        }
        if (cp == '.' || cp == '^' || cp == '$')
            return add(Node{cp == '.'   ? NodeKind::Any
                            : cp == '^' ? NodeKind::Start
                                        : NodeKind::End});
        if ((cp == '{' || cp == '}' || cp == ']') && flags_.unicode_mode())
            return Err(PatternError{PatternErrorKind::Invalid, input_[position_ - usize(1)].begin});
        if (cp == '*' || cp == '+' || cp == '?')
            return Err(error(PatternErrorKind::Invalid));
        return add(Node{NodeKind::Literal, u32(cp)});
    }
    auto term() -> Result<usize, PatternError> {
        auto start = input_[position_].begin;
        auto previous_capture = capture_count_;
        auto child = rstd_try(atom());
        unsigned cp = peek();
        if (cp != '*' && cp != '+' && cp != '?' && cp != '{')
            return Ok(child);
        auto braced = cp == '{' ? braced_quantifier(position_) : None<BracedQuantifier>();
        if (cp == '{' && braced.is_none())
            return Ok(child);
        if (nodes_[child].kind == NodeKind::Start || nodes_[child].kind == NodeKind::End ||
            nodes_[child].kind == NodeKind::WordBoundary ||
            nodes_[child].kind == NodeKind::NotWordBoundary ||
            nodes_[child].kind == NodeKind::PositiveLookbehind ||
            nodes_[child].kind == NodeKind::NegativeLookbehind ||
            (flags_.unicode_mode() && (nodes_[child].kind == NodeKind::PositiveLookahead ||
                                       nodes_[child].kind == NodeKind::NegativeLookahead)))
            return Err(PatternError{PatternErrorKind::Invalid, start});
        Node node{NodeKind::Repeat};
        node.left = child;
        if (braced.is_some()) {
            if (!braced->unbounded && decimal_greater(braced->minimum_begin, braced->minimum_end,
                                                      braced->maximum_begin, braced->maximum_end))
                return Err(error(PatternErrorKind::Invalid));
            node.minimum = rstd_try(decimal(braced->minimum_begin, braced->minimum_end));
            node.unbounded = braced->unbounded;
            if (!node.unbounded)
                node.maximum = rstd_try(decimal(braced->maximum_begin, braced->maximum_end));
            position_ = braced->end;
        } else {
            take();
            node.minimum = cp == '+' ? 1 : 0;
            node.maximum = cp == '?' ? 1 : 0;
            node.unbounded = cp != '?';
        }
        node.first_capture = previous_capture + 1;
        node.last_capture = capture_count_;
        if (peek() == '?') {
            take();
            node.greedy = false;
        }
        return add(rstd::move(node));
    }
    auto alternative() -> Result<usize, PatternError> {
        Option<usize> current;
        while (!at_end() && peek() != '|' && peek() != ')') {
            auto next = rstd_try(term());
            if (current.is_none()) {
                current = Some(next);
            } else {
                Node node{NodeKind::Concatenate};
                node.left = *current;
                node.right = next;
                current = Some(rstd_try(add(rstd::move(node))));
            }
        }
        return current.is_some() ? Ok(*current) : add(Node{NodeKind::Empty});
    }
    auto disjunction() -> Result<usize, PatternError> {
        auto current = rstd_try(alternative());
        while (peek() == '|') {
            take();
            auto right = rstd_try(alternative());
            Node node{NodeKind::Alternate};
            node.left = current;
            node.right = right;
            current = rstd_try(add(rstd::move(node)));
        }
        return Ok(current);
    }
    auto mutually_exclusive(usize first, usize second, const Vec<Option<Parent>> &parents) const
        -> bool {
        while (parents[first].is_some()) {
            auto parent = *parents[first];
            if (nodes_[parent.node].kind == NodeKind::Alternate) {
                auto other = second;
                while (parents[other].is_some()) {
                    auto other_parent = *parents[other];
                    if (other_parent.node == parent.node) {
                        if (other_parent.right != parent.right)
                            return true;
                        break;
                    }
                    other = other_parent.node;
                }
            }
            first = parent.node;
        }
        return false;
    }
    auto resolve_names() -> Result<rstd::empty, PatternError> {
        Vec<Option<Parent>> parents;
        for (usize index{}; index < nodes_.len(); ++index)
            parents.push(None<Parent>());
        for (usize index{}; index < nodes_.len(); ++index) {
            const auto &node = nodes_[index];
            if (node.kind == NodeKind::Concatenate || node.kind == NodeKind::Alternate) {
                parents[node.left] = Some(Parent{index, false});
                parents[node.right] = Some(Parent{index, true});
            } else if (node.kind == NodeKind::Repeat || node.kind == NodeKind::Capture ||
                       node.kind == NodeKind::PositiveLookahead ||
                       node.kind == NodeKind::NegativeLookahead ||
                       node.kind == NodeKind::PositiveLookbehind ||
                       node.kind == NodeKind::NegativeLookbehind) {
                parents[node.left] = Some(Parent{index, false});
            }
        }
        Vec<NamedCapture> ordered;
        for (unsigned capture = 1; capture <= capture_count_; ++capture)
            for (const auto &name : names_)
                if (name.capture == capture)
                    ordered.push(NamedCapture{name.name, name.capture, name.node});
        names_ = rstd::move(ordered);
        for (usize index{}; index < names_.len(); ++index)
            for (usize earlier{}; earlier < index; ++earlier)
                if (names_[index].name == names_[earlier].name &&
                    !mutually_exclusive(names_[index].node, names_[earlier].node, parents))
                    return Err(error(PatternErrorKind::Invalid));
        for (auto &reference : references_) {
            for (const auto &name : names_)
                if (name.name == reference.name)
                    reference.captures.push(unsigned(name.capture));
            if (reference.captures.is_empty())
                return Err(error(PatternErrorKind::Invalid));
        }
        return Ok(rstd::empty{});
    }
    auto minimum_literal_counts(usize root) const -> HashMap<u32, usize> {
        // Parser nodes follow their children, which belong to a single parent.
        Vec<HashMap<u32, usize>> counts;
        counts.reserve(nodes_.len());
        for (const auto &node : nodes_) {
            HashMap<u32, usize> required;
            switch (node.kind) {
            case NodeKind::Literal:
                if (!node.match_flags.ignore_case)
                    (void)required.insert(node.value, usize(1));
                break;
            case NodeKind::Capture:
                required = rstd::move(counts[node.left]);
                break;
            case NodeKind::Repeat: {
                auto child = rstd::move(counts[node.left]);
                if (!node.minimum)
                    break;
                required = rstd::move(child);
                for (auto count : required.values_mut())
                    *count = count->saturating_mul(usize(node.minimum));
                break;
            }
            case NodeKind::Concatenate:
            case NodeKind::Alternate: {
                auto larger_index = node.left;
                auto smaller_index = node.right;
                if (counts[larger_index].len() < counts[smaller_index].len())
                    rstd::swap(larger_index, smaller_index);
                auto larger = rstd::move(counts[larger_index]);
                auto smaller = rstd::move(counts[smaller_index]);
                if (node.kind == NodeKind::Concatenate) {
                    required = rstd::move(larger);
                    for (auto [character, count] : smaller.iter()) {
                        auto existing = required.get_mut(*character);
                        if (existing.is_some())
                            **existing = (*existing)->saturating_add(*count);
                        else
                            (void)required.insert(*character, *count);
                    }
                } else {
                    for (auto [character, count] : smaller.iter()) {
                        auto other = larger.get(*character);
                        if (other.is_some())
                            (void)required.insert(*character, **other < *count ? **other : *count);
                    }
                }
                break;
            }
            default:
                break;
            }
            counts.push(rstd::move(required));
        }
        return rstd::move(counts[root]);
    }

  public:
    PatternParser(Vec<CodePoint> input, Flags flags)
        : input_(rstd::move(input)), flags_(rstd::move(flags)) {
        match_flags_ = MatchFlags{flags_.contains('i'), flags_.contains('m'), flags_.contains('s')};
        total_captures_ = count_captures();
    }
    auto parse(JsString source, Flags flags) -> Result<Program, PatternError> {
        if (total_captures_ > 4096)
            return Err(error(PatternErrorKind::Limit));
        auto root = rstd_try(disjunction());
        if (!at_end())
            return Err(error(PatternErrorKind::Invalid));
        rstd_try(resolve_names());
        auto required = minimum_literal_counts(root);
        Program program{rstd::move(source),      rstd::move(flags),
                        rstd::move(nodes_),      rstd::move(classes_),
                        rstd::move(class_sets_), rstd::move(names_),
                        rstd::move(references_), root,
                        capture_count_};
        program.minimum_literal_counts_ = rstd::move(required);
        return Ok(rstd::move(program));
    }
};
auto PatternParser::class_set_expression() -> Result<usize, PatternError> {
    auto root = rstd_try(class_set_operand());
    bool range = false;
    if (peek() == '-' && at(position_ + usize(1)) != '-') {
        if (class_sets_[root].kind != ClassSetKind::Atom ||
            class_sets_[root].atom.kind != ClassAtomKind::Range)
            return Err(error(PatternErrorKind::Invalid));
        take();
        unsigned last = rstd_try(class_set_character());
        auto first = class_sets_[root].atom.begin.to_primitive();
        if (first > last)
            return Err(error(PatternErrorKind::Invalid));
        class_sets_[root].atom.end = u32(last);
        range = true;
    }
    unsigned operation = 0;
    if (peek() == '&' && at(position_ + usize(1)) == '&')
        operation = '&';
    else if (peek() == '-' && at(position_ + usize(1)) == '-')
        operation = '-';
    if (operation) {
        if (range)
            return Err(error(PatternErrorKind::Invalid));
        while (peek() == operation && at(position_ + usize(1)) == operation) {
            take();
            take();
            auto next = rstd_try(class_set_operand());
            root = rstd_try(class_set_combine(operation == '&' ? ClassSetKind::Intersection
                                                               : ClassSetKind::Subtraction,
                                              root, next));
        }
        return Ok(root);
    }
    while (!at_end() && peek() != ']') {
        auto next = rstd_try(class_set_operand());
        if (peek() == '-' && at(position_ + usize(1)) != '-') {
            if (class_sets_[next].kind != ClassSetKind::Atom ||
                class_sets_[next].atom.kind != ClassAtomKind::Range)
                return Err(error(PatternErrorKind::Invalid));
            take();
            unsigned last = rstd_try(class_set_character());
            auto first = class_sets_[next].atom.begin.to_primitive();
            if (first > last)
                return Err(error(PatternErrorKind::Invalid));
            class_sets_[next].atom.end = u32(last);
        }
        root = rstd_try(class_set_combine(ClassSetKind::Union, root, next));
    }
    return Ok(root);
}
} // namespace vecjs::regexp

export namespace vecjs::regexp {
auto parse_pattern(const JsString &source, const Flags &flags) -> Result<Program, PatternError> {
    return PatternParser(decode_code_points(source, flags), flags).parse(source, flags);
}
} // namespace vecjs::regexp
