module;
#include <rstd/enum.hpp>

export module vecjs:parse.ast;
export import :parse.source;
export import :parse.token;
export import :core.value.core;
export import :parse.regexp;
import rstd;

using rstd::rc::make_rc;
using rstd::rc::Rc;
using namespace rstd::prelude;
using namespace rstd::literals;

export namespace vecjs {

struct ExpressionId {
    usize index;
};
struct PatternId {
    usize index;
};
struct StatementId {
    usize index;
};
struct FunctionId {
    usize index;
};
struct ClassId {
    usize index;
};
struct ScopeId {
    usize index;
};
enum class UnaryOperator { Plus, Minus, Not, BitNot, Void, TypeOf, Delete };
enum class DeclarationKind { Var, Let, Const, Import, Using, AwaitUsing };
constexpr auto is_resource_binding(DeclarationKind kind) -> bool {
    return kind == DeclarationKind::Using || kind == DeclarationKind::AwaitUsing;
}
constexpr auto is_const_binding(DeclarationKind kind) -> bool {
    return kind == DeclarationKind::Const || is_resource_binding(kind);
}
struct ModuleAttribute {
    JsString key;
    JsString value;
};
enum class ImportPhase { Evaluation, Source, Defer };
struct ModuleRequest {
    JsString specifier;
    Vec<ModuleAttribute> attributes;
    Span span{};
    bool namespace_only{};
    ImportPhase phase{};
    auto matches(const JsString &name, slice<ModuleAttribute> other) const -> bool {
        if (specifier != name || attributes.len() != other.len())
            return false;
        for (const auto &attribute : attributes) {
            bool found = false;
            for (const auto &candidate : other)
                found |= attribute.key == candidate.key && attribute.value == candidate.value;
            if (!found)
                return false;
        }
        return true;
    }
    auto equivalent(const ModuleRequest &other) const -> bool {
        return phase == other.phase && matches(other.specifier, other.attributes.as_slice());
    }
};
enum class ImportNameKind { Default, Named, Namespace };
struct ImportEntry {
    usize request;
    ImportNameKind kind;
    JsString import_name;
    JsString local_name;
};
enum class ExportKind { Local, Indirect, Star, Namespace, DefaultExpression };
inline auto default_export_binding_name() -> JsString {
    using namespace rstd::literals;
    return JsString::from_utf8("*default*"_str);
}
struct ExportEntry {
    ExportKind kind;
    Option<usize> request;
    JsString import_name;
    JsString local_name;
    JsString export_name;
    Option<ExpressionId> expression;
};
enum class FunctionKind {
    Ordinary,
    Generator,
    GeneratorMethod,
    AsyncGenerator,
    AsyncGeneratorMethod,
    Async,
    AsyncMethod,
    AsyncArrow,
    Method,
    Getter,
    Setter,
    Arrow,
    ClassConstructor,
    DefaultClassConstructor,
    FieldInitializer,
    StaticBlock
};
constexpr auto is_arrow(FunctionKind kind) -> bool {
    return kind == FunctionKind::Arrow || kind == FunctionKind::AsyncArrow;
}
enum class ObjectEntryKind { Data, Prototype, Method, CoverInitialized };
enum class RelationalOperator { In, InstanceOf };
class ObjectEntry {
    RSTD_ENUM(ObjectEntry,
              (Property,
               (ObjectEntryKind kind; ExpressionId key; ExpressionId value; bool computed;)),
              (Spread, (ExpressionId expression; Span span;)))
};
struct ExpressionElement {
    ExpressionId expression;
    bool spread;
    Span span;
};

struct TemplatePart {
    JsString raw;
    Option<JsString> cooked;
};

class ChainLinkData {
    RSTD_ENUM(ChainLinkData, (Member, (ExpressionId key;)), (Private, (JsString name;)),
              (Call, (Vec<ExpressionElement> arguments;)))
};
struct ChainLink {
    ChainLinkData data;
    bool optional;
    Span span;
};

class ExpressionData {
    RSTD_ENUM(
        ExpressionData, (Literal, (Value value;)), (RegExp, (Rc<regexp::Program> program;)),
        (Identifier, (JsString name;)), (This),
        (Yield, (Option<ExpressionId> operand; bool delegate;)), (Await, (ExpressionId operand;)),
        (Parenthesized, (ExpressionId inner;)), (Function, (FunctionId function;)),
        (Call, (ExpressionId callee; Vec<ExpressionElement> arguments;)),
        (Template, (Vec<TemplatePart> parts; Vec<ExpressionId> substitutions;)),
        (TaggedTemplate, (ExpressionId callee; ExpressionId literal;)),
        (New, (ExpressionId callee; Vec<ExpressionElement> arguments;)), (NewTarget), (ImportMeta),
        (ImportCall, (ExpressionId specifier; Option<ExpressionId> options; ImportPhase phase;)),
        (Object, (Vec<ObjectEntry> entries; bool trailing_comma;)),
        (Array, (Vec<Option<ExpressionElement>> elements; bool trailing_comma;)),
        (Member, (ExpressionId base; ExpressionId key;)),
        (PrivateMember, (ExpressionId base; JsString name;)),
        (PrivateIn, (JsString name; ExpressionId object;)),
        (OptionalChain, (ExpressionId base; Vec<ChainLink> links;)),
        (SuperProperty, (ExpressionId key;)), (SuperCall, (Vec<ExpressionElement> arguments;)),
        (Class, (ClassId definition;)), (Unary, (UnaryOperator op; ExpressionId operand;)),
        (Binary, (Punctuator op; ExpressionId left; ExpressionId right;)),
        (Relation, (RelationalOperator op; ExpressionId left; ExpressionId right;)),
        (Assignment, (Punctuator op; ExpressionId target; ExpressionId value;)),
        (Destructure, (PatternId pattern; ExpressionId value;)),
        (Update, (ExpressionId target; bool increment; bool prefix;)), (InvalidAssignment),
        (Conditional, (ExpressionId condition; ExpressionId consequent; ExpressionId alternate;)))
};

struct Expression {
    Span span;
    ExpressionData data;
    bool pattern_only{};
};
struct BoundName {
    JsString name;
    Span span;
};
struct PatternProperty {
    ExpressionId key;
    PatternId value;
    bool computed;
};
class PatternData {
    RSTD_ENUM(PatternData, (Target, (ExpressionId expression;)),
              (Default, (PatternId target; ExpressionId initializer;)),
              (Array, (Vec<Option<PatternId>> elements; Option<PatternId> rest;)),
              (Object, (Vec<PatternProperty> properties; Option<PatternId> rest;)))
};
struct Pattern {
    Span span;
    PatternData data;
    Vec<BoundName> bound_names;
    bool has_expressions{};
    bool binding_valid{true};
};
struct VariableDeclarator {
    PatternId pattern;
    Span span;
    Option<ExpressionId> initializer;
};
struct DeclaredName {
    JsString name;
    Span span;
    DeclarationKind kind;
};
struct FunctionDeclaration {
    JsString name;
    Span span;
    FunctionId function;
    bool default_export{};
};
struct ScopeInfo {
    Option<ScopeId> parent;
    Vec<DeclaredName> lexical_names;
    Vec<DeclaredName> var_names;
    Vec<FunctionDeclaration> functions;
    bool var_scope{};

