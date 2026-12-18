module;
#include <rstd/macro.hpp>

module vecjs:parse.script;
import :parse.ast;
import :core.object;
import :parse.lexer;
import :parse.transform;
import rstd;

using rstd::rc::make_rc;
using namespace rstd::prelude;
using namespace rstd::literals;

namespace vecjs {

class Parser {
    Script script_;
    Lexer lexer_;
    Token current_;
    usize previous_end_;
    ParseOptions options_;
    ModuleTransform *transform_{};
    bool jsx_imported_{};
    unsigned depth_{};
    bool strict_{};
    bool in_function_{};
    bool new_target_allowed_{};
    bool super_property_allowed_{};
    bool super_call_allowed_{};
    bool arguments_allowed_{true};
    bool await_reserved_{};
    bool await_allowed_{};
    bool yield_reserved_{};
    bool yield_allowed_{};
    usize yields_{};
    usize awaits_{};
    usize await_identifiers_{};
    usize arguments_references_{};
    JsString arguments_name_{JsString::from_utf8("arguments"_str)};
    JsString eval_name_{JsString::from_utf8("eval"_str)};
    bool allow_in_{true};
    bool type_angles_{};
    Option<Span> legacy_;
    Option<Token> lookahead_;
    Option<Token> second_lookahead_;
    ScopeId scope_{usize()};
    struct BlockFunction {
        ScopeId scope;
        FunctionId function;
        bool blocked{};
    };
    Vec<BlockFunction> block_functions_;
    struct PrivateDeclaration {
        JsString name;
        unsigned kinds;
        bool static_;
    };
    struct PrivateScope {
        Option<usize> outer;
        Vec<PrivateDeclaration> declarations;
        rstd::collections::HashMap<PropertyKey, usize> indices{};

        void add(PrivateDeclaration declaration) {
            (void)indices.insert(PropertyKey(declaration.name), declarations.len());
            declarations.push(rstd::move(declaration));
        }
    };
    struct PrivateUse {
        JsString name;
        Span span;
        usize scope;
    };
    Vec<PrivateScope> private_scopes_;
    Vec<PrivateUse> private_uses_;
    usize private_scope_{};

    auto private_reference() -> Result<JsString, Diagnostic> {
        auto name = current_.data.as_PrivateIdentifier().value;
        private_uses_.push(PrivateUse{name, current_.span, private_scope_});
        rstd_try(advance(LexicalGoal::Div));
        return Ok(rstd::move(name));
    }
    auto declare_private(const JsString &name, unsigned kind, bool static_)
        -> Result<rstd::empty, Diagnostic> {
        auto &scope = private_scopes_[private_scope_];
        if (auto index = scope.indices.get(PropertyKey(name))) {
            auto &previous = scope.declarations[**index];
            if (previous.static_ != static_ || (previous.kinds | kind) != 3 ||
                (previous.kinds & kind) != 0)
                return Err(error("duplicate private name"_str));
            previous.kinds |= kind;
        } else {
            scope.add(PrivateDeclaration{name, kind, static_});
        }
        return Ok(rstd::empty{});
    }

    struct DepthGuard {
        unsigned &depth;
        explicit DepthGuard(unsigned &value) : depth(value) { ++depth; }
        ~DepthGuard() { --depth; }
    };

    struct InGuard {
        bool &value;
        bool previous;
        InGuard(bool &state, bool enabled) : value(state), previous(state) { value = enabled; }
        ~InGuard() { value = previous; }
    };
    auto expression_with_in(int minimum, bool arrow_item = false)
        -> Result<ExpressionId, Diagnostic> {
        InGuard guard(allow_in_, true);
        return expression(minimum, arrow_item);
    }

