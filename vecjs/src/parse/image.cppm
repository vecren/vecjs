module vecjs:parse.image;

import :parse.ast;
import :parse.image_io;
import rstd;

using rstd::rc::Rc;
using namespace rstd::prelude;
using namespace rstd::literals;

namespace vecjs::script_image {
constexpr unsigned magic = 0x43534a56; // VJSC
constexpr unsigned version = 1;
// Bump when table layouts, tags, scope numbering or execution semantics change.
constexpr unsigned semantics = 5;

template <class T> struct Fields;
template <auto... Pointer> struct Members {
    static void encode(auto &writer, const auto &item) { (writer.write(item.*Pointer), ...); }
    template <class T> static auto decode(auto &reader) -> T {
        return T{
            reader.template read<typename rstd::PayloadMemberType<decltype(Pointer)>::type>()...};
    }
};

#define VECJS_SCRIPT_FIELDS(record, ...)                                                           \
    template <> struct Fields<record> {                                                            \
        using T = record;                                                                          \
        using type = Members<__VA_ARGS__>;                                                         \
    };
VECJS_SCRIPT_FIELDS(ModuleAttribute, &T::key, &T::value)
VECJS_SCRIPT_FIELDS(ModuleRequest, &T::specifier, &T::attributes, &T::span, &T::namespace_only,
                    &T::phase)
VECJS_SCRIPT_FIELDS(ImportEntry, &T::request, &T::kind, &T::import_name, &T::local_name)
VECJS_SCRIPT_FIELDS(ExportEntry, &T::kind, &T::request, &T::import_name, &T::local_name,
                    &T::export_name, &T::expression)
VECJS_SCRIPT_FIELDS(ObjectEntry::Property_payload, &T::kind, &T::key, &T::value, &T::computed)
VECJS_SCRIPT_FIELDS(ObjectEntry::Spread_payload, &T::expression, &T::span)
VECJS_SCRIPT_FIELDS(ExpressionElement, &T::expression, &T::spread, &T::span)
VECJS_SCRIPT_FIELDS(TemplatePart, &T::raw, &T::cooked)
VECJS_SCRIPT_FIELDS(ChainLinkData::Member_payload, &T::key)
VECJS_SCRIPT_FIELDS(ChainLinkData::Private_payload, &T::name)
VECJS_SCRIPT_FIELDS(ChainLinkData::Call_payload, &T::arguments)
VECJS_SCRIPT_FIELDS(ChainLink, &T::data, &T::optional, &T::span)
VECJS_SCRIPT_FIELDS(ExpressionData::Literal_payload, &T::value)
VECJS_SCRIPT_FIELDS(ExpressionData::RegExp_payload, &T::program)
VECJS_SCRIPT_FIELDS(ExpressionData::Identifier_payload, &T::name)
VECJS_SCRIPT_FIELDS(ExpressionData::Yield_payload, &T::operand, &T::delegate)
VECJS_SCRIPT_FIELDS(ExpressionData::Await_payload, &T::operand)
VECJS_SCRIPT_FIELDS(ExpressionData::Parenthesized_payload, &T::inner)
VECJS_SCRIPT_FIELDS(ExpressionData::Function_payload, &T::function)
VECJS_SCRIPT_FIELDS(ExpressionData::Call_payload, &T::callee, &T::arguments)
VECJS_SCRIPT_FIELDS(ExpressionData::Template_payload, &T::parts, &T::substitutions)
VECJS_SCRIPT_FIELDS(ExpressionData::TaggedTemplate_payload, &T::callee, &T::literal)
VECJS_SCRIPT_FIELDS(ExpressionData::New_payload, &T::callee, &T::arguments)
VECJS_SCRIPT_FIELDS(ExpressionData::ImportCall_payload, &T::specifier, &T::options, &T::phase)
VECJS_SCRIPT_FIELDS(ExpressionData::Object_payload, &T::entries, &T::trailing_comma)
VECJS_SCRIPT_FIELDS(ExpressionData::Array_payload, &T::elements, &T::trailing_comma)
VECJS_SCRIPT_FIELDS(ExpressionData::Member_payload, &T::base, &T::key)
VECJS_SCRIPT_FIELDS(ExpressionData::PrivateMember_payload, &T::base, &T::name)
VECJS_SCRIPT_FIELDS(ExpressionData::PrivateIn_payload, &T::name, &T::object)
VECJS_SCRIPT_FIELDS(ExpressionData::OptionalChain_payload, &T::base, &T::links)
VECJS_SCRIPT_FIELDS(ExpressionData::SuperProperty_payload, &T::key)
VECJS_SCRIPT_FIELDS(ExpressionData::SuperCall_payload, &T::arguments)
VECJS_SCRIPT_FIELDS(ExpressionData::Class_payload, &T::definition)
VECJS_SCRIPT_FIELDS(ExpressionData::Unary_payload, &T::op, &T::operand)
VECJS_SCRIPT_FIELDS(ExpressionData::Binary_payload, &T::op, &T::left, &T::right)
VECJS_SCRIPT_FIELDS(ExpressionData::Relation_payload, &T::op, &T::left, &T::right)
VECJS_SCRIPT_FIELDS(ExpressionData::Assignment_payload, &T::op, &T::target, &T::value)
VECJS_SCRIPT_FIELDS(ExpressionData::Destructure_payload, &T::pattern, &T::value)
VECJS_SCRIPT_FIELDS(ExpressionData::Update_payload, &T::target, &T::increment, &T::prefix)
VECJS_SCRIPT_FIELDS(ExpressionData::Conditional_payload, &T::condition, &T::consequent,
                    &T::alternate)
VECJS_SCRIPT_FIELDS(Expression, &T::span, &T::data, &T::pattern_only)
VECJS_SCRIPT_FIELDS(BoundName, &T::name, &T::span)
VECJS_SCRIPT_FIELDS(PatternProperty, &T::key, &T::value, &T::computed)
VECJS_SCRIPT_FIELDS(PatternData::Target_payload, &T::expression)
VECJS_SCRIPT_FIELDS(PatternData::Default_payload, &T::target, &T::initializer)
VECJS_SCRIPT_FIELDS(PatternData::Array_payload, &T::elements, &T::rest)
VECJS_SCRIPT_FIELDS(PatternData::Object_payload, &T::properties, &T::rest)
VECJS_SCRIPT_FIELDS(Pattern, &T::span, &T::data, &T::bound_names, &T::has_expressions,
                    &T::binding_valid)
VECJS_SCRIPT_FIELDS(VariableDeclarator, &T::pattern, &T::span, &T::initializer)
VECJS_SCRIPT_FIELDS(DeclaredName, &T::name, &T::span, &T::kind)
VECJS_SCRIPT_FIELDS(FunctionDeclaration, &T::name, &T::span, &T::function, &T::default_export)
VECJS_SCRIPT_FIELDS(ScopeInfo, &T::parent, &T::lexical_names, &T::var_names, &T::functions,
                    &T::var_scope)
VECJS_SCRIPT_FIELDS(SwitchClause, &T::test, &T::body)
VECJS_SCRIPT_FIELDS(CatchClause, &T::parameter, &T::body)
VECJS_SCRIPT_FIELDS(ForBinding::Assignment_payload, &T::pattern)
VECJS_SCRIPT_FIELDS(ForBinding::Declaration_payload, &T::kind, &T::pattern)
VECJS_SCRIPT_FIELDS(StatementData::Expression_payload, &T::expression)
VECJS_SCRIPT_FIELDS(StatementData::ExportDefault_payload, &T::expression)
VECJS_SCRIPT_FIELDS(StatementData::Variable_payload, &T::kind, &T::declarations)
VECJS_SCRIPT_FIELDS(StatementData::Block_payload, &T::scope, &T::body)
VECJS_SCRIPT_FIELDS(StatementData::With_payload, &T::object, &T::body)
VECJS_SCRIPT_FIELDS(StatementData::If_payload, &T::test, &T::consequent, &T::alternate)
VECJS_SCRIPT_FIELDS(StatementData::Loop_payload, &T::test, &T::body, &T::do_first)
VECJS_SCRIPT_FIELDS(StatementData::For_payload, &T::scope, &T::initializer, &T::test, &T::update,
                    &T::body, &T::per_iteration)
VECJS_SCRIPT_FIELDS(StatementData::ForIn_payload, &T::scope, &T::binding, &T::object, &T::body)
VECJS_SCRIPT_FIELDS(StatementData::ForOf_payload, &T::scope, &T::binding, &T::iterable, &T::body,
                    &T::asynchronous)
VECJS_SCRIPT_FIELDS(StatementData::Switch_payload, &T::value, &T::scope, &T::clauses)
VECJS_SCRIPT_FIELDS(StatementData::Try_payload, &T::body, &T::handler, &T::finalizer)
VECJS_SCRIPT_FIELDS(StatementData::Break_payload, &T::target)
VECJS_SCRIPT_FIELDS(StatementData::Continue_payload, &T::target)
VECJS_SCRIPT_FIELDS(StatementData::Function_payload, &T::function)
VECJS_SCRIPT_FIELDS(StatementData::Class_payload, &T::definition)
VECJS_SCRIPT_FIELDS(StatementData::Return_payload, &T::value)
VECJS_SCRIPT_FIELDS(StatementData::Throw_payload, &T::value)
VECJS_SCRIPT_FIELDS(StatementData::Label_payload, &T::name, &T::body)
VECJS_SCRIPT_FIELDS(Statement, &T::span, &T::data)
VECJS_SCRIPT_FIELDS(Parameter, &T::pattern, &T::span, &T::initializer, &T::rest)
VECJS_SCRIPT_FIELDS(TailCallSite, &T::expression, &T::chain_link)
VECJS_SCRIPT_FIELDS(FunctionInfo, &T::span, &T::name, &T::parameters, &T::scope, &T::body,
                    &T::strict, &T::simple_parameters, &T::kind, &T::has_parameter_expressions,
                    &T::parameter_names, &T::initializer, &T::tail_calls, &T::may_use_arguments,
                    &T::body_expression_begin, &T::body_expression_end, &T::block_binding)
VECJS_SCRIPT_FIELDS(ClassElementName::Public_payload, &T::expression)
VECJS_SCRIPT_FIELDS(ClassElementName::Private_payload, &T::name)
VECJS_SCRIPT_FIELDS(ClassElement::Method_payload, &T::key, &T::function, &T::static_,
                    &T::decorators)
VECJS_SCRIPT_FIELDS(ClassElement::Field_payload, &T::key, &T::initializer, &T::static_,
                    &T::accessor, &T::decorators)
VECJS_SCRIPT_FIELDS(ClassElement::StaticBlock_payload, &T::function)
VECJS_SCRIPT_FIELDS(ClassInfo, &T::span, &T::name, &T::heritage, &T::constructor, &T::elements,
                    &T::private_names, &T::decorators)
#undef VECJS_SCRIPT_FIELDS

template <class T> struct Container;
template <class T> struct Container<Vec<T>> {
    using element = T;
};
template <class T> struct Container<Option<T>> {
    using optional = T;
};

constexpr auto last(UnaryOperator) { return UnaryOperator::Delete; }
constexpr auto last(DeclarationKind) { return DeclarationKind::AwaitUsing; }
constexpr auto last(ImportPhase) { return ImportPhase::Defer; }
constexpr auto last(ImportNameKind) { return ImportNameKind::Namespace; }
constexpr auto last(ExportKind) { return ExportKind::DefaultExpression; }
constexpr auto last(BlockBinding) { return BlockBinding::Script; }
constexpr auto last(FunctionKind) { return FunctionKind::StaticBlock; }
constexpr auto last(ObjectEntryKind) { return ObjectEntryKind::CoverInitialized; }
constexpr auto last(RelationalOperator) { return RelationalOperator::InstanceOf; }
constexpr auto last(Punctuator) { return Punctuator::At; }

struct Sizes {
    usize expressions, patterns, statements, scopes, functions, classes, requests;