    auto resource_kind() const -> Option<DeclarationKind> {
        Option<DeclarationKind> kind;
        for (const auto &binding : lexical_names) {
            if (binding.kind == DeclarationKind::AwaitUsing)
                return Some(DeclarationKind::AwaitUsing);
            if (binding.kind == DeclarationKind::Using)
                kind = Some(DeclarationKind::Using);
        }
        return kind;
    }
};

struct SwitchClause {
    Option<ExpressionId> test;
    Vec<StatementId> body;
};
struct CatchClause {
    Option<PatternId> parameter;
    StatementId body;
};

class ForBinding {
    RSTD_ENUM(ForBinding, (Assignment, (PatternId pattern;)),
              (Declaration, (DeclarationKind kind; PatternId pattern;)))
};

class StatementData {
    RSTD_ENUM(StatementData, (Empty), (Expression, (ExpressionId expression;)),
              (ExportDefault, (ExpressionId expression;)),
              (Variable, (DeclarationKind kind; Vec<VariableDeclarator> declarations;)),
              (Block, (ScopeId scope; Vec<StatementId> body;)),
              (With, (ExpressionId object; StatementId body;)),
              (If, (ExpressionId test; StatementId consequent; Option<StatementId> alternate;)),
              (Loop, (ExpressionId test; StatementId body; bool do_first;)),
              (For, (ScopeId scope; Option<StatementId> initializer; Option<ExpressionId> test;
                     Option<ExpressionId> update; StatementId body; bool per_iteration;)),
              (ForIn, (ScopeId scope; ForBinding binding; ExpressionId object; StatementId body;)),
              (ForOf, (ScopeId scope; ForBinding binding; ExpressionId iterable; StatementId body;
                       bool asynchronous;)),
              (Switch, (ExpressionId value; ScopeId scope; Vec<SwitchClause> clauses;)),
              (Try,
               (StatementId body; Option<CatchClause> handler; Option<StatementId> finalizer;)),
              (Break, (Option<JsString> target;)), (Continue, (Option<JsString> target;)),
              (Function, (FunctionId function;)), (Class, (ClassId definition;)),
              (Return, (Option<ExpressionId> value;)), (Throw, (ExpressionId value;)),
              (Label, (JsString name; StatementId body;)))
};

struct Statement {
    Span span;
    StatementData data;
};
class Parser;

struct Parameter {
    PatternId pattern;
    Span span;
    Option<ExpressionId> initializer;
    bool rest{};
};
struct TailCallSite {
    ExpressionId expression;
    Option<usize> chain_link;
};
enum class BlockBinding { None, Local, Script };
struct FunctionInfo {
    Span span;
    Option<JsString> name;
    Vec<Parameter> parameters;
    ScopeId scope;
    Vec<StatementId> body;
    bool strict{};
    bool simple_parameters{true};
    FunctionKind kind{FunctionKind::Ordinary};
    bool has_parameter_expressions{};
    Vec<BoundName> parameter_names;
    Option<ExpressionId> initializer{};
    Vec<TailCallSite> tail_calls{};
    bool may_use_arguments{true};
    usize body_expression_begin{usize::MAX};
    usize body_expression_end{};
    BlockBinding block_binding{};