    auto error(ref<str> message, DiagnosticKind kind = DiagnosticKind::SyntaxError) const
        -> Diagnostic {
        return {kind, current_.span, message};
    }
    auto advance(LexicalGoal goal) -> Result<rstd::empty, Diagnostic> {
        if (transform_ && current_.span.begin != current_.span.end)
            transform_->token(current_.span);
        previous_end_ = current_.span.end;
        if (lookahead_.is_some()) {
            current_ = lookahead_.take().unwrap();
            if (second_lookahead_)
                lookahead_ = second_lookahead_.take();
        } else
            current_ = rstd_try(lexer_.next(goal));
        if (transform_ && current_.data.is_Identifier())
            transform_->identifier(current_.data.as_Identifier().value);
        return Ok(rstd::empty{});
    }
    auto is(Punctuator op) const -> bool {
        return current_.data.is_Punctuator() && current_.data.as_Punctuator().value == op;
    }
    auto word(ref<str> name) const -> bool {
        return current_.data.is_Identifier() &&
               current_.data.as_Identifier().value.equals_ascii(name);
    }
    auto peek_token(LexicalGoal goal = LexicalGoal::Div) -> Result<const Token *, Diagnostic> {
        if (lookahead_.is_none())
            lookahead_ = Some(rstd_try(lexer_.next(goal)));
        return Ok(&*lookahead_);
    }
    auto peek_second_token(LexicalGoal goal = LexicalGoal::Div)
        -> Result<const Token *, Diagnostic> {
        rstd_assert(lookahead_.is_some());
        if (!second_lookahead_)
            second_lookahead_ = Some(rstd_try(lexer_.next(goal)));
        return Ok(&*second_lookahead_);
    }
    auto keyword(ref<str> name) const -> bool {
        return word(name) && !current_.data.as_Identifier().escaped;
    }
    static auto reserved_word(const JsString &word) -> bool {
        static constexpr ref<str> reserved[] = {
            "break"_str,    "case"_str,       "catch"_str,    "class"_str,   "const"_str,
            "continue"_str, "debugger"_str,   "default"_str,  "delete"_str,  "do"_str,
            "else"_str,     "enum"_str,       "export"_str,   "extends"_str, "false"_str,
            "finally"_str,  "for"_str,        "function"_str, "if"_str,      "import"_str,
            "in"_str,       "instanceof"_str, "new"_str,      "null"_str,    "return"_str,
            "super"_str,    "switch"_str,     "this"_str,     "throw"_str,   "true"_str,
            "try"_str,      "typeof"_str,     "var"_str,      "void"_str,    "while"_str,
            "with"_str,
        };
        for (auto name : reserved)
            if (word.equals_ascii(name))
                return true;
        return false;
    }
    static auto strict_reserved_word(const JsString &word) -> bool {
        static constexpr ref<str> strict_reserved[] = {
            "implements"_str, "interface"_str, "let"_str,    "package"_str, "private"_str,
            "protected"_str,  "public"_str,    "static"_str, "yield"_str};
        for (auto name : strict_reserved)
            if (word.equals_ascii(name))
                return true;
        return false;
    }
    auto await_identifier_reserved() const -> bool {
        return script_.is_module() || await_reserved_;
    }
    auto binding_name(bool lexical = false, bool binding = true) -> Result<JsString, Diagnostic> {
        if (!current_.data.is_Identifier())
            return Err(error("expected binding identifier"_str));
        if (reserved_word(current_.data.as_Identifier().value))
            return Err(error("reserved binding identifier"_str));
        if (lexical && word("let"_str))
            return Err(error("let is not a lexical binding name"_str));
        if (yield_reserved_ && word("yield"_str))
            return Err(error("yield is reserved in a generator"_str));
        if (await_identifier_reserved() && word("await"_str))
            return Err(error("await is reserved in this context"_str));
        if (strict_) {
            if (binding && (word("eval"_str) || word("arguments"_str)))
                return Err(error("invalid strict binding identifier"_str));
            if (strict_reserved_word(current_.data.as_Identifier().value))
                return Err(error("invalid strict binding identifier"_str));
        }
        auto name = current_.data.as_Identifier().value;
        rstd_try(advance(LexicalGoal::Div));
        return Ok(rstd::move(name));
    }
    auto assignment_target(ExpressionId id, bool allow_call = false)
        -> Result<ExpressionId, Diagnostic> {
        const auto original = id;
        while (script_.expression(id).data.is_Parenthesized())
            id = script_.expression(id).data.as_Parenthesized().inner;
        const auto &data = script_.expression(id).data;
        if (data.is_Member() &&
            !script_.expression(data.as_Member().key).data.is_InvalidAssignment())
            return Ok(ExpressionId(original));
        if (data.is_SuperProperty() || data.is_PrivateMember())
            return Ok(ExpressionId(original));
        if (allow_call && !strict_ && data.is_Call()) {
            // Evaluate the call, then throw before any RHS or numeric conversion.
            const auto begin = script_.expression(original).span.begin;
            auto error = add(begin, ExpressionData::InvalidAssignment());
            return Ok(add(begin, ExpressionData::Member(original, error)));
        }
        if (!data.is_Identifier())
            return Err(Diagnostic{DiagnosticKind::SyntaxError, script_.expression(id).span,
                                  "invalid assignment target"_str});
        if (strict_ && (data.as_Identifier().name == eval_name_ ||
                        data.as_Identifier().name == arguments_name_))
            return Err(Diagnostic{DiagnosticKind::SyntaxError, script_.expression(id).span,
                                  "invalid strict assignment target"_str});
        return Ok(ExpressionId(original));
    }
    auto add_pattern(Span span, PatternData data) -> PatternId {
        Pattern pattern{span, rstd::move(data), {}, false, true};
        auto include = [&](PatternId child) {
            const auto &info = script_.pattern(child);
            for (const auto &name : info.bound_names)
                pattern.bound_names.push(BoundName{name.name, name.span});
            pattern.has_expressions |= info.has_expressions;
            pattern.binding_valid &= info.binding_valid;
        };
        switch (pattern.data.tag()) {
        case PatternData::Tag::Target: {
            const auto &expression = script_.expression(pattern.data.as_Target().expression);
            if (expression.data.is_Identifier())
                pattern.bound_names.push(
                    BoundName{expression.data.as_Identifier().name, expression.span});
            else
                pattern.binding_valid = false;
            break;
        }
        case PatternData::Tag::Default:
            include(pattern.data.as_Default().target);
            pattern.has_expressions = true;
            break;
        case PatternData::Tag::Array:
            for (const auto &element : pattern.data.as_Array().elements)
                if (element.is_some())
                    include(*element);
            if (pattern.data.as_Array().rest.is_some())
                include(*pattern.data.as_Array().rest);
            break;
        case PatternData::Tag::Object:
            for (const auto &property : pattern.data.as_Object().properties) {
                include(property.value);
                pattern.has_expressions |= property.computed;
            }
            if (pattern.data.as_Object().rest.is_some())
                include(*pattern.data.as_Object().rest);
            break;
        }
        PatternId result{script_.data_->patterns.len()};
        script_.data_.get()->patterns.push(rstd::move(pattern));
        return result;
    }
    auto pattern_from(ExpressionId id, bool defaults = true, bool iteration_target = false)
        -> Result<PatternId, Diagnostic> {
        if (depth_ >= options_.max_depth)
            return Err(error("parser nesting limit exceeded"_str, DiagnosticKind::ResourceLimit));
        DepthGuard guard(depth_);
        const auto &expression = script_.expression(id);
        const auto &data = expression.data;
        auto span = expression.span;
        if (defaults && data.is_Destructure())
            return Ok(add_pattern(span, PatternData::Default(data.as_Destructure().pattern,
                                                             data.as_Destructure().value)));
        if (defaults && data.is_Assignment() && data.as_Assignment().op == Punctuator::Assign) {
            auto target = rstd_try(pattern_from(data.as_Assignment().target, false));
            return Ok(add_pattern(span, PatternData::Default(target, data.as_Assignment().value)));
        }
        if (data.is_Array()) {
            Vec<Option<PatternId>> elements;
            Option<PatternId> rest;
            const auto &array = data.as_Array();
            for (usize i{}; i < array.elements.len(); ++i) {
                const auto &element = array.elements[i];
                if (element.is_none()) {
                    elements.push(None<PatternId>());
                    continue;
                }
                auto child = rstd_try(pattern_from(element->expression, !element->spread));
                if (element->spread) {
                    if (i + usize(1) != array.elements.len() || array.trailing_comma)
                        return Err(Diagnostic{DiagnosticKind::SyntaxError, element->span,
                                              "rest must be last without a comma"_str});
                    rest = Some(child);
                } else
                    elements.push(Some(child));
            }
            script_.data_.get()->expressions[id.index].pattern_only = true;
            return Ok(add_pattern(span, PatternData::Array(rstd::move(elements), rest)));
        }
        if (data.is_Object()) {
            Vec<PatternProperty> properties;
            Option<PatternId> rest;
            const auto &object = data.as_Object();
            for (usize i{}; i < object.entries.len(); ++i) {
                const auto &entry = object.entries[i];
                if (entry.is_Spread()) {
                    if (i + usize(1) != object.entries.len() || object.trailing_comma)
                        return Err(Diagnostic{DiagnosticKind::SyntaxError, span,
                                              "rest must be last without a comma"_str});
                    auto child = rstd_try(pattern_from(entry.as_Spread().expression, false));
                    if (!script_.pattern(child).data.is_Target())
                        return Err(Diagnostic{DiagnosticKind::SyntaxError, span,
                                              "object rest requires a simple target"_str});
                    rest = Some(child);
                } else {
                    const auto &property = entry.as_Property();
                    if (property.kind == ObjectEntryKind::Method)
                        return Err(Diagnostic{DiagnosticKind::SyntaxError, span,
                                              "method in destructuring pattern"_str});
                    auto child = rstd_try(pattern_from(property.value));
                    properties.push(PatternProperty{property.key, child, property.computed});
                }
            }
            script_.data_.get()->expressions[id.index].pattern_only = true;
            return Ok(add_pattern(span, PatternData::Object(rstd::move(properties), rest)));
        }
        id = rstd_try(assignment_target(id, iteration_target));
        return Ok(add_pattern(span, PatternData::Target(id)));
    }
    auto validate_binding(PatternId id, bool lexical = false) const
        -> Result<rstd::empty, Diagnostic> {
        const auto &pattern = script_.pattern(id);
        if (!pattern.binding_valid)
            return Err(Diagnostic{DiagnosticKind::SyntaxError, pattern.span,
                                  "invalid binding pattern"_str});
        for (const auto &name : pattern.bound_names)
            if (reserved_word(name.name) ||
                (yield_reserved_ && name.name == JsString::from_utf8("yield"_str)) ||
                (await_identifier_reserved() && name.name == JsString::from_utf8("await"_str)) ||
                (lexical && name.name == JsString::from_utf8("let"_str)) ||
                (strict_ && (strict_reserved_word(name.name) || name.name == eval_name_ ||
                             name.name == arguments_name_)))
                return Err(Diagnostic{DiagnosticKind::SyntaxError, name.span,
                                      "invalid binding identifier"_str});
        return Ok(rstd::empty{});
    }
    auto binding_pattern(bool lexical = false) -> Result<PatternId, Diagnostic> {
        ExpressionId expression;
        if (is(Punctuator::LeftBrace))
            expression = rstd_try(object_literal());
        else if (is(Punctuator::LeftBracket))
            expression = rstd_try(array_literal());
        else {
            auto begin = current_.span.begin;
            auto name = rstd_try(binding_name(lexical));
            expression = add(begin, ExpressionData::Identifier(rstd::move(name)));
        }
        auto pattern = rstd_try(pattern_from(expression, false));
        rstd_try(validate_binding(pattern, lexical));
        return Ok(pattern);
    }
    auto expect(Punctuator op, LexicalGoal next_goal) -> Result<rstd::empty, Diagnostic> {
        if (!is(op))
            return Err(error("unexpected token"_str));
        return advance(next_goal);
    }
    auto type_goal() const -> LexicalGoal {
        return type_angles_ ? LexicalGoal::Type : LexicalGoal::Div;
    }
    auto type_identifier() -> Result<rstd::empty, Diagnostic> {
        if (!current_.data.is_Identifier())
            return Err(error("expected type identifier"_str));
        return advance(type_goal());
    }
    auto type_list(bool parameters, LexicalGoal after = LexicalGoal::Div)
        -> Result<rstd::empty, Diagnostic> {
        auto next = type_angles_ ? LexicalGoal::Type : after;
        InGuard guard(type_angles_, true);
        rstd_try(expect(Punctuator::Less, type_goal()));
        for (;;) {
            if (parameters) {
                rstd_try(type_identifier());
                if (keyword("extends"_str)) {
                    rstd_try(advance(type_goal()));
                    rstd_try(type_expression());
                }
                if (is(Punctuator::Assign)) {
                    rstd_try(advance(type_goal()));
                    rstd_try(type_expression());
                }
            } else
                rstd_try(type_expression());
            if (!is(Punctuator::Comma))
                break;
            rstd_try(advance(type_goal()));
            if (is(Punctuator::Greater))
                break;
        }
        return expect(Punctuator::Greater, next);
    }
    auto type_signature() -> Result<rstd::empty, Diagnostic> {
        while (!is(Punctuator::RightParen)) {
            bool rest = is(Punctuator::Spread);
            if (rest)
                rstd_try(advance(type_goal()));
            rstd_try(type_identifier());
            if (!rest && is(Punctuator::Question))
                rstd_try(advance(type_goal()));
            rstd_try(expect(Punctuator::Colon, type_goal()));
            rstd_try(type_expression());
            if (rest || !is(Punctuator::Comma))
                break;
            rstd_try(advance(type_goal()));
        }
        return expect(Punctuator::RightParen, type_goal());
    }
    auto type_object(LexicalGoal next) -> Result<rstd::empty, Diagnostic> {
        rstd_try(expect(Punctuator::LeftBrace, type_goal()));
        while (!is(Punctuator::RightBrace)) {
            if (keyword("readonly"_str) && rstd_try(peek_token(type_goal()))->data.is_Identifier())
                rstd_try(advance(type_goal()));
            if (!current_.data.is_Identifier() && !current_.data.is_String() &&
                !current_.data.is_Number())
                return Err(error("expected type member name"_str));
            rstd_try(advance(type_goal()));
            if (is(Punctuator::Question))
                rstd_try(advance(type_goal()));
            if (is(Punctuator::LeftParen)) {
                rstd_try(advance(type_goal()));
                rstd_try(type_signature());
            }
            rstd_try(expect(Punctuator::Colon, type_goal()));
            rstd_try(type_expression());
            if (is(Punctuator::Semicolon) || is(Punctuator::Comma))
                rstd_try(advance(type_goal()));
            else if (!current_.line_before && !is(Punctuator::RightBrace))
                return Err(error("expected type member separator"_str));
        }
        return advance(next);
    }
    auto type_reference() -> Result<rstd::empty, Diagnostic> {
        rstd_try(type_identifier());
        while (is(Punctuator::Dot)) {
            rstd_try(advance(type_goal()));
            rstd_try(type_identifier());
        }
        if (!current_.line_before && is(Punctuator::Less))
            rstd_try(type_list(false));
        return Ok(rstd::empty{});
    }
    auto type_atom() -> Result<rstd::empty, Diagnostic> {
        if (keyword("keyof"_str) || keyword("readonly"_str) || keyword("typeof"_str))
            rstd_try(advance(type_goal()));
        if (is(Punctuator::LeftBrace))
            return type_object(type_goal());
        if (is(Punctuator::LeftBracket)) {
            rstd_try(advance(type_goal()));
            while (!is(Punctuator::RightBracket)) {
                rstd_try(type_expression());
                if (!is(Punctuator::Comma))
                    break;
                rstd_try(advance(type_goal()));
            }
            return expect(Punctuator::RightBracket, type_goal());
        }
        if (is(Punctuator::LeftParen)) {
            rstd_try(advance(type_goal()));
            bool signature = is(Punctuator::RightParen) || is(Punctuator::Spread);
            if (current_.data.is_Identifier()) {
                const auto &next = rstd_try(peek_token(type_goal()))->data;
                signature =
                    next.is_Punctuator() && (next.as_Punctuator().value == Punctuator::Colon ||
                                             next.as_Punctuator().value == Punctuator::Question);
            }
            if (!signature) {
                rstd_try(type_expression());
                return expect(Punctuator::RightParen, type_goal());
            }
            rstd_try(type_signature());
            rstd_try(expect(Punctuator::Arrow, type_goal()));
            return type_expression();
        }
        if (current_.data.is_String() || current_.data.is_Number() || current_.data.is_BigInt())
            return advance(type_goal());
        return type_reference();
    }
    auto type_expression() -> Result<rstd::empty, Diagnostic> {
        if (depth_ >= options_.max_depth)
            return Err(error("parser nesting limit exceeded"_str, DiagnosticKind::ResourceLimit));
        DepthGuard guard(depth_);
        if (is(Punctuator::BitOr) || is(Punctuator::BitAnd))
            rstd_try(advance(type_goal()));
        for (;;) {
            rstd_try(type_atom());
            while (!current_.line_before && is(Punctuator::LeftBracket)) {
                rstd_try(advance(type_goal()));
                if (!is(Punctuator::RightBracket))
                    rstd_try(type_expression());
                rstd_try(expect(Punctuator::RightBracket, type_goal()));
            }
            if (!is(Punctuator::BitOr) && !is(Punctuator::BitAnd))
                return Ok(rstd::empty{});
            rstd_try(advance(type_goal()));
        }
    }
    auto type_annotation(bool speculative = false) -> Result<rstd::empty, Diagnostic> {
        auto begin = current_.span.begin;
        rstd_try(expect(Punctuator::Colon, type_goal()));
        rstd_try(type_expression());
        if (transform_ && !speculative)
            transform_->erase({begin, previous_end_});
        return Ok(rstd::empty{});
    }
    // A relational expression or conditional can start with the same tokens as a type.
    auto try_type_before(Punctuator following) -> Result<rstd::empty, Diagnostic> {
        rstd_assert(lookahead_.is_none());
        auto point = lexer_.checkpoint();
        Token token{current_.span, current_.line_before,
                    TokenData::Punctuator(current_.data.as_Punctuator().value)};
        auto previous = previous_end_;
        auto parsed = is(Punctuator::Less) ? type_list(false) : type_annotation(true);
        if (parsed.is_ok() && is(following)) {
            if (transform_)
                transform_->erase({following == Punctuator::Arrow && token.line_before
                                       ? previous
                                       : token.span.begin,
                                   previous_end_});
            return Ok(rstd::empty{});
        }
        if (parsed.is_err()) {
            auto diagnostic = parsed.unwrap_err();
            if (diagnostic.kind == DiagnosticKind::ResourceLimit)
                return Err(rstd::move(diagnostic));
        }
        lexer_.rewind(point);
        current_ = rstd::move(token);
        lookahead_ = None();
        previous_end_ = previous;
        return Ok(rstd::empty{});
    }
    auto type_declaration(usize begin) -> Result<bool, Diagnostic> {
        bool alias = keyword("type"_str);
        if (!alias && !keyword("interface"_str))
            return Ok(false);
        auto next = rstd_try(peek_token());
        if (next->line_before || !next->data.is_Identifier())
            return Ok(false);
        rstd_try(advance(type_goal()));
        rstd_try(type_identifier());
        if (is(Punctuator::Less))
            rstd_try(type_list(true));
        if (alias) {
            rstd_try(expect(Punctuator::Assign, type_goal()));
            rstd_try(type_expression());
            rstd_try(semicolon());
        } else {
            if (keyword("extends"_str)) {
                do {
                    rstd_try(advance(type_goal()));
                    rstd_try(type_reference());
                } while (is(Punctuator::Comma));
            }
            rstd_try(type_object(LexicalGoal::RegExp));
        }
        if (transform_)
            transform_->declaration({begin, previous_end_});
        return Ok(true);
    }
    auto add(usize begin, ExpressionData data) -> ExpressionId {
        if (data.is_Identifier()) {
            const auto &name = data.as_Identifier().name;
            if (name == arguments_name_ || name == eval_name_)
                ++arguments_references_;
        }
        auto id = ExpressionId{script_.data_.get()->expressions.len()};
        script_.data_.get()->expressions.push(Expression{{begin, previous_end_}, rstd::move(data)});
        return id;
    }
    // An empty block ends the directive prologue even when omitted from a statement list.
    auto skip_empty_block() -> Result<bool, Diagnostic> {
        if (!is(Punctuator::LeftBrace))
            return Ok(false);
        const auto &next = rstd_try(peek_token(LexicalGoal::RegExp))->data;
        if (!next.is_Punctuator() || next.as_Punctuator().value != Punctuator::RightBrace)
            return Ok(false);
        rstd_try(advance(LexicalGoal::RegExp));
        rstd_try(advance(LexicalGoal::RegExp));
        return Ok(true);
    }
    auto directive(StatementId id, bool &active) -> Result<bool, Diagnostic> {
        if (!active)
            return Ok(false);
        const auto &data = script_.statement(id).data;
        if (!data.is_Expression()) {
            active = false;
            return Ok(false);
        }
        const auto &expr = script_.expression(data.as_Expression().expression);
        if (!expr.data.is_Literal() || !expr.data.as_Literal().value.is_String()) {
            active = false;
            return Ok(false);
        }
        auto raw = script_.source().slice(expr.span);
        if (raw != JsString::from_utf8("'use strict'"_str) &&
            raw != JsString::from_utf8("\"use strict\""_str))
            return Ok(false);
        strict_ = true;
        if (legacy_.is_some())
            return Err(Diagnostic{DiagnosticKind::SyntaxError, *legacy_,
                                  "legacy literal in strict code"_str});
        return Ok(true);
    }
    struct FunctionBounds {
        usize parameters_end;
        usize body_end;
    };
    auto async_function_start() -> Result<bool, Diagnostic> {
        if (!keyword("async"_str))
            return Ok(false);
        auto *next = rstd_try(peek_token());
        return Ok(!next->line_before && next->data.is_Identifier() &&
                  !next->data.as_Identifier().escaped &&
                  next->data.as_Identifier().value == JsString::from_utf8("function"_str));
    }
    auto parse_function(bool declaration, Option<FunctionBounds> bounds = None())
        -> Result<FunctionId, Diagnostic> {
        if (depth_ >= options_.max_depth)
            return Err(error("parser nesting limit exceeded"_str, DiagnosticKind::ResourceLimit));
        DepthGuard guard(depth_);
        auto begin = current_.span.begin;
        bool asynchronous = keyword("async"_str);
        if (asynchronous)
            rstd_try(advance(LexicalGoal::Div));
        rstd_try(advance(LexicalGoal::Div));
        bool generator = is(Punctuator::Star);
        if (generator)
            rstd_try(advance(LexicalGoal::Div));
        InGuard name_guard(yield_reserved_, declaration ? yield_reserved_ : generator);
        InGuard await_name_guard(await_reserved_, declaration ? await_reserved_ : asynchronous);
        Option<JsString> name;
        if (current_.data.is_Identifier())
            name = Some(rstd_try(binding_name()));
        else if (declaration)
            return Err(error("function declaration requires a name"_str));
        return function_definition(begin, rstd::move(name), declaration,
                                   asynchronous && generator ? FunctionKind::AsyncGenerator
                                   : generator               ? FunctionKind::Generator
                                   : asynchronous            ? FunctionKind::Async
                                                             : FunctionKind::Ordinary,
                                   bounds);
    }
    auto function_body(usize begin, Option<JsString> name, bool declaration, FunctionKind kind,
                       Vec<Parameter> parameters, bool simple,
                       Option<FunctionBounds> bounds = None()) -> Result<FunctionId, Diagnostic> {
        auto function_scope = scope_;
        const auto first_block_function = block_functions_.len();
        // Nested arrows and direct eval can observe an enclosing arguments binding.
        const auto references = arguments_references_;
        const auto first_expression = script_.data_->expressions.len();
        Vec<StatementId> body;
        bool own_strict = false;
        if (is_arrow(kind) && !is(Punctuator::LeftBrace)) {
            auto value = rstd_try(expression(2));
            body.push(add_statement(script_.expression(value).span.begin,
                                    StatementData::Return(Some(value))));
        } else {
            InGuard in_guard(allow_in_, true);
            rstd_try(expect(Punctuator::LeftBrace, LexicalGoal::RegExp));
            bool directives = true;
            while (!is(Punctuator::RightBrace)) {
                if (current_.data.is_End())
                    return Err(error("unterminated function body"_str));
                if (rstd_try(skip_empty_block())) {
                    directives = false;
                    continue;
                }
                auto id = rstd_try(statement());
                own_strict |= rstd_try(directive(id, directives));
                body.push(StatementId(id));
            }
            if (bounds.is_some() && current_.span.begin != bounds->body_end)
                return Err(error("invalid dynamic function body boundary"_str));
            rstd_try(
                advance(declaration || is_arrow(kind) ? LexicalGoal::RegExp : LexicalGoal::Div));
        }
        auto span = Span{begin, previous_end_};
        if (own_strict && !simple)
            return Err(Diagnostic{DiagnosticKind::SyntaxError, span,
                                  "strict directive with non-simple parameters"_str});
        auto invalid_name = [&](const JsString &value) {
            return strict_reserved_word(value) || value == eval_name_ || value == arguments_name_;
        };
        if (strict_ && name.is_some() && invalid_name(*name))
            return Err(
                Diagnostic{DiagnosticKind::SyntaxError, span, "invalid strict function name"_str});
        bool has_parameter_expressions = false;
        Vec<BoundName> parameter_names;
        for (const auto &parameter : parameters) {
            const auto &pattern = script_.pattern(parameter.pattern);
            has_parameter_expressions |= parameter.initializer.is_some() || pattern.has_expressions;
            for (const auto &bound : pattern.bound_names) {
                if (strict_ && invalid_name(bound.name))
                    return Err(Diagnostic{DiagnosticKind::SyntaxError, bound.span,
                                          "invalid strict parameter"_str});
                if (strict_ || !simple ||
                    (kind != FunctionKind::Ordinary && kind != FunctionKind::Generator &&
                     kind != FunctionKind::Async && kind != FunctionKind::AsyncGenerator))
                    for (const auto &previous : parameter_names)
                        if (previous.name == bound.name)
                            return Err(Diagnostic{DiagnosticKind::SyntaxError, bound.span,
                                                  "duplicate parameter"_str});
                for (const auto &lexical : script_.scope(function_scope).lexical_names)
                    if (bound.name == lexical.name)
                        return Err(Diagnostic{DiagnosticKind::SyntaxError, lexical.span,
                                              "parameter conflicts with lexical declaration"_str});
                parameter_names.push(BoundName{bound.name, bound.span});
            }
        }
        finish_block_functions(first_block_function, parameter_names.as_slice(), !is_arrow(kind));
        auto id = FunctionId{script_.data_->functions.len()};
        FunctionInfo info{span,
                          rstd::move(name),
                          rstd::move(parameters),
                          function_scope,
                          rstd::move(body),
                          strict_,
                          simple,
                          kind,
                          has_parameter_expressions,
                          rstd::move(parameter_names)};
        info.may_use_arguments = !simple || arguments_references_ != references;
        info.body_expression_begin = first_expression;
        info.body_expression_end = script_.data_->expressions.len();
        script_.data_.get()->functions.push(rstd::move(info));
        return Ok(rstd::move(id));
    }
    auto rest_parameter() -> Result<Parameter, Diagnostic> {
        rstd_try(expect(Punctuator::Spread, LexicalGoal::RegExp));
        auto pattern = rstd_try(binding_pattern());
        auto span = script_.pattern(pattern).span;
        if (options_.typescript() && is(Punctuator::Colon))
            rstd_try(type_annotation());
        if (!is(Punctuator::RightParen))
            return Err(error("rest parameter must be last without an initializer or comma"_str));
        return Ok(Parameter{pattern, span, None(), true});
    }
    auto function_definition(usize begin, Option<JsString> name, bool declaration,
                             FunctionKind kind, Option<FunctionBounds> bounds = None(),
                             bool derived = false) -> Result<FunctionId, Diagnostic> {
        InGuard in_guard(allow_in_, true);
        InGuard arguments_guard(arguments_allowed_, true);
        bool asynchronous = kind == FunctionKind::Async || kind == FunctionKind::AsyncMethod ||
                            kind == FunctionKind::AsyncGenerator ||
                            kind == FunctionKind::AsyncGeneratorMethod;
        InGuard await_guard(await_reserved_, asynchronous);
        InGuard await_body_guard(await_allowed_, false);
        bool generator = kind == FunctionKind::Generator || kind == FunctionKind::GeneratorMethod ||
                         kind == FunctionKind::AsyncGenerator ||
                         kind == FunctionKind::AsyncGeneratorMethod;
        InGuard yield_guard(yield_reserved_, generator);
        InGuard yield_body_guard(yield_allowed_, false);
        auto outer_yields = yields_;
        auto outer_awaits = awaits_;
        auto outer_await_identifiers = await_identifiers_;
        if (options_.typescript() && is(Punctuator::Less)) {
            auto start = current_.span.begin;
            rstd_try(type_list(true));
            if (transform_)
                transform_->erase({start, previous_end_});
        }
        rstd_try(expect(Punctuator::LeftParen, LexicalGoal::RegExp));
        auto outer_scope = scope_;
        auto outer_strict = strict_;
        auto outer_function = in_function_;
        auto outer_new_target = new_target_allowed_;
        auto outer_super_property = super_property_allowed_;
        auto outer_super_call = super_call_allowed_;
        auto outer_legacy = legacy_;
        in_function_ = true;
        new_target_allowed_ = true;
        super_property_allowed_ = kind != FunctionKind::Ordinary &&
                                  kind != FunctionKind::Generator && kind != FunctionKind::Async &&
                                  kind != FunctionKind::AsyncGenerator;
        super_call_allowed_ = kind == FunctionKind::ClassConstructor && derived;
        legacy_ = None();
        scope_ = new_scope(true);
        Vec<Parameter> parameters;
        bool simple = true;
        while (!is(Punctuator::RightParen)) {
            if (kind == FunctionKind::Getter)
                return Err(error("getter cannot have parameters"_str));
            if (kind == FunctionKind::Setter && is(Punctuator::Spread))
                return Err(error("setter cannot have a rest parameter"_str));
            if (is(Punctuator::Spread)) {
                parameters.push(rstd_try(rest_parameter()));
                simple = false;
                break;
            }
            auto parameter = rstd_try(binding_pattern());
            auto span = script_.pattern(parameter).span;
            simple &= script_.pattern(parameter).data.is_Target();
            if (options_.typescript()) {
                if (is(Punctuator::Question)) {
                    if (transform_)
                        transform_->erase(current_.span);
                    rstd_try(advance(LexicalGoal::Div));
                }
                if (is(Punctuator::Colon))
                    rstd_try(type_annotation());
            }
            Option<ExpressionId> initializer;
            if (is(Punctuator::Assign)) {
                simple = false;
                rstd_try(advance(LexicalGoal::RegExp));
                initializer = Some(rstd_try(expression(2)));
            }
            parameters.push(Parameter{rstd::move(parameter), span, initializer});
            if (!is(Punctuator::Comma))
                break;
            if (kind == FunctionKind::Setter)
                return Err(error("setter requires exactly one parameter"_str));
            rstd_try(advance(LexicalGoal::RegExp));
        }
        if (kind == FunctionKind::Setter && parameters.len() != usize(1))
            return Err(error("setter requires exactly one parameter"_str));
        if (bounds.is_some() && current_.span.begin != bounds->parameters_end)
            return Err(error("invalid dynamic function parameter boundary"_str));
        rstd_try(expect(Punctuator::RightParen, LexicalGoal::Div));
        if (options_.typescript() && is(Punctuator::Colon))
            rstd_try(type_annotation());
        yield_allowed_ = generator;
        await_allowed_ = asynchronous;
        auto result = rstd_try(function_body(begin, rstd::move(name), declaration, kind,
                                             rstd::move(parameters), simple, bounds));
        yields_ = outer_yields;
        awaits_ = outer_awaits;
        await_identifiers_ = outer_await_identifiers;
        scope_ = outer_scope;
        strict_ = outer_strict;
        in_function_ = outer_function;
        new_target_allowed_ = outer_new_target;
        super_property_allowed_ = outer_super_property;
        super_call_allowed_ = outer_super_call;
        legacy_ = outer_legacy;
        return Ok(result);
    }
    auto arrow_definition(usize begin, Vec<ExpressionId> head, usize first_scope,
                          Option<Span> header_legacy = None(), Option<ExpressionId> rest = None(),
                          bool asynchronous = false) -> Result<ExpressionId, Diagnostic> {
        if (current_.line_before)
            return Err(error("line terminator before arrow"_str));
        InGuard await_parameter_guard(await_reserved_, asynchronous || await_reserved_);
        Vec<Parameter> parameters;
        bool simple = true;
        for (auto expression : head) {
            auto pattern = rstd_try(pattern_from(expression));
            rstd_try(validate_binding(pattern));
            Option<ExpressionId> initializer;
            if (script_.pattern(pattern).data.is_Default()) {
                const auto &value = script_.pattern(pattern).data.as_Default();
                initializer = Some(ExpressionId(value.initializer));
                pattern = value.target;
            }
            simple &= script_.pattern(pattern).data.is_Target() && initializer.is_none();
            parameters.push(Parameter{pattern, script_.pattern(pattern).span, initializer});
        }
        if (rest.is_some()) {
            auto pattern = rstd_try(pattern_from(*rest, false));
            rstd_try(validate_binding(pattern));
            parameters.push(Parameter{pattern, script_.pattern(pattern).span, None(), true});
            simple = false;
        }
        auto outer_scope = scope_;
        auto outer_strict = strict_;
        auto outer_function = in_function_;
        auto outer_legacy = legacy_;
        scope_ = new_scope(true);
        for (auto i = first_scope; i < scope_.index; ++i) {
            auto &parent = script_.data_.get()->scopes[i].parent;
            if (parent.is_some() && parent->index == outer_scope.index)
                parent = Some(ScopeId(scope_));
        }
        in_function_ = true;
        legacy_ = header_legacy;
        InGuard await_guard(await_reserved_, asynchronous);
        InGuard await_body_guard(await_allowed_, asynchronous);
        InGuard yield_guard(yield_reserved_, false);
        InGuard yield_body_guard(yield_allowed_, false);
        auto outer_yields = yields_;
        auto outer_awaits = awaits_;
        auto outer_await_identifiers = await_identifiers_;
        rstd_try(expect(Punctuator::Arrow, LexicalGoal::RegExp));
        auto result = rstd_try(function_body(
            begin, None(), false, asynchronous ? FunctionKind::AsyncArrow : FunctionKind::Arrow,
            rstd::move(parameters), simple));
        yields_ = outer_yields;
        awaits_ = outer_awaits;
        await_identifiers_ = outer_await_identifiers;
        scope_ = outer_scope;
        strict_ = outer_strict;
        in_function_ = outer_function;
        legacy_ = outer_legacy;
        return Ok(add(begin, ExpressionData::Function(result)));
    }
    auto parenthesized(bool allow_arrow) -> Result<ExpressionId, Diagnostic> {
        auto first_yield = yields_;
        auto first_await = awaits_;
        auto begin = current_.span.begin;
        auto first_scope = script_.data_->scopes.len();
        auto outer_legacy = legacy_;
        legacy_ = None();
        rstd_try(advance(LexicalGoal::RegExp));
        Vec<ExpressionId> items;
        Option<ExpressionId> rest;
        bool trailing_comma = false;
        bool typed = false;
        while (!is(Punctuator::RightParen)) {
            if (is(Punctuator::Spread)) {
                rstd_try(advance(LexicalGoal::RegExp));
                rest = Some(rstd_try(expression_with_in(2)));
                if (options_.typescript() && is(Punctuator::Colon))
                    rstd_try(type_annotation());
                if (!is(Punctuator::RightParen))
                    return Err(error("rest parameter must be last without a comma"_str));
                break;
            }
            auto item = rstd_try(expression_with_in(2, options_.typescript() && allow_arrow));
            if (options_.typescript() && is(Punctuator::Colon)) {
                typed = true;
                rstd_try(type_annotation());
                if (is(Punctuator::Assign)) {
                    rstd_try(advance(LexicalGoal::RegExp));
                    auto value = rstd_try(expression_with_in(2));
                    item = add(script_.expression(item).span.begin,
                               ExpressionData::Assignment(Punctuator::Assign, item, value));
                }
            }
            items.push(ExpressionId(item));
            if (!is(Punctuator::Comma))
                break;
            rstd_try(advance(LexicalGoal::RegExp));
            trailing_comma = is(Punctuator::RightParen);
        }
        rstd_try(expect(Punctuator::RightParen, LexicalGoal::Div));
        if (options_.typescript() && allow_arrow && is(Punctuator::Colon))
            rstd_try(try_type_before(Punctuator::Arrow));
        if (is(Punctuator::Arrow)) {
            if (yields_ != first_yield || awaits_ != first_await)
                return Err(error("yield or await is not allowed in arrow parameters"_str));
            if (!allow_arrow)
                return Err(error("arrow requires an assignment expression"_str));
            auto header_legacy = legacy_;
            legacy_ = outer_legacy;
            return arrow_definition(begin, rstd::move(items), first_scope, header_legacy,
                                    rstd::move(rest));
        }
        if (items.is_empty() || trailing_comma || rest.is_some() || typed)
            return Err(error("invalid parenthesized expression"_str));
        if (outer_legacy.is_some())
            legacy_ = outer_legacy;
        auto inner = items[usize()];
        for (usize i(1); i < items.len(); ++i) {
            auto span =
                Span{script_.expression(inner).span.begin, script_.expression(items[i]).span.end};
            inner = add(span.begin, ExpressionData::Binary(Punctuator::Comma, inner, items[i]));
            script_.data_.get()->expressions[inner.index].span = span;
        }
        return Ok(add(begin, ExpressionData::Parenthesized(inner)));
    }
    auto bare_arrow(ExpressionId id) const -> bool {
        const auto &data = script_.expression(id).data;
        return data.is_Function() && is_arrow(script_.function(data.as_Function().function).kind);
    }
    auto ends_with_arrow(ExpressionId id) const -> bool {
        for (;;) {
            const auto &data = script_.expression(id).data;
            if (data.is_Assignment())
                id = data.as_Assignment().value;
            else if (data.is_Conditional())
                id = data.as_Conditional().alternate;
            else if (data.is_Binary() && data.as_Binary().op == Punctuator::Comma)
                id = data.as_Binary().right;
            else
                return bare_arrow(id);
        }
    }
    auto expression_element() -> Result<ExpressionElement, Diagnostic> {
        auto begin = current_.span.begin;
        bool spread = is(Punctuator::Spread);
        if (spread)
            rstd_try(advance(LexicalGoal::RegExp));
        auto value = rstd_try(expression(2));
        return Ok(ExpressionElement{value, spread, {begin, previous_end_}});
    }
    auto arguments(bool *trailing_comma = nullptr) -> Result<Vec<ExpressionElement>, Diagnostic> {
        InGuard in_guard(allow_in_, true);
        rstd_try(expect(Punctuator::LeftParen, LexicalGoal::RegExp));
        Vec<ExpressionElement> values;
        while (!is(Punctuator::RightParen)) {
            values.push(rstd_try(expression_element()));
            if (!is(Punctuator::Comma))
                break;
            rstd_try(advance(LexicalGoal::RegExp));
            if (trailing_comma)
                *trailing_comma = is(Punctuator::RightParen);
        }
        rstd_try(expect(Punctuator::RightParen, LexicalGoal::Div));
        return Ok(rstd::move(values));
    }
    auto template_literal(bool tagged) -> Result<ExpressionId, Diagnostic> {
        auto begin = current_.span.begin;
        Vec<TemplatePart> parts;
        Vec<ExpressionId> substitutions;
        for (;;) {
            auto &piece = current_.data.as_Template();
            if (!tagged && piece.cooked.is_none())
                return Err(error("invalid template escape"_str));
            if (parts.len() == usize(0xffffffffu))
                return Err(error("too many template strings"_str));
            bool tail = piece.tail;
            parts.push(TemplatePart{piece.raw, rstd::move(piece.cooked)});
            rstd_try(advance(tail ? LexicalGoal::Div : LexicalGoal::RegExp));
            if (tail)
                break;
            substitutions.push(rstd_try(expression_with_in(1)));
            if (!is(Punctuator::RightBrace))
                return Err(error("expected template substitution closing brace"_str));
            rstd_assert(lookahead_.is_none());
            current_ = rstd_try(lexer_.continue_template(current_));
        }
        return Ok(
            add(begin, ExpressionData::Template(rstd::move(parts), rstd::move(substitutions))));
    }
    auto dotted_member(usize begin, ExpressionId value) -> Result<ExpressionId, Diagnostic> {
        rstd_try(advance(LexicalGoal::Div));
        if (current_.data.is_PrivateIdentifier()) {
            auto name = rstd_try(private_reference());
            return Ok(add(begin, ExpressionData::PrivateMember(value, rstd::move(name))));
        }
        if (!current_.data.is_Identifier())
            return Err(error("expected property name"_str));
        auto key_begin = current_.span.begin;
        auto key = Value::String(current_.data.as_Identifier().value);
        rstd_try(advance(LexicalGoal::Div));
        auto key_id = add(key_begin, ExpressionData::Literal(rstd::move(key)));
        return Ok(add(begin, ExpressionData::Member(value, key_id)));
    }
    auto decorator_list() -> Result<Vec<ExpressionId>, Diagnostic> {
        Vec<ExpressionId> result;
        while (is(Punctuator::At)) {
            rstd_try(advance(LexicalGoal::RegExp));
            if (is(Punctuator::LeftParen)) {
                result.push(rstd_try(parenthesized(false)));
                continue;
            }
            if (!current_.data.is_Identifier())
                return Err(error("expected decorator name"_str));
            auto begin = current_.span.begin;
            auto value = rstd_try(primary(false));
            if (!script_.expression(value).data.is_Identifier())
                return Err(error("invalid decorator name"_str));
            while (is(Punctuator::Dot))
                value = rstd_try(dotted_member(begin, value));
            if (is(Punctuator::LeftParen)) {
                auto args = rstd_try(arguments());
                value = add(begin, ExpressionData::Call(value, rstd::move(args)));
            }
            result.push(ExpressionId(value));
        }
        return Ok(rstd::move(result));
    }
    auto postfix(bool allow_calls = true, bool allow_arrow = false)
        -> Result<ExpressionId, Diagnostic> {
        auto value = rstd_try(primary(allow_arrow));
        if (!allow_calls && script_.expression(value).data.is_SuperCall())
            return Err(error("super call cannot be the operand of new"_str));
        if (bare_arrow(value))
            return Ok(value);
        auto chain_begin = script_.expression(value).span.begin;
        Vec<ChainLink> links;
        for (;;) {
            auto begin = script_.expression(value).span.begin;
            bool optional = is(Punctuator::OptionalChain);
            auto link_begin = current_.span.begin;
            if (optional) {
                if (!allow_calls)
                    return Err(error("optional chain cannot be an ungrouped new operand"_str));
                rstd_try(advance(LexicalGoal::Div));
            }
            if (options_.typescript()) {
                if (is(Punctuator::Less))
                    rstd_try(try_type_before(Punctuator::LeftParen));
                else if (!optional && !current_.line_before && is(Punctuator::Not)) {
                    if (transform_)
                        transform_->erase(current_.span);
                    rstd_try(advance(LexicalGoal::Div));
                    continue;
                }
            }
            if (optional || !links.is_empty()) {
                Option<ChainLinkData> link;
                if (is(Punctuator::LeftParen))
                    link = Some(ChainLinkData::Call(rstd_try(arguments())));
                else if (is(Punctuator::LeftBracket)) {
                    rstd_try(advance(LexicalGoal::RegExp));
                    auto key = rstd_try(expression_with_in(1));
                    rstd_try(expect(Punctuator::RightBracket, LexicalGoal::Div));
                    link = Some(ChainLinkData::Member(key));
                } else if (optional || is(Punctuator::Dot)) {
                    if (!optional)
                        rstd_try(advance(LexicalGoal::Div));
                    if (current_.data.is_PrivateIdentifier())
                        link = Some(ChainLinkData::Private(rstd_try(private_reference())));
                    else if (current_.data.is_Identifier()) {
                        auto key_begin = current_.span.begin;
                        auto key = Value::String(current_.data.as_Identifier().value);
                        rstd_try(advance(LexicalGoal::Div));
                        link = Some(ChainLinkData::Member(
                            add(key_begin, ExpressionData::Literal(rstd::move(key)))));
                    } else
                        return Err(error("expected optional chain property or call"_str));
                } else if (current_.data.is_Template() && current_.data.as_Template().head)
                    return Err(error("optional chain cannot be a template tag"_str));
                else
                    break;
                links.push(ChainLink{rstd::move(*link), optional, {link_begin, previous_end_}});
                continue;
            }
            if (is(Punctuator::Dot)) {
                value = rstd_try(dotted_member(begin, value));
            } else if (is(Punctuator::LeftBracket)) {
                rstd_try(advance(LexicalGoal::RegExp));
                auto key = rstd_try(expression_with_in(1));
                rstd_try(expect(Punctuator::RightBracket, LexicalGoal::Div));
                value = add(begin, ExpressionData::Member(value, key));
            } else if (current_.data.is_Template() && current_.data.as_Template().head) {
                auto literal = rstd_try(template_literal(true));
                value = add(begin, ExpressionData::TaggedTemplate(value, literal));
            } else if (allow_calls && is(Punctuator::LeftParen)) {
                const auto &callee = script_.expression(value);
                bool async_head =
                    callee.data.is_Identifier() &&
                    script_.source().slice(callee.span) == JsString::from_utf8("async"_str);
                bool line_before = current_.line_before;
                auto first_scope = script_.data_->scopes.len();
                auto first_yield = yields_, first_await = awaits_,
                     first_identifier = await_identifiers_;
                auto outer_legacy = legacy_;
                if (async_head)
                    legacy_ = None();
                bool trailing_comma = false;
                auto values = rstd_try(arguments(&trailing_comma));
                if (async_head && is(Punctuator::Arrow)) {
                    if (!allow_arrow || line_before || yields_ != first_yield ||
                        awaits_ != first_await || await_identifiers_ != first_identifier)
                        return Err(error("invalid async arrow parameters"_str));
                    Vec<ExpressionId> head;
                    Option<ExpressionId> rest;
                    for (usize i; i < values.len(); ++i) {
                        if (values[i].spread) {
                            if (i + usize(1) != values.len() || trailing_comma)
                                return Err(
                                    error("rest parameter must be last without a comma"_str));
                            rest = Some(ExpressionId(values[i].expression));
                        } else
                            head.push(ExpressionId(values[i].expression));
                    }
                    auto header_legacy = legacy_;
                    legacy_ = outer_legacy;
                    return arrow_definition(begin, rstd::move(head), first_scope, header_legacy,
                                            rstd::move(rest), true);
                }
                if (outer_legacy.is_some())
                    legacy_ = outer_legacy;
                value = add(begin, ExpressionData::Call(value, rstd::move(values)));
            } else
                break;
        }
        if (!links.is_empty())
            value = add(chain_begin, ExpressionData::OptionalChain(value, rstd::move(links)));
        return Ok(rstd::move(value));
    }
    struct PropertyName {
        ExpressionId expression;
        bool computed;
        Option<JsString> identifier;
    };
    auto property_name() -> Result<PropertyName, Diagnostic> {
        auto begin = current_.span.begin;
        if (is(Punctuator::LeftBracket)) {
            rstd_try(advance(LexicalGoal::RegExp));
            auto value = rstd_try(expression(2));
            rstd_try(expect(Punctuator::RightBracket, LexicalGoal::Div));
            return Ok(PropertyName{value, true, None()});
        }
        if (current_.data.is_Identifier()) {
            auto name = current_.data.as_Identifier().value;
            rstd_try(advance(LexicalGoal::Div));
            auto value = add(begin, ExpressionData::Literal(Value::String(name)));
            return Ok(PropertyName{value, false, Some(rstd::move(name))});
        }
        if (current_.data.is_String() || current_.data.is_Number() || current_.data.is_BigInt())
            return Ok(PropertyName{rstd_try(primary()), false, None()});
        return Err(error("expected property name"_str));
    }
    struct ParsedClassName {
        ClassElementName name;
        Option<JsString> literal;
    };
    auto class_element_name() -> Result<ParsedClassName, Diagnostic> {
        if (current_.data.is_PrivateIdentifier()) {
            auto name = current_.data.as_PrivateIdentifier().value;
            if (name == JsString::from_utf8("constructor"_str))
                return Err(error("invalid private constructor name"_str));
            rstd_try(advance(LexicalGoal::Div));
            return Ok(ParsedClassName{ClassElementName::Private(rstd::move(name)), None()});
        }
        auto name = rstd_try(property_name());
        Option<JsString> literal;
        const auto &data = script_.expression(name.expression).data;
        if (!name.computed && data.is_Literal() && data.as_Literal().value.is_String())
            literal = Some(JsString(data.as_Literal().value.as_String().value));
        return Ok(ParsedClassName{ClassElementName::Public(name.expression), rstd::move(literal)});
    }
    static auto starts_element_name(const TokenData &next, bool private_names) -> bool {
        return (private_names && next.is_PrivateIdentifier()) || next.is_Identifier() ||
               next.is_Number() || next.is_String() || next.is_BigInt() ||
               (next.is_Punctuator() && next.as_Punctuator().value == Punctuator::LeftBracket);
    }
    auto method_prefix(bool private_names = false) -> Result<FunctionKind, Diagnostic> {
        FunctionKind method_kind = FunctionKind::Method;
        if (is(Punctuator::Star)) {
            rstd_try(advance(LexicalGoal::Div));
            return Ok(FunctionKind::GeneratorMethod);
        }
        if (keyword("get"_str) || keyword("set"_str) || keyword("async"_str)) {
            auto *next = rstd_try(peek_token());
            bool name_follows = starts_element_name(next->data, private_names);
            if (keyword("async"_str)) {
                if (!next->line_before &&
                    (name_follows || (next->data.is_Punctuator() &&
                                      next->data.as_Punctuator().value == Punctuator::Star))) {
                    rstd_try(advance(LexicalGoal::Div));
                    if (is(Punctuator::Star)) {
                        rstd_try(advance(LexicalGoal::Div));
                        method_kind = FunctionKind::AsyncGeneratorMethod;
                    } else
                        method_kind = FunctionKind::AsyncMethod;
                }
            } else if (name_follows) {
                method_kind = keyword("get"_str) ? FunctionKind::Getter : FunctionKind::Setter;
                rstd_try(advance(LexicalGoal::Div));
            }
        }
        return Ok(method_kind);
    }
    auto object_property() -> Result<ObjectEntry, Diagnostic> {
        auto property_begin = current_.span.begin;
        auto method_kind = rstd_try(method_prefix());
        bool accessor = method_kind != FunctionKind::Method;
        auto name = rstd_try(property_name());
        ObjectEntryKind kind = ObjectEntryKind::Data;
        ExpressionId value;
        if (accessor || is(Punctuator::LeftParen)) {
            auto function =
                rstd_try(function_definition(property_begin, None(), false, method_kind));
            value = add(property_begin, ExpressionData::Function(function));
            kind = ObjectEntryKind::Method;
        } else if (is(Punctuator::Colon)) {
            const auto &key = script_.expression(name.expression).data;
            if (!name.computed && key.is_Literal() && key.as_Literal().value.is_String() &&
                key.as_Literal().value.as_String().value == JsString::from_utf8("__proto__"_str)) {
                kind = ObjectEntryKind::Prototype;
            }
            rstd_try(advance(LexicalGoal::RegExp));
            value = rstd_try(expression(2));
        } else {
            if (name.identifier.is_none() || reserved_word(*name.identifier) ||
                (strict_ && strict_reserved_word(*name.identifier)) ||
                (!arguments_allowed_ && *name.identifier == arguments_name_) ||
                (await_identifier_reserved() &&
                 *name.identifier == JsString::from_utf8("await"_str)) ||
                (yield_reserved_ && *name.identifier == JsString::from_utf8("yield"_str)))
                return Err(error("invalid shorthand property"_str));
            if (*name.identifier == JsString::from_utf8("await"_str))
                ++await_identifiers_;
            value = add(property_begin, ExpressionData::Identifier(*name.identifier));
            if (is(Punctuator::Assign)) {
                rstd_try(assignment_target(value));
                rstd_try(advance(LexicalGoal::RegExp));
                auto initializer = rstd_try(expression(2));
                value = add(property_begin,
                            ExpressionData::Assignment(Punctuator::Assign, value, initializer));
                kind = ObjectEntryKind::CoverInitialized;
            }
        }
        return Ok(ObjectEntry::Property(kind, name.expression, value, name.computed));
    }
    auto object_literal() -> Result<ExpressionId, Diagnostic> {
        InGuard in_guard(allow_in_, true);
        auto begin = current_.span.begin;
        rstd_try(advance(LexicalGoal::Div));
        Vec<ObjectEntry> entries;
        bool trailing_comma = false;
        while (!is(Punctuator::RightBrace)) {
            if (is(Punctuator::Spread)) {
                auto element = rstd_try(expression_element());
                entries.push(ObjectEntry::Spread(element.expression, element.span));
            } else
                entries.push(rstd_try(object_property()));
            if (!is(Punctuator::Comma))
                break;
            rstd_try(advance(LexicalGoal::Div));
            trailing_comma = is(Punctuator::RightBrace);
        }
        rstd_try(expect(Punctuator::RightBrace, LexicalGoal::Div));
        return Ok(add(begin, ExpressionData::Object(rstd::move(entries), trailing_comma)));
    }
    auto array_literal() -> Result<ExpressionId, Diagnostic> {
        InGuard in_guard(allow_in_, true);
        auto begin = current_.span.begin;
        rstd_try(advance(LexicalGoal::RegExp));
        Vec<Option<ExpressionElement>> elements;
        bool trailing_comma = false;
        while (!is(Punctuator::RightBracket)) {
            if (is(Punctuator::Comma))
                elements.push(None<ExpressionElement>());
            else
                elements.push(Some(rstd_try(expression_element())));
            if (!is(Punctuator::Comma))
                break;
            rstd_try(advance(LexicalGoal::RegExp));
            trailing_comma = is(Punctuator::RightBracket);
        }
        rstd_try(expect(Punctuator::RightBracket, LexicalGoal::Div));
        return Ok(add(begin, ExpressionData::Array(rstd::move(elements), trailing_comma)));
    }
    auto class_initializer(bool block) -> Result<FunctionId, Diagnostic> {
        auto begin = current_.span.begin;
        InGuard arguments_guard(arguments_allowed_, false);
        InGuard function_guard(in_function_, false);
        InGuard target_guard(new_target_allowed_, true);
        InGuard property_guard(super_property_allowed_, true);
        InGuard call_guard(super_call_allowed_, false);
        InGuard await_guard(await_reserved_, block);
        InGuard await_body_guard(await_allowed_, false);
        InGuard yield_guard(yield_reserved_, false);
        InGuard yield_body_guard(yield_allowed_, false);
        auto outer_await_identifiers = await_identifiers_;
        auto outer_scope = scope_;
        auto outer_legacy = legacy_;
        legacy_ = None();
        scope_ = new_scope(true);
        FunctionId function;
        if (block)
            function =
                rstd_try(function_body(begin, None(), false, FunctionKind::StaticBlock, {}, true));
        else {
            rstd_try(expect(Punctuator::Assign, LexicalGoal::RegExp));
            auto expression = rstd_try(this->expression(2));
            function = FunctionId{script_.data_->functions.len()};
            script_.data_.get()->functions.push(FunctionInfo{{begin, previous_end_},
                                                             None(),
                                                             {},
                                                             scope_,
                                                             {},
                                                             true,
                                                             true,
                                                             FunctionKind::FieldInitializer,
                                                             false,
                                                             {},
                                                             Some(expression)});
        }
        await_identifiers_ = outer_await_identifiers;
        scope_ = outer_scope;
        legacy_ = outer_legacy;
        return Ok(function);
    }
    auto class_definition(bool declaration) -> Result<ClassId, Diagnostic> {
        if (depth_ >= options_.max_depth)
            return Err(error("parser nesting limit exceeded"_str, DiagnosticKind::ResourceLimit));
        DepthGuard depth(depth_);
        auto begin = current_.span.begin;
        auto decorators = rstd_try(decorator_list());
        if (!keyword("class"_str))
            return Err(error("expected class after decorators"_str));
        InGuard strict_guard(strict_, true);
        InGuard in_guard(allow_in_, true);
        rstd_try(advance(LexicalGoal::Div));
        Option<JsString> name;
        if (current_.data.is_Identifier() && !keyword("extends"_str))
            name = Some(rstd_try(binding_name(true)));
        else if (declaration)
            return Err(error("class declaration requires a name"_str));
        if (name.is_some() && *name == JsString::from_utf8("await"_str))
            ++await_identifiers_;
        auto outer_scope = scope_;
        scope_ = new_scope();
        if (name.is_some())
            declare(*name, {begin, previous_end_}, DeclarationKind::Const);
        Option<ExpressionId> heritage;
        if (keyword("extends"_str)) {
            rstd_try(advance(LexicalGoal::RegExp));
            heritage = Some(rstd_try(postfix(true)));
        }
        rstd_try(expect(Punctuator::LeftBrace, LexicalGoal::Div));
        auto outer_private_scope = private_scope_;
        private_scope_ = private_scopes_.len();
        private_scopes_.push(PrivateScope{Some(usize(outer_private_scope)), {}});
        Option<FunctionId> constructor;
        Vec<ClassElement> elements;
        while (!is(Punctuator::RightBrace)) {
            if (current_.data.is_End())
                return Err(error("unterminated class body"_str));
            if (is(Punctuator::Semicolon)) {
                rstd_try(advance(LexicalGoal::Div));
                continue;
            }
            auto annotations = rstd_try(decorator_list());
            auto method_begin = current_.span.begin;
            bool static_ = false;
            if (keyword("static"_str)) {
                auto *next = rstd_try(peek_token());
                bool own_name = next->data.is_Punctuator() &&
                                (next->data.as_Punctuator().value == Punctuator::LeftParen ||
                                 next->data.as_Punctuator().value == Punctuator::Assign ||
                                 next->data.as_Punctuator().value == Punctuator::Semicolon ||
                                 next->data.as_Punctuator().value == Punctuator::RightBrace);
                if (!own_name) {
                    static_ = true;
                    rstd_try(advance(LexicalGoal::Div));
                    if (is(Punctuator::LeftBrace)) {
                        if (!annotations.is_empty())
                            return Err(error("cannot decorate a static block"_str));
                        elements.push(ClassElement::StaticBlock(rstd_try(class_initializer(true))));
                        continue;
                    }
                    method_begin = current_.span.begin;
                }
            }
            bool accessor = false;
            if (keyword("accessor"_str)) {
                auto *next = rstd_try(peek_token());
                accessor = !next->line_before && starts_element_name(next->data, true);
                if (accessor)
                    rstd_try(advance(LexicalGoal::Div));
            }
            auto kind = FunctionKind::Method;
            if (!accessor)
                kind = rstd_try(method_prefix(true));
            auto key = rstd_try(class_element_name());
            const auto &literal_name = key.literal;
            bool is_constructor = !static_ && literal_name.is_some() &&
                                  *literal_name == JsString::from_utf8("constructor"_str);
            if (static_ && literal_name.is_some() &&
                *literal_name == JsString::from_utf8("prototype"_str))
                return Err(error("static prototype is not a valid class method"_str));
            if (!is(Punctuator::LeftParen)) {
                if (kind != FunctionKind::Method)
                    return Err(error("expected accessor parameters"_str));
                if (literal_name.is_some() &&
                    *literal_name == JsString::from_utf8("constructor"_str))
                    return Err(error("constructor is not a valid field name"_str));
                if (key.name.is_Private())
                    rstd_try(declare_private(key.name.as_Private().name, 4, static_));
                Option<FunctionId> initializer;
                if (is(Punctuator::Assign))
                    initializer = Some(rstd_try(class_initializer(false)));
                if (is(Punctuator::Semicolon))
                    rstd_try(advance(LexicalGoal::Div));
                else if (!is(Punctuator::RightBrace) && !current_.line_before)
                    return Err(error("expected class field terminator"_str));
                elements.push(ClassElement::Field(rstd::move(key.name), initializer, static_,
                                                  accessor, rstd::move(annotations)));
                continue;
            }
            if (accessor || (is_constructor && !annotations.is_empty()))
                return Err(error("invalid class element modifier"_str));
            if (is_constructor) {
                if (kind != FunctionKind::Method || constructor.is_some())
                    return Err(error("invalid or duplicate class constructor"_str));
                kind = FunctionKind::ClassConstructor;
            }
            if (key.name.is_Private())
                rstd_try(declare_private(key.name.as_Private().name,
                                         kind == FunctionKind::Getter   ? 1
                                         : kind == FunctionKind::Setter ? 2
                                                                        : 4,
                                         static_));
            auto function = rstd_try(
                function_definition(method_begin, None(), false, kind, None(), heritage.is_some()));
            if (is_constructor)
                constructor = Some(FunctionId(function));
            else
                elements.push(ClassElement::Method(rstd::move(key.name), function, static_,
                                                   rstd::move(annotations)));
        }
        rstd_try(advance(declaration ? LexicalGoal::RegExp : LexicalGoal::Div));
        auto span = Span{begin, previous_end_};
        if (constructor.is_none()) {
            auto function = FunctionId{script_.data_->functions.len()};
            scope_ = new_scope(true);
            script_.data_.get()->functions.push(FunctionInfo{
                span, None(), {}, scope_, {}, true, true, FunctionKind::DefaultClassConstructor});
            constructor = Some(function);
        }
        scope_ = outer_scope;
        Vec<JsString> private_names;
        for (const auto &name : private_scopes_[private_scope_].declarations)
            private_names.push(JsString(name.name));
        private_scope_ = outer_private_scope;
        auto id = ClassId{script_.data_->classes.len()};
        script_.data_.get()->classes.push(ClassInfo{span, rstd::move(name), heritage, *constructor,
                                                    rstd::move(elements), rstd::move(private_names),
                                                    rstd::move(decorators)});
        return Ok(id);
    }
    auto jsx_factory(usize begin) -> Result<ExpressionId, Diagnostic> {
        auto name = JsString::from_utf8("jsx"_str);
        if (!options_.jsx_runtime.is_empty()) {
            if (!script_.is_module())
                return Err(error("automatic JSX runtime imports require a module"_str));
            auto local = JsString::from_utf8("*jsx*"_str);
            if (!jsx_imported_) {
                auto request = record_module_request(JsString::from_utf8(options_.jsx_runtime), {},
                                                     {begin, previous_end_});
                auto &module = *script_.data_.get();
                module.scopes[usize()].lexical_names.push(
                    DeclaredName{local, {begin, previous_end_}, DeclarationKind::Import});
                module.import_entries.push(
                    ImportEntry{request, ImportNameKind::Named, rstd::move(name), JsString(local)});
                jsx_imported_ = true;
            }
            name = rstd::move(local);
        }
        return Ok(add(begin, ExpressionData::Identifier(rstd::move(name))));
    }
    auto jsx_name() -> Result<JsString, Diagnostic> {
        if (!current_.data.is_Identifier())
            return Err(error("expected JSX name"_str));
        auto name = current_.data.as_Identifier().value;
        rstd_try(advance(LexicalGoal::JSXTag));
        if (is(Punctuator::Colon)) {
            rstd_try(advance(LexicalGoal::JSXTag));
            if (!current_.data.is_Identifier())
                return Err(error("expected JSX name after namespace"_str));
            name = name.concat(JsString::from_utf8(":"_str))
                       .concat(current_.data.as_Identifier().value);
            rstd_try(advance(LexicalGoal::JSXTag));
        }
        return Ok(rstd::move(name));
    }
    auto jsx_type(Vec<JsString> &path, usize begin) -> Result<ExpressionId, Diagnostic> {
        if (is(Punctuator::Greater))
            return Ok(add(begin, ExpressionData::Literal(Value::Null())));
        auto start = current_.span.begin;
        auto first = rstd_try(jsx_name());
        path.push(JsString(first));
        auto initial = first.at(usize()).to_primitive();
        bool non_identifier = false;
        for (auto unit : first.units())
            non_identifier |= unit == u16('-') || unit == u16(':');
        if ((non_identifier || (initial >= 'a' && initial <= 'z')) && !is(Punctuator::Dot))
            return Ok(add(start, ExpressionData::Literal(Value::String(rstd::move(first)))));
        bool receiver = first.equals_ascii("this"_str);
        if (transform_ && is(Punctuator::Dot) && !receiver &&
            (non_identifier || reserved_word(first) || strict_reserved_word(first) ||
             first.equals_ascii("await"_str)))
            return Err(Diagnostic{DiagnosticKind::UnsupportedFeature,
                                  {start, previous_end_},
                                  "cannot emit this JSX tag as a JavaScript identifier"_str});
        auto type = receiver ? add(start, ExpressionData::This())
                             : add(start, ExpressionData::Identifier(rstd::move(first)));
        while (is(Punctuator::Dot)) {
            rstd_try(advance(LexicalGoal::JSXTag));
            auto key_begin = current_.span.begin;
            auto name = rstd_try(jsx_name());
            path.push(JsString(name));
            auto key = add(key_begin, ExpressionData::Literal(Value::String(rstd::move(name))));
            type = add(start, ExpressionData::Member(type, key));
        }
        return Ok(rstd::move(type));
    }
    auto jsx_attribute() -> Result<ObjectEntry, Diagnostic> {
        auto begin = current_.span.begin;
        if (is(Punctuator::LeftBrace)) {
            if (transform_)
                transform_->replace(current_.span, {});
            rstd_try(advance(LexicalGoal::Div));
            if (!is(Punctuator::Spread))
                return Err(error("expected JSX spread attribute"_str));
            auto item = rstd_try(expression_element());
            if (transform_)
                transform_->replace(current_.span, ","_Str);
            rstd_try(expect(Punctuator::RightBrace, LexicalGoal::JSXTag));
            return Ok(ObjectEntry::Spread(item.expression, item.span));
        }
        auto name = rstd_try(jsx_name());
        if (transform_)
            transform_->attribute({begin, previous_end_}, name);
        auto key = add(begin, ExpressionData::Literal(Value::String(rstd::move(name))));
        ExpressionId value;
        if (!is(Punctuator::Assign)) {
            value = add(begin, ExpressionData::Literal(Value::Boolean(true)));
            if (transform_)
                transform_->insert(previous_end_, "true"_Str);
        } else {
            if (transform_)
                transform_->replace(current_.span, {});
            rstd_try(advance(LexicalGoal::JSXTag));
            auto start = current_.span.begin;
            if (current_.data.is_String()) {
                auto text = current_.data.as_String().value;
                if (transform_)
                    transform_->text(current_.span, text);
                rstd_try(advance(LexicalGoal::JSXTag));
                value = add(start, ExpressionData::Literal(Value::String(rstd::move(text))));
            } else if (is(Punctuator::LeftBrace)) {
                if (transform_)
                    transform_->replace(current_.span, "("_Str);
                rstd_try(advance(LexicalGoal::RegExp));
                value = rstd_try(expression_with_in(2));
                if (transform_)
                    transform_->replace(current_.span, ")"_Str);
                rstd_try(expect(Punctuator::RightBrace, LexicalGoal::JSXTag));
            } else if (is(Punctuator::Less)) {
                rstd_try(advance(LexicalGoal::JSXTag));
                value = rstd_try(jsx_element(start, LexicalGoal::JSXTag));
            } else
                return Err(error("expected JSX attribute value"_str));
        }
        if (transform_)
            transform_->insert(previous_end_, ","_Str);
        return Ok(ObjectEntry::Property(ObjectEntryKind::Data, key, value, false));
    }
    auto jsx_children(const Vec<JsString> &path, Vec<ObjectEntry> &props, usize site)
        -> Result<rstd::empty, Diagnostic> {
        auto marker = transform_ ? transform_->children(current_.span) : usize();
        rstd_try(advance(LexicalGoal::JSXChild));
        auto begin = current_.span.begin;
        Vec<Option<ExpressionElement>> children;
        usize closing{};
        for (;;) {
            auto start = current_.span.begin;
            auto separate = [&] {
                if (transform_ && !children.is_empty())
                    transform_->insert(start, ","_Str);
            };
            ExpressionId value;
            if (current_.data.is_String()) {
                auto text = current_.data.as_String().value;
                rstd_try(advance(LexicalGoal::JSXChild));
                if (text.length() == usize()) {
                    if (transform_)
                        transform_->replace({start, previous_end_}, {});
                    continue;
                }
                separate();
                if (transform_)
                    transform_->text({start, previous_end_}, text);
                value = add(start, ExpressionData::Literal(Value::String(rstd::move(text))));
            } else if (is(Punctuator::LeftBrace)) {
                rstd_try(advance(LexicalGoal::RegExp));
                if (is(Punctuator::RightBrace)) {
                    if (transform_)
                        transform_->replace({start, current_.span.end}, {});
                    rstd_try(advance(LexicalGoal::JSXChild));
                    continue;
                }
                separate();
                if (transform_)
                    transform_->replace({start, previous_end_}, "("_Str);
                value = rstd_try(expression_with_in(1));
                if (transform_)
                    transform_->replace(current_.span, ")"_Str);
                rstd_try(expect(Punctuator::RightBrace, LexicalGoal::JSXChild));
            } else if (is(Punctuator::Less)) {
                rstd_try(advance(LexicalGoal::JSXTag));
                if (is(Punctuator::Slash)) {
                    closing = start;
                    break;
                }
                separate();
                value = rstd_try(jsx_element(start, LexicalGoal::JSXChild));
            } else
                return Err(error("unterminated JSX element"_str));
            children.push(Some(ExpressionElement{value, false, {start, previous_end_}}));
        }
        auto count = children.len();
        if (!children.is_empty()) {
            auto key = add(
                begin, ExpressionData::Literal(Value::String(JsString::from_utf8("children"_str))));
            auto value = children.len() == usize(1)
                             ? children[usize()]->expression
                             : add(begin, ExpressionData::Array(rstd::move(children), false));
            props.push(ObjectEntry::Property(ObjectEntryKind::Data, key, value, false));
        }
        rstd_try(advance(LexicalGoal::JSXTag));
        for (usize i{}; i < path.len(); ++i) {
            if (i != usize())
                rstd_try(expect(Punctuator::Dot, LexicalGoal::JSXTag));
            auto span = current_.span;
            if (rstd_try(jsx_name()) != path[i])
                return Err(Diagnostic{DiagnosticKind::SyntaxError, span,
                                      "mismatched JSX closing tag"_str});
        }
        if (!is(Punctuator::Greater))
            return Err(error("expected end of JSX closing tag"_str));
        if (transform_) {
            transform_->finish_children(marker, count);
            transform_->close({closing, current_.span.end}, site, count > usize(1));
        }
        return Ok(rstd::empty{});
    }
    auto jsx_element(usize begin, LexicalGoal after) -> Result<ExpressionId, Diagnostic> {
        if (depth_ >= options_.max_depth)
            return Err(error("parser nesting limit exceeded"_str, DiagnosticKind::ResourceLimit));
        DepthGuard guard(depth_);
        InGuard in_guard(allow_in_, true);
        auto factory = rstd_try(jsx_factory(begin));
        auto site = add(begin, ExpressionData::Literal(Value::Number(begin.to_primitive())));
        Vec<JsString> path;
        auto type = rstd_try(jsx_type(path, begin));
        if (options_.typescript() && is(Punctuator::Less))
            rstd_try(type_list(false, LexicalGoal::JSXTag));
        if (transform_)
            transform_->open({begin, previous_end_}, path,
                             script_.expression(type).data.is_Literal());
        Vec<ObjectEntry> props;
        while (!is(Punctuator::Greater) && !is(Punctuator::Slash))
            props.push(rstd_try(jsx_attribute()));
        if (is(Punctuator::Slash)) {
            auto slash = current_.span.begin;
            rstd_try(advance(LexicalGoal::JSXTag));
            if (transform_)
                transform_->close({slash, current_.span.end}, begin, false);
        } else {
            rstd_try(jsx_children(path, props, begin));
        }
        rstd_try(expect(Punctuator::Greater, after));
        auto object = add(begin, ExpressionData::Object(rstd::move(props), false));
        Vec<ExpressionElement> args;
        ExpressionId inputs[] = {type, object, site};
        for (auto id : inputs)
            args.push(ExpressionElement{id, false, script_.expression(id).span});
        return Ok(add(begin, ExpressionData::Call(factory, rstd::move(args))));
    }
    auto primary(bool allow_arrow = false) -> Result<ExpressionId, Diagnostic> {
        auto begin = current_.span.begin;
        if (options_.jsx() && is(Punctuator::Less)) {
            rstd_try(advance(LexicalGoal::JSXTag));
            return jsx_element(begin, LexicalGoal::Div);
        }
        if (is(Punctuator::LeftBrace))
            return object_literal();
        if (is(Punctuator::LeftBracket))
            return array_literal();
        if (keyword("class"_str) || is(Punctuator::At))
            return Ok(add(begin, ExpressionData::Class(rstd_try(class_definition(false)))));
        if (keyword("super"_str)) {
            if (!super_property_allowed_ && !super_call_allowed_)
                return Err(error("super is not available in this context"_str));
            rstd_try(advance(LexicalGoal::Div));
            if (is(Punctuator::LeftParen)) {
                if (!super_call_allowed_)
                    return Err(error("super call requires a derived constructor"_str));
                return Ok(add(begin, ExpressionData::SuperCall(rstd_try(arguments()))));
            }
            if (!super_property_allowed_)
                return Err(error("super property is not available"_str));
            ExpressionId key;
            if (is(Punctuator::Dot)) {
                rstd_try(advance(LexicalGoal::Div));
                if (!current_.data.is_Identifier())
                    return Err(error("expected super property name"_str));
                auto key_begin = current_.span.begin;
                auto value = Value::String(current_.data.as_Identifier().value);
                rstd_try(advance(LexicalGoal::Div));
                key = add(key_begin, ExpressionData::Literal(rstd::move(value)));
            } else if (is(Punctuator::LeftBracket)) {
                rstd_try(advance(LexicalGoal::RegExp));
                key = rstd_try(expression_with_in(1));
                rstd_try(expect(Punctuator::RightBracket, LexicalGoal::Div));
            } else {
                return Err(error("expected super property access"_str));
            }
            return Ok(add(begin, ExpressionData::SuperProperty(key)));
        }
        if (keyword("import"_str)) {
            auto keyword_span = current_.span;
            rstd_try(advance(LexicalGoal::Div));
            auto phase = ImportPhase::Evaluation;
            if (is(Punctuator::Dot)) {
                rstd_try(advance(LexicalGoal::Div));
                if (keyword("meta"_str)) {
                    if (!script_.is_module())
                        return Err(error("import.meta requires module source"_str));
                    rstd_try(advance(LexicalGoal::Div));
                    return Ok(add(begin, ExpressionData::ImportMeta()));
                }
                if (!keyword("source"_str) && !keyword("defer"_str))
                    return Err(error("expected import.meta, import.source or import.defer"_str));
                phase = keyword("source"_str) ? ImportPhase::Source : ImportPhase::Defer;
                rstd_try(advance(LexicalGoal::Div));
            }
            if (is(Punctuator::LeftParen)) {
                if (!script_.has_dynamic_import())
                    script_.data_.get()->first_dynamic_import = Some(keyword_span);
                rstd_try(advance(LexicalGoal::RegExp));
                if (is(Punctuator::RightParen) || is(Punctuator::Spread))
                    return Err(error("expected import specifier"_str));
                auto specifier = rstd_try(expression_with_in(2));
                Option<ExpressionId> options;
                if (phase != ImportPhase::Source && is(Punctuator::Comma)) {
                    rstd_try(advance(LexicalGoal::RegExp));
                    if (!is(Punctuator::RightParen)) {
                        if (is(Punctuator::Spread))
                            return Err(error("expected import options expression"_str));
                        options = Some(rstd_try(expression_with_in(2)));
                        if (is(Punctuator::Comma))
                            rstd_try(advance(LexicalGoal::Div));
                    }
                }
                rstd_try(expect(Punctuator::RightParen, LexicalGoal::Div));
                return Ok(
                    add(begin, ExpressionData::ImportCall(specifier, rstd::move(options), phase)));
            }
            return Err(error("expected import call"_str));
        }
        if (keyword("new"_str)) {
            if (depth_ >= options_.max_depth)
                return Err(
                    error("parser nesting limit exceeded"_str, DiagnosticKind::ResourceLimit));
            DepthGuard guard(depth_);
            rstd_try(advance(LexicalGoal::RegExp));
            if (is(Punctuator::Dot)) {
                rstd_try(advance(LexicalGoal::Div));
                if (!keyword("target"_str) || !new_target_allowed_)
                    return Err(error("invalid new.target"_str));
                rstd_try(advance(LexicalGoal::Div));
                return Ok(add(begin, ExpressionData::NewTarget()));
            }
            if (keyword("import"_str)) {
                const auto &next = rstd_try(peek_token())->data;
                if (!next.is_Punctuator() || next.as_Punctuator().value != Punctuator::Dot)
                    return Err(error("import call cannot be a new expression"_str));
                const auto &name = rstd_try(peek_second_token())->data;
                if (!name.is_Identifier() || !name.as_Identifier().value.equals_ascii("meta"_str))
                    return Err(error("import call cannot be a new expression"_str));
            }
            auto callee = rstd_try(postfix(false));
            Vec<ExpressionElement> values;
            if (is(Punctuator::LeftParen))
                values = rstd_try(arguments());
            return Ok(add(begin, ExpressionData::New(callee, rstd::move(values))));
        }
        if (current_.data.is_Number()) {
            if (current_.data.as_Number().legacy) {
                if (strict_)
                    return Err(error("legacy numeric literal in strict code"_str));
                if (legacy_.is_none())
                    legacy_ = Some(Span(current_.span));
            }
            auto value = Value::Number(current_.data.as_Number().value);
            rstd_try(advance(LexicalGoal::Div));
            return Ok(add(begin, ExpressionData::Literal(rstd::move(value))));
        }
        if (current_.data.is_String()) {
            if (current_.data.as_String().legacy_escape) {
                if (strict_)
                    return Err(error("legacy string escape in strict code"_str));
                if (legacy_.is_none())
                    legacy_ = Some(Span(current_.span));
            }
            auto value = Value::String(current_.data.as_String().value);
            rstd_try(advance(LexicalGoal::Div));
            return Ok(add(begin, ExpressionData::Literal(rstd::move(value))));
        }
        if (is(Punctuator::LeftParen))
            return parenthesized(allow_arrow);
        if (keyword("function"_str) || rstd_try(async_function_start())) {
            auto function = rstd_try(parse_function(false));
            return Ok(add(begin, ExpressionData::Function(function)));
        }
        if (keyword("this"_str)) {
            rstd_try(advance(LexicalGoal::Div));
            return Ok(add(begin, ExpressionData::This()));
        }
        if (current_.data.is_Identifier()) {
            if (yield_reserved_ && word("yield"_str))
                return Err(error("invalid yield expression or identifier"_str));
            if ((!arguments_allowed_ && word("arguments"_str)) ||
                (await_identifier_reserved() && word("await"_str)))
                return Err(error("identifier is not allowed in class initialization"_str));
            if (word("true"_str) || word("false"_str) || word("null"_str)) {
                if (current_.data.as_Identifier().escaped)
                    return Err(error("escaped reserved word"_str));
                auto value = word("null"_str) ? Value::Null() : Value::Boolean(word("true"_str));
                rstd_try(advance(LexicalGoal::Div));
                return Ok(add(begin, ExpressionData::Literal(rstd::move(value))));
            }
            if (reserved_word(current_.data.as_Identifier().value)) {
                if (current_.data.as_Identifier().escaped)
                    return Err(error("escaped reserved word"_str));
                return Err(error("unexpected reserved word"_str));
            }
            if (strict_ && strict_reserved_word(current_.data.as_Identifier().value))
                return Err(error("reserved word in strict code"_str));
            bool async_head = keyword("async"_str);
            if (word("await"_str))
                ++await_identifiers_;
            auto name = current_.data.as_Identifier().value;
            rstd_try(advance(LexicalGoal::Div));
            if (async_head && allow_arrow && !current_.line_before &&
                current_.data.is_Identifier() &&
                !reserved_word(current_.data.as_Identifier().value)) {
                auto next = rstd_try(peek_token(
                    !allow_in_ && keyword("of"_str) ? LexicalGoal::RegExp : LexicalGoal::Div));
                if (!next->line_before && next->data.is_Punctuator() &&
                    next->data.as_Punctuator().value == Punctuator::Arrow) {
                    InGuard parameter_guard(await_reserved_, true);
                    auto parameter_begin = current_.span.begin;
                    auto parameter = rstd_try(binding_name());
                    Vec<ExpressionId> head;
                    head.push(
                        add(parameter_begin, ExpressionData::Identifier(rstd::move(parameter))));
                    return arrow_definition(begin, rstd::move(head), script_.data_->scopes.len(),
                                            None(), None(), true);
                }
            }
            auto id = add(begin, ExpressionData::Identifier(rstd::move(name)));
            if (allow_arrow && is(Punctuator::Arrow)) {
                Vec<ExpressionId> head;
                head.push(ExpressionId(id));
                return arrow_definition(begin, rstd::move(head), script_.data_->scopes.len());
            }
            return Ok(id);
        }
        if (current_.data.is_Template() && current_.data.as_Template().head)
            return template_literal(false);
        if (current_.data.is_RegExp()) {
            const auto &literal = current_.data.as_RegExp();
            auto flags = regexp::parse_flags(literal.flags);
            if (flags.is_err())
                return Err(error("invalid regular expression flags"_str));
            auto parsed = regexp::parse_pattern(literal.pattern, flags.unwrap());
            if (parsed.is_err()) {
                auto kind = parsed.unwrap_err().kind;
                return Err(error(kind == regexp::PatternErrorKind::Invalid
                                     ? "invalid regular expression pattern"_str
                                     : "regular expression pattern is not supported"_str,
                                 kind == regexp::PatternErrorKind::Invalid
                                     ? DiagnosticKind::SyntaxError
                                 : kind == regexp::PatternErrorKind::Limit
                                     ? DiagnosticKind::ResourceLimit
                                     : DiagnosticKind::UnsupportedFeature));
            }
            auto program = make_rc<regexp::Program>(rstd::move(parsed.unwrap()));
            rstd_try(advance(LexicalGoal::Div));
            return Ok(add(begin, ExpressionData::RegExp(rstd::move(program))));
        }
        if (current_.data.is_BigInt()) {
            const auto &literal = current_.data.as_BigInt();
            auto parsed = JsBigInt::parse_digits(literal.digits, literal.radix);
            if (parsed.is_none())
                return Err(error("invalid BigInt literal"_str));
            auto value = Value::BigInt(parsed.unwrap());
            rstd_try(advance(LexicalGoal::Div));
            return Ok(add(begin, ExpressionData::Literal(rstd::move(value))));
        }
        return Err(error("expected expression"_str));
    }
    auto unary(bool allow_arrow = false) -> Result<ExpressionId, Diagnostic> {
        if (depth_ >= options_.max_depth)
            return Err(error("parser nesting limit exceeded"_str, DiagnosticKind::ResourceLimit));
        DepthGuard guard(depth_);
        if (is(Punctuator::Increment) || is(Punctuator::Decrement)) {
            auto begin = current_.span.begin;
            bool increment = is(Punctuator::Increment);
            rstd_try(advance(LexicalGoal::RegExp));
            auto operand = rstd_try(unary());
            operand = rstd_try(assignment_target(operand, true));
            return Ok(add(begin, ExpressionData::Update(operand, increment, true)));
        }
        if (await_identifier_reserved() && keyword("await"_str)) {
            if (!await_allowed_)
                return Err(error("await is not allowed here"_str));
            auto begin = current_.span.begin;
            ++awaits_;
            rstd_try(advance(LexicalGoal::RegExp));
            auto operand = rstd_try(unary());
            return Ok(add(begin, ExpressionData::Await(operand)));
        }
        Option<UnaryOperator> op;
        if (is(Punctuator::Plus))
            op = Some(UnaryOperator::Plus);
        else if (is(Punctuator::Minus))
            op = Some(UnaryOperator::Minus);
        else if (is(Punctuator::Not))
            op = Some(UnaryOperator::Not);
        else if (is(Punctuator::BitNot))
            op = Some(UnaryOperator::BitNot);
        else if (word("void"_str))
            op = Some(UnaryOperator::Void);
        else if (word("typeof"_str))
            op = Some(UnaryOperator::TypeOf);
        else if (word("delete"_str))
            op = Some(UnaryOperator::Delete);
        if (op.is_none()) {
            auto value = rstd_try(postfix(true, allow_arrow));
            if (bare_arrow(value))
                return Ok(value);
            if (!current_.line_before && (is(Punctuator::Increment) || is(Punctuator::Decrement))) {
                bool increment = is(Punctuator::Increment);
                value = rstd_try(assignment_target(value, true));
                auto begin = script_.expression(value).span.begin;
                rstd_try(advance(LexicalGoal::Div));
                value = add(begin, ExpressionData::Update(value, increment, false));
            }
            return Ok(rstd::move(value));
        }
        if (current_.data.is_Identifier() && current_.data.as_Identifier().escaped)
            return Err(error("escaped unary operator"_str));
        auto begin = current_.span.begin;
        rstd_try(advance(LexicalGoal::RegExp));
        auto operand = rstd_try(unary());
        if (*op == UnaryOperator::Delete) {
            auto target = operand;
            while (script_.expression(target).data.is_Parenthesized())
                target = script_.expression(target).data.as_Parenthesized().inner;
            const auto &data = script_.expression(target).data;
            bool private_chain = data.is_OptionalChain() &&
                                 data.as_OptionalChain()
                                     .links[data.as_OptionalChain().links.len() - usize(1)]
                                     .data.is_Private();
            if (data.is_PrivateMember() || private_chain)
                return Err(error("private elements cannot be deleted"_str));
            if (strict_ && script_.expression(target).data.is_Identifier())
                return Err(Diagnostic{DiagnosticKind::SyntaxError,
                                      {begin, previous_end_},
                                      "delete identifier in strict code"_str});
        }
        return Ok(add(begin, ExpressionData::Unary(*op, operand)));
    }
    static auto precedence(Punctuator op) -> int {
        switch (op) {
        case Punctuator::Comma:
            return 1;
        case Punctuator::Question:
            return 3;
        case Punctuator::Nullish:
        case Punctuator::Or:
            return 4;
        case Punctuator::And:
            return 5;
        case Punctuator::BitOr:
            return 6;
        case Punctuator::BitXor:
            return 7;
        case Punctuator::BitAnd:
            return 8;
        case Punctuator::Equal:
        case Punctuator::NotEqual:
        case Punctuator::StrictEqual:
        case Punctuator::StrictNotEqual:
            return 9;
        case Punctuator::Less:
        case Punctuator::LessEqual:
        case Punctuator::Greater:
        case Punctuator::GreaterEqual:
            return 10;
        case Punctuator::LeftShift:
        case Punctuator::RightShift:
        case Punctuator::UnsignedRightShift:
            return 11;
        case Punctuator::Plus:
        case Punctuator::Minus:
            return 12;
        case Punctuator::Star:
        case Punctuator::Slash:
        case Punctuator::Percent:
            return 13;
        case Punctuator::Power:
            return 14;
        case Punctuator::Assign:
        case Punctuator::PlusAssign:
        case Punctuator::MinusAssign:
        case Punctuator::StarAssign:
        case Punctuator::SlashAssign:
        case Punctuator::PercentAssign:
        case Punctuator::PowerAssign:
        case Punctuator::LeftShiftAssign:
        case Punctuator::RightShiftAssign:
        case Punctuator::UnsignedRightShiftAssign:
        case Punctuator::BitAndAssign:
        case Punctuator::BitOrAssign:
        case Punctuator::BitXorAssign:
        case Punctuator::AndAssign:
        case Punctuator::OrAssign:
        case Punctuator::NullishAssign:
            return 2;
        default:
            return 0;
        }
    }
    auto logical_kind(ExpressionId id) const -> int {
        const auto &data = script_.expression(id).data;
        if (!data.is_Binary())
            return 0;
        auto op = data.as_Binary().op;
        return op == Punctuator::Nullish                       ? 1
               : op == Punctuator::And || op == Punctuator::Or ? 2
                                                               : 0;
    }
    auto expression(int minimum, bool arrow_item = false) -> Result<ExpressionId, Diagnostic> {
        if (depth_ >= options_.max_depth)
            return Err(error("parser nesting limit exceeded"_str, DiagnosticKind::ResourceLimit));
        DepthGuard guard(depth_);
        auto first = [&]() -> Result<ExpressionId, Diagnostic> {
            if (yield_reserved_ && keyword("yield"_str)) {
                if (minimum > 2 || !yield_allowed_)
                    return Err(error("yield is not allowed here"_str));
                auto begin = current_.span.begin;
                ++yields_;
                rstd_try(advance(LexicalGoal::RegExp));
                Option<ExpressionId> operand;
                bool delegate = false;
                if (!current_.line_before && !current_.data.is_End() &&
                    !is(Punctuator::Semicolon) && !is(Punctuator::RightBrace) &&
                    !is(Punctuator::RightParen) && !is(Punctuator::RightBracket) &&
                    !is(Punctuator::Comma) && !is(Punctuator::Colon)) {
                    delegate = is(Punctuator::Star);
                    if (delegate)
                        rstd_try(advance(LexicalGoal::RegExp));
                    operand = Some(rstd_try(expression(2)));
                }
                return Ok(add(begin, ExpressionData::Yield(operand, delegate)));
            }
            if (!current_.data.is_PrivateIdentifier())
                return unary(minimum <= 2);
            if (minimum > 10 || !allow_in_)
                return Err(error("private name requires in expression"_str));
            auto begin = current_.span.begin;
            auto name = rstd_try(private_reference());
            if (!keyword("in"_str))
                return Err(error("private name requires in expression"_str));
            rstd_try(advance(LexicalGoal::RegExp));
            auto object = rstd_try(expression(11));
            return Ok(add(begin, ExpressionData::PrivateIn(rstd::move(name), object)));
        };
        auto left = rstd_try(first());
        for (;;) {
            if (script_.expression(left).data.is_Yield() && !is(Punctuator::Comma))
                break;
            if (ends_with_arrow(left)) {
                bool operator_token = current_.data.is_Punctuator() &&
                                      (precedence(current_.data.as_Punctuator().value) >= 2 ||
                                       is(Punctuator::LeftParen) || is(Punctuator::LeftBracket) ||
                                       is(Punctuator::Dot) ||
                                       (!current_.line_before &&
                                        (is(Punctuator::Increment) || is(Punctuator::Decrement))));
                if (operator_token || keyword("instanceof"_str) ||
                    (allow_in_ && keyword("in"_str))) {
                    if (current_.line_before)
                        break;
                    return Err(error("arrow operand requires parentheses"_str));
                }
            }
            if (options_.typescript() && !current_.line_before &&
                (keyword("as"_str) || keyword("satisfies"_str))) {
                if (minimum > 10)
                    break;
                auto start = current_.span.begin;
                rstd_try(advance(LexicalGoal::Div));
                rstd_try(type_expression());
                if (transform_)
                    transform_->assertion(script_.expression(left).span.begin,
                                          {start, previous_end_});
                continue;
            }
            if (keyword("instanceof"_str) || (allow_in_ && keyword("in"_str))) {
                if (minimum > 10)
                    break;
                auto begin = script_.expression(left).span.begin;
                auto op =
                    keyword("in"_str) ? RelationalOperator::In : RelationalOperator::InstanceOf;
                rstd_try(advance(LexicalGoal::RegExp));
                auto right = rstd_try(expression(11));
                left = add(begin, ExpressionData::Relation(op, left, right));
                continue;
            }
            if (!current_.data.is_Punctuator())
                break;
            auto op = current_.data.as_Punctuator().value;
            int binding = precedence(op);
            if (binding < minimum)
                break;
            auto begin = script_.expression(left).span.begin;
            if (op == Punctuator::Power && (script_.expression(left).data.is_Unary() ||
                                            script_.expression(left).data.is_Await()))
                return Err(error("unparenthesized unary expression before exponentiation"_str));
            Option<PatternId> pattern;
            if (binding == 2) {
                const auto &target = script_.expression(left).data;
                if (op == Punctuator::Assign && (target.is_Array() || target.is_Object()))
                    pattern = Some(rstd_try(pattern_from(left, false)));
                else
                    left = rstd_try(assignment_target(left, op != Punctuator::AndAssign &&
                                                                op != Punctuator::OrAssign &&
                                                                op != Punctuator::NullishAssign));
            }
            auto operator_span = current_.span;
            rstd_try(advance(LexicalGoal::RegExp));
            if (op == Punctuator::Question) {
                if (arrow_item && is(Punctuator::Colon)) {
                    if (transform_)
                        transform_->erase(operator_span);
                    break;
                }
                auto consequent = rstd_try(expression_with_in(2));
                rstd_try(expect(Punctuator::Colon, LexicalGoal::RegExp));
                auto alternate = rstd_try(expression(2));
                left = add(begin, ExpressionData::Conditional(left, consequent, alternate));
                continue;
            }
            auto right =
                rstd_try(expression(binding + (op == Punctuator::Power || binding == 2 ? 0 : 1)));
            if (binding == 2) {
                left = pattern.is_some() ? add(begin, ExpressionData::Destructure(*pattern, right))
                                         : add(begin, ExpressionData::Assignment(op, left, right));
                continue;
            }
            auto forbidden = op == Punctuator::Nullish
                                 ? 2
                                 : (op == Punctuator::And || op == Punctuator::Or ? 1 : 0);
            if (forbidden && (logical_kind(left) == forbidden || logical_kind(right) == forbidden))
                return Err(
                    Diagnostic{DiagnosticKind::SyntaxError,
                               {begin, previous_end_},
                               "cannot mix ?? and logical operators without parentheses"_str});
            left = add(begin, ExpressionData::Binary(op, left, right));
        }
        return Ok(rstd::move(left));
    }
    auto add_statement(usize begin, StatementData data) -> StatementId {
        auto id = StatementId{script_.data_.get()->statements.len()};
        script_.data_.get()->statements.push(Statement{{begin, previous_end_}, rstd::move(data)});
        return id;
    }
    auto new_scope(bool var_scope = false) -> ScopeId {
        auto id = ScopeId{script_.data_.get()->scopes.len()};
        script_.data_.get()->scopes.push(ScopeInfo{Some(ScopeId(scope_)), {}, {}, {}, var_scope});
        return id;
    }
    void declare(const JsString &name, Span span, DeclarationKind kind) {
        if (kind != DeclarationKind::Var) {
            script_.data_.get()->scopes[scope_.index].lexical_names.push(
                DeclaredName{name, span, kind});
            return;
        }
        auto scope = Some(ScopeId(scope_));
        while (scope.is_some()) {
            script_.data_.get()->scopes[scope->index].var_names.push(
                DeclaredName{name, span, kind});
            if (script_.scope(*scope).var_scope)
                break;
            scope = script_.data_.get()->scopes[scope->index].parent;
        }
    }
    auto semicolon() -> Result<rstd::empty, Diagnostic> {
        if (is(Punctuator::Semicolon))
            return advance(LexicalGoal::RegExp);
        if (current_.data.is_End() || is(Punctuator::RightBrace))
            return Ok(rstd::empty{});
        if (current_.line_before) {
            if (transform_)
                transform_->implicit_semicolon({previous_end_, current_.span.begin});
            return Ok(rstd::empty{});
        }
        return Err(error("expected semicolon or line terminator"_str));
    }
    auto resource_start(bool for_head) -> Result<bool, Diagnostic> {
        const bool async = await_allowed_ && keyword("await"_str);
        if (!async && !keyword("using"_str))
            return Ok(false);
        auto *next = rstd_try(peek_token(async ? LexicalGoal::RegExp : LexicalGoal::Div));
        if (next->line_before || !next->data.is_Identifier())
            return Ok(false);
        const auto &word = next->data.as_Identifier();
        if (async) {
            if (word.escaped || !word.value.equals_ascii("using"_str))
                return Ok(false);
        } else if (!for_head || word.escaped || !word.value.equals_ascii("of"_str)) {
            return Ok(!reserved_word(word.value));
        }
        const auto &after =
            *rstd_try(peek_second_token(async ? LexicalGoal::Div : LexicalGoal::RegExp));
        if (!async)
            return Ok(after.data.is_Punctuator() &&
                      after.data.as_Punctuator().value == Punctuator::Assign);
        return Ok(!after.line_before && after.data.is_Identifier() &&
                  !reserved_word(after.data.as_Identifier().value));
    }
    auto lexical_start() -> Result<bool, Diagnostic> {
        if (keyword("const"_str))
            return Ok(true);
        if (!keyword("let"_str))
            return Ok(false);
        auto *next = rstd_try(peek_token());
        if (next->data.is_Identifier())
            return Ok(!reserved_word(next->data.as_Identifier().value));
        return Ok(next->data.is_Punctuator() &&
                  (next->data.as_Punctuator().value == Punctuator::LeftBracket ||
                   next->data.as_Punctuator().value == Punctuator::LeftBrace));
    }
    auto variable(bool finish, bool for_head = false) -> Result<StatementId, Diagnostic> {
        auto begin = current_.span.begin;
        auto kind = keyword("var"_str)     ? DeclarationKind::Var
                    : keyword("let"_str)   ? DeclarationKind::Let
                    : keyword("using"_str) ? DeclarationKind::Using
                    : keyword("await"_str) ? DeclarationKind::AwaitUsing
                                           : DeclarationKind::Const;
        if (kind == DeclarationKind::AwaitUsing) {
            ++awaits_;
            rstd_try(advance(LexicalGoal::Div));
        }
        rstd_try(advance(LexicalGoal::RegExp));
        Vec<VariableDeclarator> declarations;
        for (;;) {
            if (is_resource_binding(kind) && !current_.data.is_Identifier())
                return Err(error("using requires a binding identifier"_str));
            auto pattern = rstd_try(binding_pattern(kind != DeclarationKind::Var));
            auto span = script_.pattern(pattern).span;
            if (options_.typescript() && is(Punctuator::Colon))
                rstd_try(type_annotation());
            for (const auto &name : script_.pattern(pattern).bound_names)
                declare(name.name, name.span, kind);
            Option<ExpressionId> initializer;
            if (is(Punctuator::Assign)) {
                rstd_try(advance(LexicalGoal::RegExp));
                initializer = Some(rstd_try(expression(2)));
            } else if (!for_head &&
                       (is_const_binding(kind) || !script_.pattern(pattern).data.is_Target()))
                return Err(error("declaration requires an initializer"_str));
            declarations.push(VariableDeclarator{pattern, span, initializer});
            if (!is(Punctuator::Comma))
                break;
            rstd_try(advance(LexicalGoal::RegExp));
        }
        if (finish)
            rstd_try(semicolon());
        return Ok(add_statement(begin, StatementData::Variable(kind, rstd::move(declarations))));
    }
    auto module_string() -> Result<JsString, Diagnostic> {
        if (!current_.data.is_String() || current_.data.as_String().legacy_escape)
            return Err(error("expected module string literal"_str));
        auto value = current_.data.as_String().value;
        rstd_try(advance(LexicalGoal::Div));
        return Ok(rstd::move(value));
    }
    auto module_attributes() -> Result<Vec<ModuleAttribute>, Diagnostic> {
        Vec<ModuleAttribute> attributes;
        if (!keyword("with"_str))
            return Ok(rstd::move(attributes));
        rstd_try(advance(LexicalGoal::Div));
        rstd_try(expect(Punctuator::LeftBrace, LexicalGoal::Div));
        while (!is(Punctuator::RightBrace)) {
            JsString key;
            if (current_.data.is_Identifier()) {
                key = current_.data.as_Identifier().value;
                rstd_try(advance(LexicalGoal::Div));
            } else {
                key = rstd_try(module_string());
            }
            for (const auto &entry : attributes)
                if (entry.key == key)
                    return Err(error("duplicate import attribute"_str));
            rstd_try(expect(Punctuator::Colon, LexicalGoal::Div));
            auto value = rstd_try(module_string());
            attributes.push(ModuleAttribute{rstd::move(key), rstd::move(value)});
            if (!is(Punctuator::Comma))
                break;
            rstd_try(advance(LexicalGoal::Div));
        }
        rstd_try(expect(Punctuator::RightBrace, LexicalGoal::Div));
        return Ok(rstd::move(attributes));
    }
    auto record_module_request(JsString specifier, Vec<ModuleAttribute> attributes, Span span,
                               bool namespace_only = false, ImportPhase phase = {}) -> usize {
        auto &requests = script_.data_.get()->module_requests;
        for (usize index{}; index < requests.len(); ++index)
            if (requests[index].phase == phase &&
                requests[index].matches(specifier, attributes.as_slice())) {
                // Bare imports and empty re-exports have no binding entries.
                requests[index].namespace_only &= namespace_only;
                return index;
            }
        auto index = requests.len();
        requests.push(ModuleRequest{rstd::move(specifier), rstd::move(attributes), span,
                                    namespace_only, phase});
        return index;
    }
    auto type_modifier(bool whole_clause) -> Result<bool, Diagnostic> {
        if (!options_.typescript() || !keyword("type"_str))
            return Ok(false);
        const auto &next = rstd_try(peek_token())->data;
        if (next.is_Identifier()) {
            auto reserved = whole_clause ? "from"_str : "as"_str;
            if (next.as_Identifier().value == JsString::from_utf8(reserved))
                return Ok(false);
        } else if (!whole_clause || !next.is_Punctuator() ||
                   (next.as_Punctuator().value != Punctuator::LeftBrace &&
                    next.as_Punctuator().value != Punctuator::Star))
            return Ok(false);
        rstd_try(advance(LexicalGoal::Div));
        return Ok(true);
    }
    auto module_import() -> Result<rstd::empty, Diagnostic> {
        auto begin = current_.span.begin;
        rstd_try(advance(LexicalGoal::RegExp));
        Vec<ImportEntry> entries;
        auto phase = ImportPhase::Evaluation;
        if (keyword("defer"_str)) {
            const auto &next = rstd_try(peek_token())->data;
            if (next.is_Punctuator() && next.as_Punctuator().value == Punctuator::Star) {
                phase = ImportPhase::Defer;
                rstd_try(advance(LexicalGoal::Div));
            }
        } else if (keyword("source"_str)) {
            const auto &next = rstd_try(peek_token())->data;
            if (next.is_Identifier()) {
                bool default_import = next.as_Identifier().value.equals_ascii("from"_str) &&
                                      rstd_try(peek_second_token())->data.is_String();
                if (!default_import) {
                    phase = ImportPhase::Source;
                    rstd_try(advance(LexicalGoal::Div));
                }
            }
        }
        bool type_only = rstd_try(type_modifier(true));
        bool erased = type_only;
        if (!current_.data.is_String()) {
            bool needs_tail = false;
            if (current_.data.is_Identifier()) {
                auto span = current_.span;
                auto local = rstd_try(binding_name(true));
                if (!type_only) {
                    declare(local, span, DeclarationKind::Import);
                    entries.push(ImportEntry{usize(), ImportNameKind::Default,
                                             JsString::from_utf8("default"_str),
                                             rstd::move(local)});
                }
                if (phase != ImportPhase::Source && is(Punctuator::Comma)) {
                    needs_tail = true;
                    rstd_try(advance(LexicalGoal::RegExp));
                } else if (!keyword("from"_str))
                    return Err(error("expected from in import declaration"_str));
            }
            if (is(Punctuator::Star)) {
                rstd_try(advance(LexicalGoal::Div));
                if (!keyword("as"_str))
                    return Err(error("expected as in namespace import"_str));
                rstd_try(advance(LexicalGoal::Div));
                auto span = current_.span;
                auto local = rstd_try(binding_name(true));
                if (!type_only) {
                    declare(local, span, DeclarationKind::Import);
                    entries.push(ImportEntry{usize(), ImportNameKind::Namespace, JsString{},
                                             rstd::move(local)});
                }
            } else if (is(Punctuator::LeftBrace)) {
                rstd_try(advance(LexicalGoal::Div));
                while (!is(Punctuator::RightBrace)) {
                    auto start = current_.span.begin;
                    bool erased_name = type_only || rstd_try(type_modifier(false));
                    erased |= erased_name;
                    JsString imported;
                    auto imported_span = current_.span;
                    bool string_name = current_.data.is_String();
                    if (string_name)
                        imported = rstd_try(module_name());
                    else if (current_.data.is_Identifier()) {
                        imported = current_.data.as_Identifier().value;
                        rstd_try(advance(LexicalGoal::Div));
                    } else
                        return Err(error("expected import name"_str));
                    if (keyword("as"_str)) {
                        rstd_try(advance(LexicalGoal::Div));
                        imported_span = current_.span;
                        auto local = rstd_try(binding_name(true));
                        if (!erased_name) {
                            declare(local, imported_span, DeclarationKind::Import);
                            entries.push(ImportEntry{usize(), ImportNameKind::Named,
                                                     rstd::move(imported), rstd::move(local)});
                        }
                    } else if (string_name)
                        return Err(error("string import name requires as"_str));
                    else if (!erased_name) {
                        auto source = imported;
                        if (reserved_word(imported) || strict_reserved_word(imported) ||
                            imported == JsString::from_utf8("await"_str) ||
                            imported == eval_name_ || imported == arguments_name_)
                            return Err(error("invalid local import name"_str));
                        declare(imported, imported_span, DeclarationKind::Import);
                        entries.push(ImportEntry{usize(), ImportNameKind::Named, rstd::move(source),
                                                 rstd::move(imported)});
                    }
                    if (transform_ && erased_name && !type_only)
                        transform_->erase(
                            {start, is(Punctuator::Comma) ? current_.span.end : previous_end_});
                    if (!is(Punctuator::Comma))
                        break;
                    rstd_try(advance(LexicalGoal::Div));
                }
                rstd_try(expect(Punctuator::RightBrace, LexicalGoal::Div));
            } else if ((!type_only && entries.is_empty()) || needs_tail)
                return Err(error("expected import clause"_str));
            if (!keyword("from"_str))
                return Err(error("expected from in import declaration"_str));
            rstd_try(advance(LexicalGoal::RegExp));
        }
        auto specifier_span = current_.span;
        auto specifier = rstd_try(module_string());
        auto attributes =
            phase == ImportPhase::Source ? Vec<ModuleAttribute>{} : rstd_try(module_attributes());
        rstd_try(semicolon());
        if (erased && entries.is_empty()) {
            if (transform_)
                transform_->declaration({begin, previous_end_});
            return Ok(rstd::empty{});
        }
        bool namespace_only =
            entries.len() == usize(1) && entries[usize()].kind == ImportNameKind::Namespace;
        auto request = record_module_request(rstd::move(specifier), rstd::move(attributes),
                                             specifier_span, namespace_only, phase);
        for (auto &entry : entries) {
            entry.request = request;
            script_.data_.get()->import_entries.push(rstd::move(entry));
        }
        return Ok(rstd::empty{});
    }
    auto module_name() -> Result<JsString, Diagnostic> {
        if (current_.data.is_String()) {
            if (!current_.data.as_String().value.is_well_formed())
                return Err(error("module export name is not well formed"_str));
            return module_string();
        }
        if (!current_.data.is_Identifier())
            return Err(error("expected module export name"_str));
        auto name = current_.data.as_Identifier().value;
        rstd_try(advance(LexicalGoal::Div));
        return Ok(rstd::move(name));
    }
    auto module_export() -> Result<Option<StatementId>, Diagnostic> {
        auto begin = current_.span.begin;
        rstd_try(advance(LexicalGoal::RegExp));
        if (options_.typescript() && rstd_try(type_declaration(begin)))
            return Ok(None<StatementId>());
        bool type_only = rstd_try(type_modifier(true));
        if (keyword("default"_str)) {
            rstd_try(advance(LexicalGoal::RegExp));
            if (keyword("function"_str) || rstd_try(async_function_start())) {
                auto function = rstd_try(parse_function(false));
                const auto &info = script_.function(function);
                if (info.name.is_some()) {
                    declare(*info.name, info.span, DeclarationKind::Let);
                    script_.data_.get()->scopes[scope_.index].functions.push(
                        FunctionDeclaration{*info.name, info.span, function});
                    script_.data_.get()->export_entries.push(ExportEntry{
                        ExportKind::Local, None<usize>(), JsString{}, JsString(*info.name),
                        JsString::from_utf8("default"_str), None<ExpressionId>()});
                    return Ok(Some(add_statement(begin, StatementData::Function(function))));
                }
                auto local = default_export_binding_name();
                declare(local, info.span, DeclarationKind::Let);
                script_.data_.get()->scopes[scope_.index].functions.push(
                    FunctionDeclaration{local, info.span, function, true});
                script_.data_.get()->export_entries.push(
                    ExportEntry{ExportKind::Local, None<usize>(), JsString{}, rstd::move(local),
                                JsString::from_utf8("default"_str), None<ExpressionId>()});
                return Ok(Some(add_statement(begin, StatementData::Function(function))));
            }
            if (keyword("class"_str)) {
                auto definition = rstd_try(class_definition(false));
                const auto &info = script_.class_info(definition);
                if (info.name.is_some()) {
                    declare(*info.name, info.span, DeclarationKind::Let);
                    script_.data_.get()->export_entries.push(ExportEntry{
                        ExportKind::Local, None<usize>(), JsString{}, JsString(*info.name),
                        JsString::from_utf8("default"_str), None<ExpressionId>()});
                    return Ok(Some(add_statement(begin, StatementData::Class(definition))));
                }
                auto expression = add(begin, ExpressionData::Class(definition));
                declare(default_export_binding_name(), info.span, DeclarationKind::Let);
                script_.data_.get()->export_entries.push(
                    ExportEntry{ExportKind::DefaultExpression, None<usize>(), JsString{},
                                default_export_binding_name(), JsString::from_utf8("default"_str),
                                Some(expression)});
                return Ok(Some(add_statement(begin, StatementData::ExportDefault(expression))));
            }
            auto value = rstd_try(expression(2));
            rstd_try(semicolon());
            declare(default_export_binding_name(), script_.expression(value).span,
                    DeclarationKind::Let);
            script_.data_.get()->export_entries.push(ExportEntry{
                ExportKind::DefaultExpression, None<usize>(), JsString{},
                default_export_binding_name(), JsString::from_utf8("default"_str), Some(value)});
            return Ok(Some(add_statement(begin, StatementData::ExportDefault(value))));
        }
        if (is(Punctuator::Star)) {
            rstd_try(advance(LexicalGoal::Div));
            bool named = keyword("as"_str);
            JsString name;
            if (named) {
                rstd_try(advance(LexicalGoal::Div));
                name = rstd_try(module_name());
            }
            if (!keyword("from"_str))
                return Err(error("expected from in export declaration"_str));
            rstd_try(advance(LexicalGoal::RegExp));
            auto specifier_span = current_.span;
            auto specifier = rstd_try(module_string());
            auto attributes = rstd_try(module_attributes());
            rstd_try(semicolon());
            if (type_only) {
                if (transform_)
                    transform_->declaration({begin, previous_end_});
                return Ok(None<StatementId>());
            }
            auto request = record_module_request(rstd::move(specifier), rstd::move(attributes),
                                                 specifier_span);
            script_.data_.get()->export_entries.push(
                ExportEntry{named ? ExportKind::Namespace : ExportKind::Star, Some(request),
                            JsString{}, JsString{}, rstd::move(name), None<ExpressionId>()});
            return Ok(None<StatementId>());
        }
        if (is(Punctuator::LeftBrace)) {
            rstd_try(advance(LexicalGoal::Div));
            Vec<ExportEntry> entries;
            bool local_string = false;
            bool erased = type_only;
            while (!is(Punctuator::RightBrace)) {
                auto start = current_.span.begin;
                bool erased_name = type_only || rstd_try(type_modifier(false));
                erased |= erased_name;
                local_string |= current_.data.is_String();
                auto local = rstd_try(module_name());
                auto exported = local;
                if (keyword("as"_str)) {
                    rstd_try(advance(LexicalGoal::Div));
                    exported = rstd_try(module_name());
                }
                if (!erased_name)
                    entries.push(ExportEntry{ExportKind::Local, None<usize>(), JsString{},
                                             rstd::move(local), rstd::move(exported),
                                             None<ExpressionId>()});
                if (transform_ && erased_name && !type_only)
                    transform_->erase(
                        {start, is(Punctuator::Comma) ? current_.span.end : previous_end_});
                if (!is(Punctuator::Comma))
                    break;
                rstd_try(advance(LexicalGoal::Div));
            }
            rstd_try(expect(Punctuator::RightBrace, LexicalGoal::Div));
            Option<usize> request;
            if (keyword("from"_str)) {
                rstd_try(advance(LexicalGoal::RegExp));
                auto specifier_span = current_.span;
                auto specifier = rstd_try(module_string());
                auto attributes = rstd_try(module_attributes());
                if (!erased || !entries.is_empty())
                    request = Some(record_module_request(rstd::move(specifier),
                                                         rstd::move(attributes), specifier_span));
            }
            if (request.is_none() && local_string)
                return Err(error("local export binding must be an identifier"_str));
            rstd_try(semicolon());
            if (transform_ && erased && entries.is_empty())
                transform_->declaration({begin, previous_end_});
            for (auto &entry : entries) {
                if (request.is_some()) {
                    entry.kind = ExportKind::Indirect;
                    entry.request = request;
                    entry.import_name = entry.local_name;
                    entry.local_name = JsString{};
                }
                script_.data_.get()->export_entries.push(rstd::move(entry));
            }
            return Ok(None<StatementId>());
        }
        if (keyword("var"_str) || keyword("const"_str) || keyword("let"_str) ||
            keyword("function"_str) || keyword("class"_str) || rstd_try(async_function_start())) {
            auto declaration = rstd_try(statement());
            const auto &data = script_.statement(declaration).data;
            auto push = [&](const JsString &name) {
                script_.data_.get()->export_entries.push(
                    ExportEntry{ExportKind::Local, None<usize>(), JsString{}, JsString(name),
                                JsString(name), None<ExpressionId>()});
            };
            if (data.is_Variable()) {
                for (const auto &item : data.as_Variable().declarations)
                    for (const auto &name : script_.pattern(item.pattern).bound_names)
                        push(name.name);
            } else if (data.is_Function())
                push(*script_.function(data.as_Function().function).name);
            else if (data.is_Class())
                push(*script_.class_info(data.as_Class().definition).name);
            return Ok(Some(declaration));
        }
        return Err(error("expected export declaration"_str));
    }
    // Only the enclosing variable scope gets a synthetic var. Its intervening scopes
    // must be complete before deciding whether a lexical declaration prevents the copy.
    void finish_block_functions(usize first, slice<BoundName> parameters, bool has_arguments) {
        for (auto i = first; i < block_functions_.len(); ++i) {
            const auto &candidate = block_functions_[i];
            auto &fn = script_.data_.get()->functions[candidate.function.index];
            const auto &name = *fn.name;
            if (candidate.blocked || (has_arguments && name == arguments_name_))
                continue;
            bool blocked = false;
            for (const auto &parameter : parameters)
                blocked |= parameter.name == name;
            auto outer = script_.scope(candidate.scope).parent;
            while (!blocked && outer) {
                const auto &scope = script_.scope(*outer);
                for (const auto &lexical : scope.lexical_names)
                    blocked |= lexical.name == name;
                if (scope.var_scope)
                    break;
                outer = scope.parent;
            }
            if (blocked)
                continue;
            if (scope_.index == usize()) {
                fn.block_binding = BlockBinding::Script;
                script_.data_.get()->block_function_vars.push(JsString(name));
            } else {
                fn.block_binding = BlockBinding::Local;
                declare(name, fn.span, DeclarationKind::Var);
            }
        }
        block_functions_.truncate(first);
    }
    auto function_statement(usize begin, bool ordinary_only) -> Result<StatementId, Diagnostic> {
        auto function = rstd_try(parse_function(true));
        const auto &info = script_.function(function);
        const bool ordinary = info.kind == FunctionKind::Ordinary;
        if (ordinary_only && !ordinary)
            return Err(Diagnostic{DiagnosticKind::SyntaxError, info.span,
                                  "expected ordinary function declaration"_str});
        auto &scope = script_.data_.get()->scopes[scope_.index];
        const bool variable = scope.var_scope && !(script_.is_module() && scope_.index == usize());
        bool duplicate = false;
        if (!strict_ && ordinary && !variable) {
            for (const auto &previous : scope.functions)
                if (previous.name == *info.name &&
                    script_.function(previous.function).kind == FunctionKind::Ordinary)
                    duplicate = true;
            block_functions_.push(BlockFunction{scope_, function});
        }
        if (!duplicate)
            declare(*info.name, info.span, variable ? DeclarationKind::Var : DeclarationKind::Let);
        scope.functions.push(FunctionDeclaration{*info.name, info.span, function});
        return Ok(add_statement(begin, StatementData::Function(function)));
    }
    auto if_arm() -> Result<StatementId, Diagnostic> {
        if (strict_ || !keyword("function"_str))
            return statement(false);
        const auto begin = current_.span.begin;
        const auto outer = scope_;
        scope_ = new_scope();
        Vec<StatementId> body;
        body.push(rstd_try(function_statement(begin, true)));
        const auto block = scope_;
        scope_ = outer;
        return Ok(add_statement(begin, StatementData::Block(block, rstd::move(body))));
    }
    auto statement(bool allow_lexical = true, bool labelled_function = false,
                   bool switch_clause = false) -> Result<StatementId, Diagnostic> {
        if (depth_ >= options_.max_depth)
            return Err(error("parser nesting limit exceeded"_str, DiagnosticKind::ResourceLimit));
        DepthGuard guard(depth_);
        auto begin = current_.span.begin;
        if (options_.typescript() && allow_lexical && rstd_try(type_declaration(begin)))
            return Ok(add_statement(begin, StatementData::Empty()));
        if (is(Punctuator::Semicolon)) {
            rstd_try(advance(LexicalGoal::RegExp));
            return Ok(add_statement(begin, StatementData::Empty()));
        }
        if (is(Punctuator::LeftBrace)) {
            auto outer = scope_;
            scope_ = new_scope();
            auto block_scope = scope_;
            rstd_try(advance(LexicalGoal::RegExp));
            Vec<StatementId> body;
            while (!is(Punctuator::RightBrace)) {
                if (current_.data.is_End())
                    return Err(error("unterminated block"_str));
                if (!rstd_try(skip_empty_block()))
                    body.push(rstd_try(statement()));
            }
            rstd_try(advance(LexicalGoal::RegExp));
            scope_ = outer;
            return Ok(add_statement(begin, StatementData::Block(block_scope, rstd::move(body))));
        }
        if (keyword("class"_str) || is(Punctuator::At)) {
            if (!allow_lexical)
                return Err(error("class declaration requires a statement list"_str));
            auto definition = rstd_try(class_definition(true));
            const auto &info = script_.class_info(definition);
            declare(*info.name, info.span, DeclarationKind::Let);
            return Ok(add_statement(begin, StatementData::Class(definition)));
        }
        if (keyword("function"_str) || rstd_try(async_function_start())) {
            if (!allow_lexical && !labelled_function)
                return Err(error("function declaration requires a statement list"_str));
            return function_statement(begin, !allow_lexical);
        }
        if (keyword("var"_str))
            return variable(true);
        if (allow_lexical && rstd_try(resource_start(false))) {
            if (switch_clause || (scope_.index == usize() && !script_.is_module()))
                return Err(error("using requires a block, function or module"_str));
            return variable(true);
        }
        if (allow_lexical && rstd_try(lexical_start())) {
            return variable(true);
        }
        if (!allow_lexical && keyword("let"_str)) {
            auto *next = rstd_try(peek_token());
            if (next->data.is_Punctuator() &&
                next->data.as_Punctuator().value == Punctuator::LeftBracket)
                return Err(error("let [ cannot start an expression statement"_str));
        }
        if (keyword("if"_str)) {
            rstd_try(advance(LexicalGoal::Div));
            rstd_try(expect(Punctuator::LeftParen, LexicalGoal::RegExp));
            auto test = rstd_try(expression(1));
            rstd_try(expect(Punctuator::RightParen, LexicalGoal::RegExp));
            auto consequent = rstd_try(if_arm());
            Option<StatementId> alternate;
            if (keyword("else"_str)) {
                rstd_try(advance(LexicalGoal::RegExp));
                alternate = Some(rstd_try(if_arm()));
            }
            return Ok(add_statement(begin, StatementData::If(test, consequent, alternate)));
        }
        if (keyword("while"_str) || keyword("do"_str)) {
            bool do_first = keyword("do"_str);
            rstd_try(advance(do_first ? LexicalGoal::RegExp : LexicalGoal::Div));
            Option<StatementId> body;
            if (do_first) {
                body = Some(rstd_try(statement(false)));
                if (!keyword("while"_str))
                    return Err(error("expected while after do body"_str));
                rstd_try(advance(LexicalGoal::Div));
            }
            rstd_try(expect(Punctuator::LeftParen, LexicalGoal::RegExp));
            auto test = rstd_try(expression(1));
            rstd_try(expect(Punctuator::RightParen, LexicalGoal::RegExp));
            if (do_first) {
                if (is(Punctuator::Semicolon))
                    rstd_try(advance(LexicalGoal::RegExp));
            } else
                body = Some(rstd_try(statement(false)));
            return Ok(add_statement(begin, StatementData::Loop(test, *body, do_first)));
        }
        if (keyword("for"_str)) {
            rstd_try(advance(LexicalGoal::Div));
            bool asynchronous = keyword("await"_str);
            if (asynchronous) {
                if (!await_allowed_)
                    return Err(error("for-await is not allowed here"_str));
                ++awaits_;
                rstd_try(advance(LexicalGoal::Div));
            }
            rstd_try(expect(Punctuator::LeftParen, LexicalGoal::RegExp));
            auto outer = scope_;
            scope_ = new_scope();
            auto loop_scope = scope_;
            Option<StatementId> initializer;
            bool per_iteration = false;
            bool starts_let = keyword("let"_str);
            bool starts_async = keyword("async"_str);
            {
                InGuard in_guard(allow_in_, false);
                if (keyword("var"_str) || rstd_try(lexical_start()) ||
                    rstd_try(resource_start(true))) {
                    per_iteration = keyword("let"_str);
                    initializer = Some(rstd_try(variable(false, true)));
                } else if (!is(Punctuator::Semicolon)) {
                    auto init_begin = current_.span.begin;
                    auto expr = rstd_try(expression(1));
                    initializer = Some(add_statement(init_begin, StatementData::Expression(expr)));
                }
            }
            if (keyword("in"_str) || keyword("of"_str)) {
                bool of = keyword("of"_str);
                if (asynchronous && !of)
                    return Err(error("for-await requires of"_str));
                if (initializer.is_none())
                    return Err(error("missing loop binding"_str));
                const auto &head = script_.statement(*initializer).data;
                Option<ForBinding> binding;
                Option<ExpressionId> prefix;
                if (head.is_Variable()) {
                    const auto &declaration = head.as_Variable();
                    if (!of && is_resource_binding(declaration.kind))
                        return Err(error("using is not permitted in for-in"_str));
                    if (declaration.declarations.len() != usize(1))
                        return Err(error("iteration requires one binding"_str));
                    const auto &item = declaration.declarations[usize()];
                    if (item.initializer) {
                        if (of || strict_ || declaration.kind != DeclarationKind::Var ||
                            !script_.binding_identifier(item.pattern))
                            return Err(error("invalid iteration initializer"_str));
                        const auto target =
                            script_.pattern(item.pattern).data.as_Target().expression;
                        prefix = Some(add(item.span.begin,
                                          ExpressionData::Assignment(Punctuator::Assign, target,
                                                                     *item.initializer)));
                    }
                    binding = Some(ForBinding::Declaration(declaration.kind, item.pattern));
                } else {
                    auto target = head.as_Expression().expression;
                    const auto &expression = script_.expression(target).data;
                    if (of && (starts_let ||
                               (!asynchronous && starts_async && expression.is_Identifier())))
                        return Err(error("invalid for-of assignment head"_str));
                    binding =
                        Some(ForBinding::Assignment(rstd_try(pattern_from(target, false, true))));
                }
                rstd_try(advance(LexicalGoal::RegExp));
                auto object = rstd_try(expression_with_in(of ? 2 : 1));
                if (prefix)
                    object = add(script_.expression(*prefix).span.begin,
                                 ExpressionData::Binary(Punctuator::Comma, *prefix, object));
                rstd_try(expect(Punctuator::RightParen, LexicalGoal::RegExp));
                auto body = rstd_try(statement(false));
                scope_ = outer;
                if (of)
                    return Ok(
                        add_statement(begin, StatementData::ForOf(loop_scope, binding.unwrap(),
                                                                  object, body, asynchronous)));
                return Ok(add_statement(
                    begin, StatementData::ForIn(loop_scope, binding.unwrap(), object, body)));
            }
            if (asynchronous)
                return Err(error("for-await requires of"_str));
            if (initializer.is_some() && script_.statement(*initializer).data.is_Variable()) {
                const auto &declaration = script_.statement(*initializer).data.as_Variable();
                for (const auto &variable : declaration.declarations)
                    if (variable.initializer.is_none() &&
                        (is_const_binding(declaration.kind) ||
                         !script_.pattern(variable.pattern).data.is_Target()))
                        return Err(error("declaration requires an initializer"_str));
            }
            rstd_try(expect(Punctuator::Semicolon, LexicalGoal::RegExp));
            Option<ExpressionId> test, update;
            if (!is(Punctuator::Semicolon))
                test = Some(rstd_try(expression(1)));
            rstd_try(expect(Punctuator::Semicolon, LexicalGoal::RegExp));
            if (!is(Punctuator::RightParen))
                update = Some(rstd_try(expression(1)));
            rstd_try(expect(Punctuator::RightParen, LexicalGoal::RegExp));
            auto body = rstd_try(statement(false));
            scope_ = outer;
            return Ok(add_statement(begin, StatementData::For(loop_scope, initializer, test, update,
                                                              body, per_iteration)));
        }
        if (keyword("switch"_str)) {
            rstd_try(advance(LexicalGoal::Div));
            rstd_try(expect(Punctuator::LeftParen, LexicalGoal::RegExp));
            auto value = rstd_try(expression(1));
            rstd_try(expect(Punctuator::RightParen, LexicalGoal::Div));
            rstd_try(expect(Punctuator::LeftBrace, LexicalGoal::RegExp));
            auto outer = scope_;
            scope_ = new_scope();
            auto switch_scope = scope_;
            Vec<SwitchClause> clauses;
            bool has_default = false;
            while (!is(Punctuator::RightBrace)) {
                Option<ExpressionId> test;
                if (keyword("case"_str)) {
                    rstd_try(advance(LexicalGoal::RegExp));
                    test = Some(rstd_try(expression(1)));
                } else if (keyword("default"_str)) {
                    if (has_default)
                        return Err(error("duplicate default clause"_str));
                    has_default = true;
                    rstd_try(advance(LexicalGoal::Div));
                } else
                    return Err(error("expected case or default clause"_str));
                rstd_try(expect(Punctuator::Colon, LexicalGoal::RegExp));
                Vec<StatementId> body;
                while (!is(Punctuator::RightBrace) && !keyword("case"_str) &&
                       !keyword("default"_str))
                    body.push(rstd_try(statement(true, false, true)));
                clauses.push(SwitchClause{test, rstd::move(body)});
            }
            rstd_try(advance(LexicalGoal::RegExp));
            scope_ = outer;
            return Ok(add_statement(
                begin, StatementData::Switch(value, switch_scope, rstd::move(clauses))));
        }
        if (keyword("try"_str)) {
            rstd_try(advance(LexicalGoal::Div));
            if (!is(Punctuator::LeftBrace))
                return Err(error("expected try block"_str));
            auto body = rstd_try(statement());
            Option<CatchClause> handler;
            Option<StatementId> finalizer;
            if (keyword("catch"_str)) {
                rstd_try(advance(LexicalGoal::Div));
                Option<PatternId> parameter;
                if (is(Punctuator::LeftParen)) {
                    rstd_try(advance(LexicalGoal::RegExp));
                    parameter = Some(rstd_try(binding_pattern()));
                    rstd_try(expect(Punctuator::RightParen, LexicalGoal::Div));
                }
                if (!is(Punctuator::LeftBrace))
                    return Err(error("expected catch block"_str));
                const auto first_function = block_functions_.len();
                auto catch_body = rstd_try(statement());
                const auto &scope =
                    script_.scope(script_.statement(catch_body).data.as_Block().scope);
                if (parameter.is_some()) {
                    const auto &names = script_.pattern(*parameter).bound_names;
                    for (usize i{}; i < names.len(); ++i) {
                        for (usize j{}; j < i; ++j)
                            if (names[i].name == names[j].name)
                                return Err(Diagnostic{DiagnosticKind::SyntaxError, names[i].span,
                                                      "duplicate catch binding"_str});
                        for (const auto &decl : scope.lexical_names)
                            if (decl.name == names[i].name)
                                return Err(
                                    Diagnostic{DiagnosticKind::SyntaxError, decl.span,
                                               "catch parameter conflicts with declaration"_str});
                        if (script_.pattern(*parameter).data.is_Target())
                            continue;
                        for (auto n = first_function; n < block_functions_.len(); ++n) {
                            auto &candidate = block_functions_[n];
                            if (*script_.function(candidate.function).name == names[i].name)
                                candidate.blocked = true;
                        }
                        for (const auto &decl : scope.var_names)
                            if (decl.name == names[i].name)
                                return Err(
                                    Diagnostic{DiagnosticKind::SyntaxError, decl.span,
                                               "catch parameter conflicts with declaration"_str});
                    }
                }
                handler = Some(CatchClause{parameter, catch_body});
            }
            if (keyword("finally"_str)) {
                rstd_try(advance(LexicalGoal::Div));
                if (!is(Punctuator::LeftBrace))
                    return Err(error("expected finally block"_str));
                finalizer = Some(rstd_try(statement()));
            }
            if (handler.is_none() && finalizer.is_none())
                return Err(error("expected catch or finally"_str));
            return Ok(
                add_statement(begin, StatementData::Try(body, rstd::move(handler), finalizer)));
        }
        if (keyword("break"_str) || keyword("continue"_str)) {
            bool is_break = keyword("break"_str);
            rstd_try(advance(LexicalGoal::RegExp));
            Option<JsString> target;
            if (!current_.line_before && current_.data.is_Identifier())
                target = Some(rstd_try(binding_name(false, false)));
            rstd_try(semicolon());
            return Ok(add_statement(begin, is_break ? StatementData::Break(rstd::move(target))
                                                    : StatementData::Continue(rstd::move(target))));
        }
        if (keyword("throw"_str)) {
            rstd_try(advance(LexicalGoal::RegExp));
            if (current_.line_before)
                return Err(error("line terminator after throw"_str));
            auto value = rstd_try(expression(1));
            rstd_try(semicolon());
            return Ok(add_statement(begin, StatementData::Throw(value)));
        }
        if (keyword("return"_str)) {
            if (!in_function_)
                return Err(error("return outside function"_str));
            rstd_try(advance(LexicalGoal::RegExp));
            Option<ExpressionId> value;
            if (!current_.line_before && !current_.data.is_End() && !is(Punctuator::Semicolon) &&
                !is(Punctuator::RightBrace))
                value = Some(rstd_try(expression(1)));
            rstd_try(semicolon());
            return Ok(add_statement(begin, StatementData::Return(value)));
        }
        if (keyword("with"_str)) {
            if (strict_)
                return Err(error("with statement in strict code"_str));
            rstd_try(advance(LexicalGoal::Div));
            rstd_try(expect(Punctuator::LeftParen, LexicalGoal::RegExp));
            auto object = rstd_try(expression_with_in(1));
            rstd_try(expect(Punctuator::RightParen, LexicalGoal::RegExp));
            auto body = rstd_try(statement(false));
            return Ok(add_statement(begin, StatementData::With(object, body)));
        }
        if (keyword("debugger"_str)) {
            rstd_try(advance(LexicalGoal::RegExp));
            rstd_try(semicolon());
            return Ok(add_statement(begin, StatementData::Empty()));
        }
        if (current_.data.is_Identifier()) {
            auto goal = word("typeof"_str) || word("void"_str) || word("delete"_str) ||
                                word("new"_str) ||
                                (await_identifier_reserved() && word("await"_str)) ||
                                (yield_reserved_ && word("yield"_str))
                            ? LexicalGoal::RegExp
                            : LexicalGoal::Div;
            auto *next = rstd_try(peek_token(goal));
            if (next->data.is_Punctuator() &&
                next->data.as_Punctuator().value == Punctuator::Colon) {
                auto name = rstd_try(binding_name(false, false));
                rstd_try(expect(Punctuator::Colon, LexicalGoal::RegExp));
                auto body =
                    rstd_try(statement(false, !strict_ && (allow_lexical || labelled_function)));
                return Ok(add_statement(begin, StatementData::Label(rstd::move(name), body)));
            }
        }
        auto expr = rstd_try(expression(1));
        rstd_try(semicolon());
        return Ok(add_statement(begin, StatementData::Expression(expr)));
    }
    struct Label {
        JsString name;
        bool iteration;
    };
    auto iteration_target(StatementId id) const -> bool {
        while (script_.statement(id).data.is_Label())
            id = script_.statement(id).data.as_Label().body;
        const auto &data = script_.statement(id).data;
        return data.is_Loop() || data.is_For() || data.is_ForIn() || data.is_ForOf();
    }
    auto validate_statement(StatementId id, unsigned loops, unsigned switches,
                            Vec<Label> &labels) const -> Result<rstd::empty, Diagnostic> {
        const auto &node = script_.statement(id);
        const auto &data = node.data;
        auto invalid = [&]() -> Diagnostic {
            return {DiagnosticKind::SyntaxError, node.span,
                    "invalid break, continue, or label target"_str};
        };
        switch (data.tag()) {
        case StatementData::Tag::Break:
        case StatementData::Tag::Continue: {
            bool continuation = data.is_Continue();
            const auto &target = continuation ? data.as_Continue().target : data.as_Break().target;
            if (target.is_none()) {
                if (!loops && (continuation || !switches))
                    return Err(invalid());
            } else {
                bool found = false;
                for (const auto &label : labels)
                    if (label.name == *target) {
                        found = !continuation || label.iteration;
                        break;
                    }
                if (!found)
                    return Err(invalid());
            }
            break;
        }
        case StatementData::Tag::Label: {
            const auto &label = data.as_Label();
            for (const auto &active : labels)
                if (active.name == label.name)
                    return Err(invalid());
            labels.push(Label{label.name, iteration_target(label.body)});
            rstd_try(validate_statement(label.body, loops, switches, labels));
            (void)labels.pop();
            break;
        }
        case StatementData::Tag::Switch:
            for (const auto &clause : data.as_Switch().clauses)
                for (auto child : clause.body)
                    rstd_try(validate_statement(child, loops, switches + 1, labels));
            break;
        case StatementData::Tag::Try: {
            const auto &attempt = data.as_Try();
            rstd_try(validate_statement(attempt.body, loops, switches, labels));
            if (attempt.handler.is_some())
                rstd_try(validate_statement(attempt.handler->body, loops, switches, labels));
            if (attempt.finalizer.is_some())
                rstd_try(validate_statement(*attempt.finalizer, loops, switches, labels));
            break;
        }
        case StatementData::Tag::Block:
            for (auto child : data.as_Block().body)
                rstd_try(validate_statement(child, loops, switches, labels));
            break;
        case StatementData::Tag::With:
            rstd_try(validate_statement(data.as_With().body, loops, switches, labels));
            break;
        case StatementData::Tag::If:
            rstd_try(validate_statement(data.as_If().consequent, loops, switches, labels));
            if (data.as_If().alternate.is_some())
                rstd_try(validate_statement(*data.as_If().alternate, loops, switches, labels));
            break;
        case StatementData::Tag::Loop:
            rstd_try(validate_statement(data.as_Loop().body, loops + 1, switches, labels));
            break;
        case StatementData::Tag::For:
            rstd_try(validate_statement(data.as_For().body, loops + 1, switches, labels));
            break;
        case StatementData::Tag::ForIn:
            rstd_try(validate_statement(data.as_ForIn().body, loops + 1, switches, labels));
            break;
        case StatementData::Tag::ForOf:
            rstd_try(validate_statement(data.as_ForOf().body, loops + 1, switches, labels));
            break;
        default:
            break;
        }
        return Ok(rstd::empty{});
    }
    auto validate() const -> Result<rstd::empty, Diagnostic> {
        for (const auto &use : private_uses_) {
            Option<usize> scope = Some(usize(use.scope));
            bool found = false;
            while (scope.is_some() && !found) {
                const auto &record = private_scopes_[*scope];
                found = record.indices.get(PropertyKey(use.name)).is_some();
                scope = record.outer;
            }
            if (!found)
                return Err(Diagnostic{DiagnosticKind::SyntaxError, use.span,
                                      "undeclared private name"_str});
        }
        for (const auto &expression : script_.data_->expressions) {
            if (expression.pattern_only || !expression.data.is_Object())
                continue;
            bool prototype = false;
            for (const auto &entry : expression.data.as_Object().entries) {
                if (!entry.is_Property())
                    continue;
                auto kind = entry.as_Property().kind;
                if (kind == ObjectEntryKind::CoverInitialized)
                    return Err(Diagnostic{DiagnosticKind::SyntaxError, expression.span,
                                          "initializer in object expression"_str});
                if (kind == ObjectEntryKind::Prototype) {
                    if (prototype)
                        return Err(Diagnostic{DiagnosticKind::SyntaxError, expression.span,
                                              "duplicate prototype setter"_str});
                    prototype = true;
                }
            }
        }
        for (const auto &scope : script_.data_.get()->scopes) {
            for (usize i{}; i < scope.lexical_names.len(); ++i) {
                const auto &name = scope.lexical_names[i];
                for (usize j{}; j < i; ++j)
                    if (scope.lexical_names[j].name == name.name)
                        return Err(Diagnostic{DiagnosticKind::SyntaxError, name.span,
                                              "duplicate lexical declaration"_str});
                for (const auto &var : scope.var_names)
                    if (var.name == name.name)
                        return Err(Diagnostic{DiagnosticKind::SyntaxError, var.span,
                                              "var conflicts with lexical declaration"_str});
            }
        }
        if (script_.is_module()) {
            const auto &exports = script_.data_->export_entries;
            const auto &scope = script_.global_scope();
            for (usize index{}; index < exports.len(); ++index) {
                const auto &entry = exports[index];
                if (entry.kind == ExportKind::Local) {
                    bool found = false;
                    for (const auto &name : scope.lexical_names)
                        found |= name.name == entry.local_name;
                    for (const auto &name : scope.var_names)
                        found |= name.name == entry.local_name;
                    if (!found)
                        return Err(error("exported binding is not declared"_str));
                }
                if (entry.kind == ExportKind::Star)
                    continue;
                for (usize previous{}; previous < index; ++previous)
                    if (exports[previous].kind != ExportKind::Star &&
                        exports[previous].export_name == entry.export_name)
                        return Err(error("duplicate exported name"_str));
            }
        }
        Vec<Label> labels;
        for (auto id : script_.data_.get()->body)
            rstd_try(validate_statement(id, 0, 0, labels));
        for (const auto &function : script_.data_->functions)
            for (auto id : function.body)
                rstd_try(validate_statement(id, 0, 0, labels));
        return Ok(rstd::empty{});
    }