    auto limit(ExpressionId) const -> usize { return expressions; }
    auto limit(PatternId) const -> usize { return patterns; }
    auto limit(StatementId) const -> usize { return statements; }
    auto limit(ScopeId) const -> usize { return scopes; }
    auto limit(FunctionId) const -> usize { return functions; }
    auto limit(ClassId) const -> usize { return classes; }
};

class Writer : public image_io::Writer {
    rstd::collections::HashMap<u64, usize> names_;
    Vec<JsString> strings_;

    void atom(const JsString &value) {
        auto hash = u64(image_io::fingerprint(value.units()));
        if (auto known = names_.get(hash); known && strings_[**known] == value) {
            index(**known + usize(1));
            return;
        }
        // Zero introduces a new string in encounter order. Compare code units on hash collision.
        byte(0);
        (void)names_.insert(rstd::move(hash), strings_.len());
        strings_.push(JsString(value));
        index(value.length());
        for (auto unit : value.units())
            integer(unit.to_primitive());
    }

    template <class T, class Case> static void variant(Writer &writer, const T &value) {
        if constexpr (!rstd::mtp::same_as<typename Case::payload_type, void>)
            writer.write(Case::get(value));
    }
    template <class T, class... Case> void choice(const T &value, rstd::VariantList<Case...>) {
        static_assert(sizeof...(Case) <= 256);
        static constexpr void (*table[])(Writer &, const T &) = {&variant<T, Case>...};
        byte(static_cast<unsigned>(value.index()));
        table[value.index()](*this, value);
    }