    auto can_bind_parameters_directly() const -> bool {
        return simple_parameters && !has_parameter_expressions &&
               parameters.len() == parameter_names.len() && (is_arrow(kind) || !may_use_arguments);
    }
};

class ClassElementName {
    RSTD_ENUM(ClassElementName, (Public, (ExpressionId expression;)), (Private, (JsString name;)))
};
class ClassElement {
    RSTD_ENUM(ClassElement,
              (Method, (ClassElementName key; FunctionId function; bool static_;
                        Vec<ExpressionId> decorators;)),
              (Field, (ClassElementName key; Option<FunctionId> initializer; bool static_;
                       bool accessor; Vec<ExpressionId> decorators;)),
              (StaticBlock, (FunctionId function;)))
  public:
    auto decorators() const -> slice<ExpressionId> {
        if (is_Method())
            return as_Method().decorators.as_slice();
        if (is_Field())
            return as_Field().decorators.as_slice();
        return {};
    }
};
struct ClassInfo {
    Span span;
    Option<JsString> name;
    Option<ExpressionId> heritage;
    FunctionId constructor;
    Vec<ClassElement> elements;
    Vec<JsString> private_names;
    Vec<ExpressionId> decorators;
};

class Script {
    struct Storage {
        Source source;
        Vec<Expression> expressions;
        Vec<Pattern> patterns;
        Vec<Statement> statements;
        Vec<StatementId> body;
        Vec<JsString> block_function_vars;
        Vec<ScopeInfo> scopes;
        Vec<FunctionInfo> functions;
        Vec<ClassInfo> classes;
        bool strict{};
        bool module{};
        bool top_level_await{};
        Option<Span> first_dynamic_import;
        Vec<ModuleRequest> module_requests;
        Vec<ImportEntry> import_entries;
        Vec<ExportEntry> export_entries;
        explicit Storage(Source input) : source(rstd::move(input)) {
            scopes.push(ScopeInfo{None(), {}, {}, {}, true});
        }
    };
    Rc<Storage> data_;
    explicit Script(Source source) : data_(make_rc<Storage>(rstd::move(source))) {}
    friend class Parser;
    friend class ScriptImage;