    void mark_tail_calls() {
        for (auto &function : script_.data_.get()->functions) {
            if (!function.strict || script_.scope(function.scope).resource_kind())
                continue;
            switch (function.kind) {
            case FunctionKind::Ordinary:
            case FunctionKind::Method:
            case FunctionKind::Getter:
            case FunctionKind::Setter:
            case FunctionKind::Arrow:
            case FunctionKind::ClassConstructor:
                break;
            default:
                continue;
            }
            Vec<StatementId> statements;
            Vec<ExpressionId> expressions;
            for (auto id : function.body)
                statements.push(StatementId(id));
            while (!statements.is_empty()) {
                const auto &data = script_.statement(statements.pop().unwrap()).data;
                if (data.is_Return()) {
                    if (data.as_Return().value.is_some())
                        expressions.push(ExpressionId(*data.as_Return().value));
                } else if (data.is_Block()) {
                    if (script_.scope(data.as_Block().scope).resource_kind())
                        continue;
                    for (auto id : data.as_Block().body)
                        statements.push(StatementId(id));
                } else if (data.is_If()) {
                    statements.push(StatementId(data.as_If().consequent));
                    if (data.as_If().alternate.is_some())
                        statements.push(StatementId(*data.as_If().alternate));
                } else if (data.is_Loop())
                    statements.push(StatementId(data.as_Loop().body));
                else if (data.is_For() && !script_.scope(data.as_For().scope).resource_kind())
                    statements.push(StatementId(data.as_For().body));
                else if (data.is_ForIn())
                    statements.push(StatementId(data.as_ForIn().body));
                else if (data.is_With())
                    statements.push(StatementId(data.as_With().body));
                else if (data.is_Label())
                    statements.push(StatementId(data.as_Label().body));
                else if (data.is_Switch()) {
                    for (const auto &clause : data.as_Switch().clauses)
                        for (auto id : clause.body)
                            statements.push(StatementId(id));
                } else if (data.is_Try()) {
                    if (data.as_Try().finalizer.is_some())
                        statements.push(StatementId(*data.as_Try().finalizer));
                    else if (data.as_Try().handler.is_some())
                        statements.push(StatementId(data.as_Try().handler->body));
                }
            }
            while (!expressions.is_empty()) {
                auto id = expressions.pop().unwrap();
                const auto &data = script_.expression(id).data;
                if (data.is_Call() || data.is_TaggedTemplate())
                    function.tail_calls.push(TailCallSite{id, None()});
                else if (data.is_OptionalChain()) {
                    const auto &links = data.as_OptionalChain().links;
                    if (!links.is_empty() && links[links.len() - usize(1)].data.is_Call())
                        function.tail_calls.push(TailCallSite{id, Some(links.len() - usize(1))});
                } else if (data.is_Parenthesized())
                    expressions.push(ExpressionId(data.as_Parenthesized().inner));
                else if (data.is_Conditional()) {
                    expressions.push(ExpressionId(data.as_Conditional().consequent));
                    expressions.push(ExpressionId(data.as_Conditional().alternate));
                } else if (data.is_Binary()) {
                    auto op = data.as_Binary().op;
                    if (op == Punctuator::Comma || op == Punctuator::And || op == Punctuator::Or ||
                        op == Punctuator::Nullish)
                        expressions.push(ExpressionId(data.as_Binary().right));
                }
            }
        }
    }