  public:
    template <class T> void write(const T &value) {
        if constexpr (rstd::mtp::same_as<T, bool>)
            byte(value);
        else if constexpr (rstd::mtp::same_as<T, usize>) {
            if (value == usize::MAX)
                integer(u32::MAX.to_primitive());
            else
                index(value);
        } else if constexpr (rstd::mtp::same_as<T, Span>) {
            if (value.end < value.begin) {
                valid = false;
                return;
            }
            index(value.begin);
            index(value.end - value.begin);
        } else if constexpr (rstd::mtp::same_as<T, JsString>)
            atom(value);
        else if constexpr (rstd::mtp::same_as<T, Value>)
            constant(value, [this](const JsString &text) { atom(text); });
        else if constexpr (rstd::mtp::same_as<T, Rc<regexp::Program>>) {
            atom(value->source());
            atom(value->flags().original());
        } else if constexpr (requires { Sizes{}.limit(value); })
            index(value.index);
        else if constexpr (requires { last(value); })
            byte(static_cast<unsigned>(value));
        else if constexpr (requires { typename Container<T>::element; }) {
            index(value.len());
            elements(value);
        } else if constexpr (requires { typename Container<T>::optional; }) {
            byte(value.is_some());
            if (value)
                write(*value);
        } else if constexpr (requires { typename T::Variants; })
            choice(value, typename T::Variants{});
        else
            Fields<T>::type::encode(*this, value);
    }