  public:
    Script(const Script &) = default;
    Script(Script &&) = default;
    auto operator=(const Script &) -> Script & = default;
    auto operator=(Script &&) -> Script & = default;
    auto same_identity(const Script &other) const -> bool {
        return Rc<Storage>::ptr_eq(data_, other.data_);
    }
    auto storage_identity() const -> const void * { return data_.get(); }
    auto source() const -> const Source & { return data_->source; }
    auto expression(ExpressionId id) const -> const Expression & {
        return data_->expressions[id.index];
    }
    auto has_expression(ExpressionId id) const -> bool {
        return id.index < data_->expressions.len();
    }
    auto identifier_name(ExpressionId id) const -> const JsString * {
        const auto &data = expression(id).data;
        return data.is_Identifier() ? &data.as_Identifier().name : nullptr;
    }
    auto pattern(PatternId id) const -> const Pattern & { return data_->patterns[id.index]; }
    auto has_pattern(PatternId id) const -> bool { return id.index < data_->patterns.len(); }
    auto binding_identifier(PatternId id) const -> const JsString * {
        const auto &data = pattern(id).data;
        return data.is_Target() ? identifier_name(data.as_Target().expression) : nullptr;
    }
    auto statement(StatementId id) const -> const Statement & {
        return data_->statements[id.index];
    }
    auto statements() const -> slice<StatementId> { return data_->body.as_slice(); }
    auto scope(ScopeId id) const -> const ScopeInfo & { return data_->scopes[id.index]; }
    auto has_scope(ScopeId id) const -> bool { return id.index < data_->scopes.len(); }
    auto block_function_vars() const -> slice<JsString> {
        return data_->block_function_vars.as_slice();
    }
    auto global_scope() const -> const ScopeInfo & { return data_->scopes[usize()]; }
    auto function_count() const -> usize { return data_->functions.len(); }
    auto function(FunctionId id) const -> const FunctionInfo & {
        return data_->functions[id.index];
    }
    template <class Visit> auto visit_closure_names(FunctionId id, Visit visit) const -> bool {
        const auto &fn = function(id);
        if (!fn.strict || !fn.can_bind_parameters_directly() || fn.may_use_arguments ||
            fn.body_expression_begin > fn.body_expression_end)
            return false;
        // The range includes nested functions. Only exclude names hidden throughout the body.
        for (auto i = fn.body_expression_begin; i < fn.body_expression_end; ++i) {
            const auto &expr = data_->expressions[i].data;
            if (expr.is_This() || expr.is_NewTarget() || expr.is_SuperCall() ||
                expr.is_SuperProperty())
                return false;
            if (!expr.is_Identifier())
                continue;
            const auto &name = expr.as_Identifier().name;
            bool local = false;
            for (const auto &parameter : fn.parameter_names)
                if (parameter.name == name) {
                    local = true;
                    break;
                }
            if (!local)
                visit(name);
        }
        return true;
    }
    auto is_tail_call(FunctionId function_id, ExpressionId expression_id,
                      Option<usize> chain_link = None()) const -> bool {
        for (const auto &site : function(function_id).tail_calls)
            if (site.expression.index == expression_id.index && site.chain_link == chain_link)
                return true;
        return false;
    }
    auto class_info(ClassId id) const -> const ClassInfo & { return data_->classes[id.index]; }
    auto has_class(ClassId id) const -> bool { return id.index < data_->classes.len(); }
    auto strict() const -> bool { return data_->strict; }
    auto is_module() const -> bool { return data_->module; }
    auto has_top_level_await() const -> bool { return data_->top_level_await; }
    auto first_dynamic_import() const -> Option<Span> { return data_->first_dynamic_import; }
    auto has_dynamic_import() const -> bool { return data_->first_dynamic_import.is_some(); }
    auto module_requests() const -> slice<ModuleRequest> {
        return data_->module_requests.as_slice();
    }
    auto import_entries() const -> slice<ImportEntry> { return data_->import_entries.as_slice(); }
    auto export_entries() const -> slice<ExportEntry> { return data_->export_entries.as_slice(); }
};

auto serialize_script(const Script &script) -> Result<Vec<u8>, Diagnostic>;
// Only use snapshots authenticated by the host. Checksums do not establish source equivalence.
auto restore_trusted_script(const Source &source, slice<u8> bytes, bool module = true)
    -> Result<Script, Diagnostic>;

enum class DynamicFunctionKind { Ordinary, Generator, Async, AsyncGenerator };
struct ParsedFunction {
    Script script;
    FunctionId function;
};
struct SourceMap {
    String source;
    String content;
    String mappings;
};
struct TransformedModule {
    Script script;
    JsString code;
    Option<SourceMap> sourcemap;
};
struct TransformOptions {
    bool minify{};
    bool tree_shaking{};
    bool sourcemap{};
    ref<str> source_name{""_str};
    // None keeps the public interface. An empty slice means no exports are requested.
    Option<slice<JsString>> used_exports{};
};
class PreparedModule {
    struct Edit {
        Span span;
        String text;
        bool factory{};
    };
    struct Item {
        usize start;
        usize expressions;
        usize exports;
        usize statements;
    };
    struct Storage {
        Vec<Edit> edits_;
        Vec<Span> boundaries_;
        Vec<Span> tokens_;
        Vec<Item> items_;
        Option<usize> import_at_;
        String alias_;
        String injection_;
    };
    Rc<Storage> data_;
    Script script_;
    PreparedModule(Script input, Storage data)
        : data_(make_rc<Storage>(rstd::move(data))), script_(rstd::move(input)) {}
    friend class ModuleTransform;
    friend class ModuleShaker;

