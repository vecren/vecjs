module;
#include <rstd/enum.hpp>

export module vecjs:parse.token;
export import :parse.source;
import rstd;

using namespace rstd::prelude;

export namespace vecjs {

enum class Punctuator {
    LeftBrace,
    RightBrace,
    LeftParen,
    RightParen,
    LeftBracket,
    RightBracket,
    Dot,
    Spread,
    Semicolon,
    Comma,
    Less,
    Greater,
    LessEqual,
    GreaterEqual,
    Equal,
    NotEqual,
    StrictEqual,
    StrictNotEqual,
    Plus,
    Minus,
    Star,
    Power,
    Slash,
    Percent,
    Increment,
    Decrement,
    LeftShift,
    RightShift,
    UnsignedRightShift,
    BitAnd,
    BitOr,
    BitXor,
    BitNot,
    Not,
    And,
    Or,
    Nullish,
    Question,
    Colon,
    Assign,
    PlusAssign,
    MinusAssign,
    StarAssign,
    PowerAssign,
    SlashAssign,
    PercentAssign,
    LeftShiftAssign,
    RightShiftAssign,
    UnsignedRightShiftAssign,
    BitAndAssign,
    BitOrAssign,
    BitXorAssign,
    AndAssign,
    OrAssign,
    NullishAssign,
    Arrow,
    OptionalChain,
    At,
};

class TokenData {
    RSTD_ENUM_DEFAULT(TokenData, (End), (End), (Identifier, (JsString value; bool escaped;)),
                      (PrivateIdentifier, (JsString value;)),
                      (Number, (double value; bool legacy;)),
                      (BigInt, (JsString digits; unsigned radix;)),
                      (String, (JsString value; bool legacy_escape;)),
                      (Punctuator, (vecjs::Punctuator value;)),
                      (RegExp, (JsString pattern; JsString flags;)),
                      (Template, (JsString raw; Option<JsString> cooked; bool head; bool tail;)))
};

struct Token {
    Span span;
    bool line_before{};
    TokenData data;
};

enum class LexicalGoal { Div, RegExp, RegExpOrTemplateTail, TemplateTail, JSXTag, JSXChild, Type };

} // namespace vecjs