    template <class T> void elements(const Vec<T> &values) {
        for (const auto &value : values)
            write(value);
    }

    void header(const Script &script, Sizes sizes) {
        fixed(magic, 4);
        integer(version);
        integer(semantics);
        byte(unsigned(script.is_module()) | (unsigned(script.strict()) << 1) |
             (unsigned(script.has_top_level_await()) << 2));
        auto text = script.source().text().units();
        index(text.len());
        fixed(image_io::fingerprint(text), 8);
        index(sizes.expressions);
        index(sizes.patterns);
        index(sizes.statements);
        index(sizes.scopes);
        index(sizes.functions);
        index(sizes.classes);
        index(sizes.requests);
    }
};

class Reader : public image_io::Reader {
    Vec<JsString> strings_;
    usize length_{};
    // Bound allocation before reserving any decoded table, including nested vectors.
    usize budget_{512 * 1024 * 1024};

    auto atom() -> JsString {
        auto id = index();
        if (id > strings_.len()) {
            valid_ = false;
            return {};
        }
        if (id != usize())
            return strings_[id - usize(1)];
        auto n = count(1);
        if (!allow<u16>(n) || !allow<JsString>(usize(1)))
            return {};
        auto text = Vec<u16>::with_capacity(n);
        for (usize i{}; i < n; ++i) {
            auto unit = integer();
            if (!valid_ || unit > 65535) {
                valid_ = false;
                return {};
            }
            text.push(u16(static_cast<rstd::uint16_t>(unit)));
        }
        auto result = JsString::from_units(rstd::move(text));
        strings_.push(JsString(result));
        return result;
    }

    auto pattern() -> Rc<regexp::Program> {
        auto source = atom();
        auto flags = regexp::parse_flags(atom());
        if (valid_ && flags) {
            auto program = regexp::parse_pattern(source, *flags);
            if (program)
                return rstd::rc::make_rc<regexp::Program>(program.unwrap());
        }
        valid_ = false;
        return {};
    }