  public:
    auto script() const -> const Script & { return script_; }
    auto emit(TransformOptions options = {}) const -> TransformedModule;
};
enum class SourceSyntax { JavaScript, JSX, TypeScript, TSX };
struct ParseOptions {
    unsigned max_depth{256};
    SourceSyntax syntax{SourceSyntax::JavaScript};
    ref<str> jsx_runtime{""_str};

    auto jsx() const -> bool { return syntax == SourceSyntax::JSX || syntax == SourceSyntax::TSX; }
    auto typescript() const -> bool {
        return syntax == SourceSyntax::TypeScript || syntax == SourceSyntax::TSX;
    }
};
struct EvalParseContext {
    bool strict{};
    bool new_target_allowed{};
    bool super_property_allowed{};
    bool super_call_allowed{};
    bool arguments_allowed{true};
    slice<JsString> private_names{};
};
auto parse_eval(Source source, EvalParseContext context, ParseOptions options = {})
    -> Result<Script, Diagnostic>;
auto parse_dynamic_function(JsString parameters, JsString body, ParseOptions options = {},
                            DynamicFunctionKind kind = DynamicFunctionKind::Ordinary,
                            const Source *diagnostic_body = nullptr)
    -> Result<ParsedFunction, Diagnostic>;
auto parse_script(Source source, ParseOptions options = {}) -> Result<Script, Diagnostic>;
auto parse_script(ref<str> source, ParseOptions options = {}) -> Result<Script, Diagnostic>;
auto parse_module(Source source, ParseOptions options = {}) -> Result<Script, Diagnostic>;
auto parse_module(ref<str> source, ParseOptions options = {}) -> Result<Script, Diagnostic>;
auto prepare_module(Source source, ParseOptions options = {}) -> Result<PreparedModule, Diagnostic>;
auto transform_module(Source source, ParseOptions options = {}, TransformOptions output = {})
    -> Result<TransformedModule, Diagnostic>;
auto transform_module(ref<str> source, ParseOptions options = {}, TransformOptions output = {})
    -> Result<TransformedModule, Diagnostic>;

} // namespace vecjs