  public:
    Parser(Source source, ParseOptions options, EvalParseContext context = {},
           bool module_goal = false)
        : script_(rstd::move(source)), lexer_(script_.data_.get()->source, module_goal),
          options_(options), strict_(context.strict || module_goal),
          new_target_allowed_(context.new_target_allowed),
          super_property_allowed_(context.super_property_allowed),
          super_call_allowed_(context.super_call_allowed),
          arguments_allowed_(context.arguments_allowed) {
        script_.data_.get()->module = module_goal;
        await_reserved_ = module_goal;
        await_allowed_ = module_goal;
        private_scopes_.push(PrivateScope{});
        for (const auto &name : context.private_names)
            private_scopes_[usize()].add(PrivateDeclaration{name, 4, false});
    }
    auto source() const -> const Source & { return script_.source(); }
    auto dynamic_function(usize parameters_end, usize body_end)
        -> Result<ParsedFunction, Diagnostic> {
        rstd_try(advance(LexicalGoal::RegExp));
        auto function =
            rstd_try(parse_function(false, Some(FunctionBounds{parameters_end, body_end})));
        if (!current_.data.is_End())
            return Err(error("unexpected text after dynamic function"_str));
        rstd_try(validate());
        mark_tail_calls();
        return Ok(ParsedFunction{rstd::move(script_), function});
    }
    auto run(ModuleTransform *transform = nullptr) -> Result<Script, Diagnostic> {
        transform_ = transform;
        rstd_try(advance(LexicalGoal::RegExp));
        bool directives = true;
        for (;;) {
            if (transform_)
                transform_->module_item(current_.span.begin, script_.data_->expressions.len(),
                                        script_.export_entries().len(), script_.statements().len());
            if (current_.data.is_End())
                break;
            if (script_.is_module() && keyword("import"_str)) {
                auto *next = rstd_try(peek_token());
                bool expression = next->data.is_Punctuator() &&
                                  (next->data.as_Punctuator().value == Punctuator::LeftParen ||
                                   next->data.as_Punctuator().value == Punctuator::Dot);
                if (!expression) {
                    rstd_try(module_import());
                    directives = false;
                    continue;
                }
            }
            if (script_.is_module() && keyword("export"_str)) {
                auto declaration = rstd_try(module_export());
                if (declaration.is_some())
                    script_.data_.get()->body.push(StatementId(*declaration));
                directives = false;
                continue;
            }
            if (rstd_try(skip_empty_block())) {
                directives = false;
                continue;
            }
            auto id = rstd_try(statement());
            rstd_try(directive(id, directives));
            script_.data_.get()->body.push(StatementId(id));
        }
        rstd_try(validate());
        finish_block_functions(usize(), {}, false);
        mark_tail_calls();
        script_.data_.get()->strict = strict_;
        script_.data_.get()->top_level_await = script_.is_module() && awaits_ != usize();
        return Ok(rstd::move(script_));
    }
};

auto parse_dynamic_function(JsString parameters, JsString body, ParseOptions options,
                            DynamicFunctionKind kind, const Source *diagnostic_body)
    -> Result<ParsedFunction, Diagnostic> {
    auto source = JsString::from_utf8(
                      kind == DynamicFunctionKind::AsyncGenerator ? "async function* anonymous("_str
                      : kind == DynamicFunctionKind::Async        ? "async function anonymous("_str
                      : kind == DynamicFunctionKind::Generator    ? "function* anonymous("_str
                                                                  : "function anonymous("_str)
                      .concat(parameters)
                      .concat(JsString::from_utf8("\n"_str));
    auto parameters_end = source.length();
    source = source.concat(JsString::from_utf8(") {\n"_str))
                 .concat(body)
                 .concat(JsString::from_utf8("\n"_str));
    auto body_end = source.length();
    auto body_begin = body_end - usize(1) - body.length();
    source = source.concat(JsString::from_utf8("}"_str));
    Parser parser(Source(rstd::move(source), rstd::format("<Function>")), options);
    auto result = parser.dynamic_function(parameters_end, body_end);
    if (result.is_err()) {
        auto diagnostic = result.unwrap_err();
        if (diagnostic_body) {
            auto offset = [&](usize position) -> usize {
                if (position <= body_begin)
                    return usize();
                return position >= body_end ? body.length() : position - body_begin;
            };
            diagnostic.span = {offset(diagnostic.span.begin), offset(diagnostic.span.end)};
            diagnostic.source = {};
            diagnostic.set_source(*diagnostic_body);
        } else
            diagnostic.set_source(parser.source());
        return Err(rstd::move(diagnostic));
    }
    return result;
}
auto parse_eval(Source source, EvalParseContext context, ParseOptions options)
    -> Result<Script, Diagnostic> {
    Parser parser(rstd::move(source), options, context);
    auto result = parser.run();
    if (result.is_err()) {
        auto diagnostic = result.unwrap_err();
        diagnostic.set_source(parser.source());
        return Err(rstd::move(diagnostic));
    }
    return result;
}
auto parse_script(Source source, ParseOptions options) -> Result<Script, Diagnostic> {
    return parse_eval(rstd::move(source), {}, options);
}
auto parse_script(ref<str> source, ParseOptions options) -> Result<Script, Diagnostic> {
    return parse_script(Source(JsString::from_utf8(source)), options);
}
auto parse_module(Source source, ParseOptions options) -> Result<Script, Diagnostic> {
    Parser parser(rstd::move(source), options, {}, true);
    auto result = parser.run();
    if (result.is_err()) {
        auto diagnostic = result.unwrap_err();
        diagnostic.set_source(parser.source());
        return Err(rstd::move(diagnostic));
    }
    return result;
}
auto parse_module(ref<str> source, ParseOptions options) -> Result<Script, Diagnostic> {
    return parse_module(Source(JsString::from_utf8(source)), options);
}
static auto prepare(Source source, ParseOptions options, bool tokens, bool items)
    -> Result<PreparedModule, Diagnostic> {
    ModuleTransform transform(options.jsx_runtime, tokens, items);
    Parser parser(rstd::move(source), options, {}, true);
    auto parsed = parser.run(&transform);
    if (parsed.is_err()) {
        auto diagnostic = parsed.unwrap_err();
        diagnostic.set_source(parser.source());
        return Err(rstd::move(diagnostic));
    }
    return Ok(transform.finish(parsed.unwrap()));
}
auto prepare_module(Source source, ParseOptions options) -> Result<PreparedModule, Diagnostic> {
    return prepare(rstd::move(source), options, true, true);
}
auto transform_module(Source source, ParseOptions options, TransformOptions output)
    -> Result<TransformedModule, Diagnostic> {
    if (!options.typescript() && !options.jsx() && !output.minify && !output.tree_shaking &&
        !output.sourcemap) {
        auto code = source.text();
        return Ok(TransformedModule{
            rstd_try(parse_module(rstd::move(source), options)), rstd::move(code), {}});
    }
    auto prepared = rstd_try(prepare(rstd::move(source), options, output.minify || output.sourcemap,
                                     output.tree_shaking));
    return Ok(prepared.emit(output));
}
auto transform_module(ref<str> source, ParseOptions options, TransformOptions output)
    -> Result<TransformedModule, Diagnostic> {
    return transform_module(Source(JsString::from_utf8(source)), options, output);
}
} // namespace vecjs