    template <class T, class Case> static auto variant(Reader &reader) -> T {
        if constexpr (rstd::mtp::same_as<typename Case::payload_type, void>)
            return Case::make();
        else
            return Case::make(reader.read<typename Case::payload_type>());
    }
    template <class T, class... Case> auto choice(rstd::VariantList<Case...>) -> T {
        static constexpr T (*table[])(Reader &) = {&variant<T, Case>...};
        auto tag = byte();
        if (tag >= sizeof...(Case)) {
            valid_ = false;
            tag = 0;
        }
        return table[tag](*this);
    }
    template <class T> auto allow(usize n) -> bool {
        if (!valid_ || n > budget_ / usize(sizeof(T))) {
            valid_ = false;
            return false;
        }
        budget_ -= n * usize(sizeof(T));
        return true;
    }

  public:
    Sizes sizes{};
    bool strict{}, top_level_await{};
    using image_io::Reader::Reader;

    auto header(const Source &source, bool module) -> bool {
        auto text = source.text().units();
        length_ = text.len();
        if (fixed(4) != magic || integer() != version || integer() != semantics)
            return false;
        auto flags = byte();
        strict = (flags & 2) != 0;
        top_level_await = (flags & 4) != 0;
        if (flags > 7 || (flags & 1) != unsigned(module) || (module && !strict) ||
            (!module && top_level_await) || index() != length_ ||
            fixed(8) != image_io::fingerprint(text))
            return false;
        sizes = {count(1), count(1), count(1), count(1), count(1), count(1), count(1)};
        return valid_ && sizes.scopes != usize();
    }

    template <class T> auto elements(usize size) -> Vec<T> {
        if (size > remaining())
            valid_ = false;
        if (!allow<T>(size))
            return {};
        auto items = Vec<T>::with_capacity(size);
        for (usize i{}; valid_ && i < size; ++i)
            items.push(read<T>());
        return items;
    }

    template <class T> auto read() -> T {
        if constexpr (rstd::mtp::same_as<T, bool>)
            return boolean();
        else if constexpr (rstd::mtp::same_as<T, usize>) {
            auto value = integer();
            return value == u32::MAX.to_primitive() ? usize::MAX : usize(value);
        } else if constexpr (rstd::mtp::same_as<T, Span>) {
            auto begin = index();
            auto width = index();
            if (begin > length_ || width > length_ - begin) {
                valid_ = false;
                return {};
            }
            return Span{begin, begin + width};
        } else if constexpr (rstd::mtp::same_as<T, JsString>)
            return atom();
        else if constexpr (rstd::mtp::same_as<T, Value>)
            return constant([this] { return atom(); });
        else if constexpr (rstd::mtp::same_as<T, Rc<regexp::Program>>)
            return pattern();
        else if constexpr (requires(T item) { sizes.limit(item); }) {
            T id{index()};
            if (id.index >= sizes.limit(id))
                valid_ = false;
            return id;
        } else if constexpr (requires(T item) { last(item); }) {
            auto tag = byte();
            if (tag > static_cast<unsigned>(last(T{}))) {
                valid_ = false;
                return T{};
            }
            return static_cast<T>(tag);
        } else if constexpr (requires { typename Container<T>::element; })
            return elements<typename Container<T>::element>(count(1));
        else if constexpr (requires { typename Container<T>::optional; }) {
            if (!boolean())
                return {};
            return Some(read<typename Container<T>::optional>());
        } else if constexpr (requires { typename T::Variants; })
            return choice<T>(typename T::Variants{});
        else
            return Fields<T>::type::template decode<T>(*this);
    }
};

auto invalid(const Source &source, ref<str> message) -> Diagnostic {
    Diagnostic error{DiagnosticKind::HostError, {}, message};
    error.set_source(source);
    return error;
}
} // namespace vecjs::script_image

namespace vecjs {
class ScriptImage {
    static auto valid(const Script::Storage &data) -> bool {
        if (data.scopes.is_empty() || data.scopes[usize()].parent ||
            !data.scopes[usize()].var_scope)
            return false;
        for (usize i(1); i < data.scopes.len(); ++i) {
            const auto &parent = data.scopes[i].parent;
            if (!parent || parent->index >= i)
                return false;
        }
        for (const auto &entry : data.import_entries)
            if (entry.request >= data.module_requests.len())
                return false;
        for (const auto &entry : data.export_entries) {
            const bool indirect = entry.kind == ExportKind::Indirect ||
                                  entry.kind == ExportKind::Star ||
                                  entry.kind == ExportKind::Namespace;
            if (indirect != entry.request.is_some() ||
                (entry.kind == ExportKind::DefaultExpression) != entry.expression.is_some() ||
                (entry.request && *entry.request >= data.module_requests.len()))
                return false;
        }
        for (const auto &fn : data.functions) {
            if (fn.body_expression_end > data.expressions.len() ||
                (fn.body_expression_begin != usize::MAX &&
                 fn.body_expression_begin > fn.body_expression_end))
                return false;
            for (const auto &site : fn.tail_calls) {
                const auto &expr = data.expressions[site.expression.index].data;
                if (!site.chain_link) {
                    if (!expr.is_Call() && !expr.is_TaggedTemplate())
                        return false;
                    continue;
                }
                if (!expr.is_OptionalChain())
                    return false;
                const auto &links = expr.as_OptionalChain().links;
                if (*site.chain_link >= links.len() || !links[*site.chain_link].data.is_Call())
                    return false;
            }
        }
        return true;
    }

  public:
    static auto encode(const Script &script) -> Result<Vec<u8>, Diagnostic> {
        const auto &data = *script.data_.get();
        script_image::Writer writer;
        writer.header(script, {data.expressions.len(), data.patterns.len(), data.statements.len(),
                               data.scopes.len(), data.functions.len(), data.classes.len(),
                               data.module_requests.len()});
        writer.elements(data.expressions);
        writer.elements(data.patterns);
        writer.elements(data.statements);
        writer.write(data.body);
        writer.write(data.block_function_vars);
        writer.elements(data.scopes);
        writer.elements(data.functions);
        writer.elements(data.classes);
        writer.write(data.first_dynamic_import);
        writer.elements(data.module_requests);
        writer.write(data.import_entries);
        writer.write(data.export_entries);
        if (!writer.valid)
            return Err(script_image::invalid(data.source, "script cannot be serialized"_str));
        writer.fixed(image_io::fingerprint(writer.bytes.as_slice()), 8);
        return Ok(rstd::move(writer.bytes));
    }
    static auto decode(const Source &source, slice<u8> bytes, bool module)
        -> Result<Script, Diagnostic> {
        auto payload = image_io::checked_payload(bytes);
        if (!payload)
            return Err(script_image::invalid(source, "script image checksum mismatch"_str));
        script_image::Reader reader(*payload);
        if (!reader.header(source, module))
            return Err(script_image::invalid(source, "incompatible script image"_str));
        Script script(source.clone());
        auto &data = *script.data_.get();
        data.strict = reader.strict;
        data.module = module;
        data.top_level_await = reader.top_level_await;
        data.expressions = reader.elements<Expression>(reader.sizes.expressions);
        data.patterns = reader.elements<Pattern>(reader.sizes.patterns);
        data.statements = reader.elements<Statement>(reader.sizes.statements);
        data.body = reader.read<Vec<StatementId>>();
        data.block_function_vars = reader.read<Vec<JsString>>();
        data.scopes = reader.elements<ScopeInfo>(reader.sizes.scopes);
        data.functions = reader.elements<FunctionInfo>(reader.sizes.functions);
        data.classes = reader.elements<ClassInfo>(reader.sizes.classes);
        data.first_dynamic_import = reader.read<Option<Span>>();
        data.module_requests = reader.elements<ModuleRequest>(reader.sizes.requests);
        data.import_entries = reader.read<Vec<ImportEntry>>();
        data.export_entries = reader.read<Vec<ExportEntry>>();
        if (!reader.done() || !valid(data))
            return Err(script_image::invalid(source, "invalid script image"_str));
        return Ok(rstd::move(script));
    }
};

auto serialize_script(const Script &script) -> Result<Vec<u8>, Diagnostic> {
    return ScriptImage::encode(script);
}
auto restore_trusted_script(const Source &source, slice<u8> bytes, bool module)
    -> Result<Script, Diagnostic> {
    return ScriptImage::decode(source, bytes, module);
}
} // namespace vecjs
