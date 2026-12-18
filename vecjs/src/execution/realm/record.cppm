module;
#include <rstd/macro.hpp>

export module vecjs:execution.realm.record;
export import :execution.environment.global;
export import :execution.realm.id;
import :builtins.dispatch;
import :builtins.regexp;
import :builtins.array.typed;
import :core.value.number;
import :execution.bytecode.code;
import rstd;
using namespace rstd::prelude;
using namespace rstd::literals;

export namespace vecjs {
class RealmRecord {
  public:
    class BytecodeLinks {
        const rstd::uint64_t identity_;
        Vec<GlobalEnvironment::IndexedBinding> bindings_;
        Vec<Heap::NamedPropertyLink> fields_;

      public:
        explicit BytecodeLinks(const bytecode::Code &code) : identity_(code.identity()) {
            bindings_.reserve(code.binding_names().len());
            while (bindings_.len() < code.binding_names().len())
                bindings_.emplace_back();
            fields_.reserve(code.named_property_count());
            while (fields_.len() < code.named_property_count())
                fields_.emplace_back(code.named_property(fields_.len()).key);
        }
        auto identity() const -> rstd::uint64_t { return identity_; }
        inline auto binding(usize index) -> GlobalEnvironment::IndexedBinding & {
            return bindings_[index];
        }
        inline auto field(usize index) -> Heap::NamedPropertyLink & { return fields_[index]; }
    };

  private:
    static constexpr rstd::size_t bytecode_link_count = 64;
    rstd::rc::Rc<BytecodeLinks> bytecode_links_[bytecode_link_count];
    Heap &heap_;
    usize slot_;
    bool initialized_{};
    Root object_prototype_;
    Root function_prototype_;
    Root throw_type_error_;
    Root legacy_caller_;
    Root legacy_arguments_;
    Option<Root> abstract_module_source_;
    Option<Root> module_source_prototype_;
    Root array_prototype_;
    Root array_constructor_;
    Root array_buffer_prototype_;
    Root array_buffer_constructor_;
    Root shared_array_buffer_prototype_;
    Root shared_array_buffer_constructor_;
    Root data_view_prototype_;
    Root typed_array_prototype_;
    Vec<Root> typed_array_prototypes_;
    Vec<Root> typed_array_constructors_;
    Root boolean_prototype_;
    Root number_prototype_;
    Root bigint_prototype_;
    Root date_prototype_;
    Root duration_prototype_;
    Root plain_time_prototype_;
    Root zoned_date_time_prototype_;
    Root plain_year_month_prototype_;
    Root plain_month_day_prototype_;
    Root plain_date_time_prototype_;
    Root plain_date_prototype_;
    Root instant_prototype_;
    Root string_prototype_;
    Root symbol_prototype_;
    // The corresponding roots keep these intrinsic objects alive for the realm's lifetime.
    ObjectId boolean_prototype_id_{id(boolean_prototype_)};
    ObjectId number_prototype_id_{id(number_prototype_)};
    ObjectId bigint_prototype_id_{id(bigint_prototype_)};
    ObjectId string_prototype_id_{id(string_prototype_)};
    ObjectId symbol_prototype_id_{id(symbol_prototype_)};
    Root iterator_prototype_;
    Root generator_function_prototype_;
    Root async_function_prototype_;
    Root generator_prototype_;
    Root async_iterator_prototype_;
    Root async_from_sync_prototype_;
    Root async_generator_function_prototype_;
    Root async_generator_prototype_;
    Root promise_constructor_;
    Root promise_prototype_;
    Root map_prototype_;
    Root map_iterator_prototype_;
    Root set_prototype_;
    Root set_iterator_prototype_;
    Root weak_map_prototype_;
    Root weak_set_prototype_;
    Root weak_ref_prototype_;
    Root finalization_prototype_;
    Root regexp_prototype_;
    Root regexp_constructor_;
    builtins::regexp::LegacyStatics regexp_statics_;
    Root array_iterator_prototype_;
    Root string_iterator_prototype_;
    Root regexp_string_iterator_prototype_;
    Root iterator_wrapper_prototype_;
    Root iterator_helper_prototype_;
    Root array_values_;
    Root iterator_constructor_;
    Root global_;
    GlobalEnvironment environment_;
    Root eval_;
    Root error_prototype_;
    Root reference_error_prototype_;
    Root type_error_prototype_;
    Root syntax_error_prototype_;
    Root range_error_prototype_;
    Root eval_error_prototype_;
    Root uri_error_prototype_;
    Root aggregate_error_prototype_;
    Root suppressed_error_prototype_;
    Root number_format_prototype_;
    Root disposable_prototype_;
    Root async_disposable_prototype_;
    JsSymbol intl_fallback_{
        JsSymbol::create(Some(JsString::from_utf8("IntlLegacyConstructedSymbol"_str)))};
    Root collator_prototype_;
    Root date_time_format_prototype_;
    Root shadow_realm_prototype_;
    Root locale_prototype_;
    Root plural_rules_prototype_;
    Root display_names_prototype_;
    Root duration_format_prototype_;
    Root segmenter_prototype_;
    Root segments_prototype_;
    Root segment_iterator_prototype_;
    Root list_format_prototype_;
    Root relative_time_format_prototype_;
    struct TemplateObject {
        Script script;
        ExpressionId site;
        Root value;
    };
    Vec<TemplateObject> template_objects_;
    static auto id(const Root &root) -> ObjectId { return root.value().as_Object().id; }
    static auto string(ref<str> text) -> JsString { return JsString::from_utf8(text); }

  public:
    auto object_prototype() const -> const Root & { return object_prototype_; }
    auto function_prototype() const -> const Root & { return function_prototype_; }
    auto legacy_caller() const -> const Root & { return legacy_caller_; }
    auto legacy_arguments() const -> const Root & { return legacy_arguments_; }
    auto throw_type_error() const -> const Root & { return throw_type_error_; }
    auto array_prototype() const -> const Root & { return array_prototype_; }
    auto array_constructor() const -> const Root & { return array_constructor_; }
    auto array_buffer_prototype() const -> const Root & { return array_buffer_prototype_; }
    auto array_buffer_constructor() const -> const Root & { return array_buffer_constructor_; }
    auto shared_array_buffer_prototype() const -> const Root & {
        return shared_array_buffer_prototype_;
    }
    auto shared_array_buffer_constructor() const -> const Root & {
        return shared_array_buffer_constructor_;
    }
    auto data_view_prototype() const -> const Root & { return data_view_prototype_; }
    auto typed_array_prototype() const -> const Root & { return typed_array_prototype_; }
    auto typed_array_prototypes() const -> const Vec<Root> & { return typed_array_prototypes_; }
    auto typed_array_constructors() const -> const Vec<Root> & { return typed_array_constructors_; }
    auto boolean_prototype() const -> const Root & { return boolean_prototype_; }
    auto number_prototype() const -> const Root & { return number_prototype_; }
    auto bigint_prototype() const -> const Root & { return bigint_prototype_; }
    auto date_prototype() const -> const Root & { return date_prototype_; }
    auto string_prototype() const -> const Root & { return string_prototype_; }
    auto symbol_prototype() const -> const Root & { return symbol_prototype_; }
    auto primitive_prototype(Value::Tag tag) const -> ObjectId {
        switch (tag) {
        case Value::Tag::Boolean:
            return boolean_prototype_id_;
        case Value::Tag::Number:
            return number_prototype_id_;
        case Value::Tag::BigInt:
            return bigint_prototype_id_;
        case Value::Tag::String:
            return string_prototype_id_;
        case Value::Tag::Symbol:
            return symbol_prototype_id_;
        default:
            rstd::unreachable();
        }
    }
    auto iterator_prototype() const -> const Root & { return iterator_prototype_; }
    auto generator_function_prototype() const -> const Root & {
        return generator_function_prototype_;
    }
    auto async_function_prototype() const -> const Root & { return async_function_prototype_; }
    auto generator_prototype() const -> const Root & { return generator_prototype_; }
    auto async_iterator_prototype() const -> const Root & { return async_iterator_prototype_; }
    auto async_from_sync_prototype() const -> const Root & { return async_from_sync_prototype_; }
    auto async_generator_function_prototype() const -> const Root & {
        return async_generator_function_prototype_;
    }
    auto async_generator_prototype() const -> const Root & { return async_generator_prototype_; }
    auto promise_constructor() const -> const Root & { return promise_constructor_; }
    auto promise_prototype() const -> const Root & { return promise_prototype_; }
    auto map_prototype() const -> const Root & { return map_prototype_; }
    auto map_iterator_prototype() const -> const Root & { return map_iterator_prototype_; }
    auto set_prototype() const -> const Root & { return set_prototype_; }
    auto set_iterator_prototype() const -> const Root & { return set_iterator_prototype_; }
    auto weak_map_prototype() const -> const Root & { return weak_map_prototype_; }
    auto weak_set_prototype() const -> const Root & { return weak_set_prototype_; }
    auto weak_ref_prototype() const -> const Root & { return weak_ref_prototype_; }
    auto finalization_prototype() const -> const Root & { return finalization_prototype_; }
    auto regexp_prototype() const -> const Root & { return regexp_prototype_; }
    auto regexp_statics() -> builtins::regexp::LegacyStatics & { return regexp_statics_; }
    auto regexp_constructor() const -> const Root & { return regexp_constructor_; }
    auto array_iterator_prototype() const -> const Root & { return array_iterator_prototype_; }
    auto string_iterator_prototype() const -> const Root & { return string_iterator_prototype_; }
    auto regexp_string_iterator_prototype() const -> const Root & {
        return regexp_string_iterator_prototype_;
    }
    auto iterator_wrapper_prototype() const -> const Root & { return iterator_wrapper_prototype_; }
    auto iterator_helper_prototype() const -> const Root & { return iterator_helper_prototype_; }
    auto array_values() const -> const Root & { return array_values_; }
    auto iterator_constructor() const -> const Root & { return iterator_constructor_; }
    auto global() const -> const Root & { return global_; }
    auto environment() -> GlobalEnvironment & { return environment_; }
    auto bytecode_links(const bytecode::Code &code) -> rstd::rc::Rc<BytecodeLinks> {
        // Active frames retain their links if reentrant execution replaces the entry.
        auto &entry = bytecode_links_[code.identity() % bytecode_link_count];
        if (!entry || entry->identity() != code.identity())
            entry = rstd::rc::make_rc<BytecodeLinks>(code);
        return entry;
    }
    auto environment() const -> const GlobalEnvironment & { return environment_; }
    auto eval() const -> const Root & { return eval_; }
    auto error_prototype() const -> const Root & { return error_prototype_; }
    auto reference_error_prototype() const -> const Root & { return reference_error_prototype_; }
    auto type_error_prototype() const -> const Root & { return type_error_prototype_; }
    auto syntax_error_prototype() const -> const Root & { return syntax_error_prototype_; }
    auto range_error_prototype() const -> const Root & { return range_error_prototype_; }
    auto eval_error_prototype() const -> const Root & { return eval_error_prototype_; }
    auto uri_error_prototype() const -> const Root & { return uri_error_prototype_; }
    auto aggregate_error_prototype() const -> const Root & { return aggregate_error_prototype_; }
    auto template_object(const Script &script, ExpressionId site) const -> Option<Root> {
        for (const auto &entry : template_objects_)
            if (entry.site.index == site.index && entry.script.same_identity(script))
                return Some(Root(entry.value));
        return None<Root>();
    }
    void cache_template(const Script &script, ExpressionId site, const Root &value) {
        if (template_object(script, site).is_none())
            template_objects_.push(TemplateObject{script, site, value});
    }
    auto prototype(builtins::PrototypeIntrinsic intrinsic) const -> ObjectId {
        switch (intrinsic) {
        case builtins::PrototypeIntrinsic::Object:
            return id(object_prototype_);
        case builtins::PrototypeIntrinsic::Function:
            return id(function_prototype_);
        case builtins::PrototypeIntrinsic::GeneratorFunction:
            return id(generator_function_prototype_);
        case builtins::PrototypeIntrinsic::AsyncFunction:
            return id(async_function_prototype_);
        case builtins::PrototypeIntrinsic::AsyncGeneratorFunction:
            return id(async_generator_function_prototype_);
        case builtins::PrototypeIntrinsic::Array:
            return id(array_prototype_);
        case builtins::PrototypeIntrinsic::ArrayBuffer:
            return id(array_buffer_prototype_);
        case builtins::PrototypeIntrinsic::SharedArrayBuffer:
            return id(shared_array_buffer_prototype_);
        case builtins::PrototypeIntrinsic::DataView:
            return id(data_view_prototype_);
        case builtins::PrototypeIntrinsic::Boolean:
            return id(boolean_prototype_);
        case builtins::PrototypeIntrinsic::Number:
            return id(number_prototype_);
        case builtins::PrototypeIntrinsic::TemporalDuration:
            return id(duration_prototype_);
        case builtins::PrototypeIntrinsic::TemporalPlainTime:
            return id(plain_time_prototype_);
        case builtins::PrototypeIntrinsic::TemporalZonedDateTime:
            return id(zoned_date_time_prototype_);
        case builtins::PrototypeIntrinsic::TemporalPlainYearMonth:
            return id(plain_year_month_prototype_);
        case builtins::PrototypeIntrinsic::TemporalPlainMonthDay:
            return id(plain_month_day_prototype_);
        case builtins::PrototypeIntrinsic::TemporalPlainDateTime:
            return id(plain_date_time_prototype_);
        case builtins::PrototypeIntrinsic::TemporalPlainDate:
            return id(plain_date_prototype_);
        case builtins::PrototypeIntrinsic::TemporalInstant:
            return id(instant_prototype_);
        case builtins::PrototypeIntrinsic::Date:
            return id(date_prototype_);
        case builtins::PrototypeIntrinsic::String:
            return id(string_prototype_);
        case builtins::PrototypeIntrinsic::Iterator:
            return id(iterator_prototype_);
        case builtins::PrototypeIntrinsic::Promise:
            return id(promise_prototype_);
        case builtins::PrototypeIntrinsic::Map:
            return id(map_prototype_);
        case builtins::PrototypeIntrinsic::Set:
            return id(set_prototype_);
        case builtins::PrototypeIntrinsic::WeakMap:
            return id(weak_map_prototype_);
        case builtins::PrototypeIntrinsic::WeakSet:
            return id(weak_set_prototype_);
        case builtins::PrototypeIntrinsic::WeakRef:
            return id(weak_ref_prototype_);
        case builtins::PrototypeIntrinsic::FinalizationRegistry:
            return id(finalization_prototype_);
        case builtins::PrototypeIntrinsic::RegExp:
            return id(regexp_prototype_);
        case builtins::PrototypeIntrinsic::Error:
            return id(error_prototype_);
        case builtins::PrototypeIntrinsic::EvalError:
            return id(eval_error_prototype_);
        case builtins::PrototypeIntrinsic::RangeError:
            return id(range_error_prototype_);
        case builtins::PrototypeIntrinsic::ReferenceError:
            return id(reference_error_prototype_);
        case builtins::PrototypeIntrinsic::SyntaxError:
            return id(syntax_error_prototype_);
        case builtins::PrototypeIntrinsic::TypeError:
            return id(type_error_prototype_);
        case builtins::PrototypeIntrinsic::URIError:
            return id(uri_error_prototype_);
        case builtins::PrototypeIntrinsic::AggregateError:
            return id(aggregate_error_prototype_);
        case builtins::PrototypeIntrinsic::SuppressedError:
            return id(suppressed_error_prototype_);
        case builtins::PrototypeIntrinsic::IntlNumberFormat:
            return id(number_format_prototype_);
        case builtins::PrototypeIntrinsic::DisposableStack:
            return id(disposable_prototype_);
        case builtins::PrototypeIntrinsic::IntlCollator:
            return id(collator_prototype_);
        case builtins::PrototypeIntrinsic::IntlDateTimeFormat:
            return id(date_time_format_prototype_);
        case builtins::PrototypeIntrinsic::ShadowRealm:
            return id(shadow_realm_prototype_);
        case builtins::PrototypeIntrinsic::IntlLocale:
            return id(locale_prototype_);
        case builtins::PrototypeIntrinsic::IntlPluralRules:
            return id(plural_rules_prototype_);
        case builtins::PrototypeIntrinsic::IntlDisplayNames:
            return id(display_names_prototype_);
        case builtins::PrototypeIntrinsic::IntlDurationFormat:
            return id(duration_format_prototype_);
        case builtins::PrototypeIntrinsic::IntlSegmenter:
            return id(segmenter_prototype_);
        case builtins::PrototypeIntrinsic::IntlListFormat:
            return id(list_format_prototype_);
        case builtins::PrototypeIntrinsic::IntlRelativeTimeFormat:
            return id(relative_time_format_prototype_);
        case builtins::PrototypeIntrinsic::AsyncDisposableStack:
            return id(async_disposable_prototype_);
        case builtins::PrototypeIntrinsic::Int8Array:
            return id(typed_array_prototypes_[usize(0)]);
        case builtins::PrototypeIntrinsic::Uint8Array:
            return id(typed_array_prototypes_[usize(1)]);
        case builtins::PrototypeIntrinsic::Uint8ClampedArray:
            return id(typed_array_prototypes_[usize(2)]);
        case builtins::PrototypeIntrinsic::Int16Array:
            return id(typed_array_prototypes_[usize(3)]);
        case builtins::PrototypeIntrinsic::Uint16Array:
            return id(typed_array_prototypes_[usize(4)]);
        case builtins::PrototypeIntrinsic::Int32Array:
            return id(typed_array_prototypes_[usize(5)]);
        case builtins::PrototypeIntrinsic::Uint32Array:
            return id(typed_array_prototypes_[usize(6)]);
        case builtins::PrototypeIntrinsic::Float16Array:
            return id(typed_array_prototypes_[usize(7)]);
        case builtins::PrototypeIntrinsic::Float32Array:
            return id(typed_array_prototypes_[usize(8)]);
        case builtins::PrototypeIntrinsic::Float64Array:
            return id(typed_array_prototypes_[usize(9)]);
        case builtins::PrototypeIntrinsic::BigInt64Array:
            return id(typed_array_prototypes_[usize(10)]);
        case builtins::PrototypeIntrinsic::BigUint64Array:
            return id(typed_array_prototypes_[usize(11)]);
        }
        rstd::panic("invalid prototype intrinsic");
    }
    auto intrinsics() const -> builtins::Intrinsics {
        return {id(object_prototype_),
                id(function_prototype_),
                id(array_prototype_),
                id(array_buffer_prototype_),
                id(array_buffer_constructor_),
                id(shared_array_buffer_prototype_),
                id(shared_array_buffer_constructor_),
                id(data_view_prototype_),
                id(typed_array_prototype_),
                {id(typed_array_prototypes_[usize(0)]), id(typed_array_prototypes_[usize(1)]),
                 id(typed_array_prototypes_[usize(2)]), id(typed_array_prototypes_[usize(3)]),
                 id(typed_array_prototypes_[usize(4)]), id(typed_array_prototypes_[usize(5)]),
                 id(typed_array_prototypes_[usize(6)]), id(typed_array_prototypes_[usize(7)]),
                 id(typed_array_prototypes_[usize(8)]), id(typed_array_prototypes_[usize(9)]),
                 id(typed_array_prototypes_[usize(10)]), id(typed_array_prototypes_[usize(11)])},
                {id(typed_array_constructors_[usize(0)]), id(typed_array_constructors_[usize(1)]),
                 id(typed_array_constructors_[usize(2)]), id(typed_array_constructors_[usize(3)]),
                 id(typed_array_constructors_[usize(4)]), id(typed_array_constructors_[usize(5)]),
                 id(typed_array_constructors_[usize(6)]), id(typed_array_constructors_[usize(7)]),
                 id(typed_array_constructors_[usize(8)]), id(typed_array_constructors_[usize(9)]),
                 id(typed_array_constructors_[usize(10)]),
                 id(typed_array_constructors_[usize(11)])},
                id(boolean_prototype_),
                id(number_prototype_),
                id(bigint_prototype_),
                id(date_prototype_),
                id(duration_prototype_),
                id(plain_time_prototype_),
                id(zoned_date_time_prototype_),
                id(plain_year_month_prototype_),
                id(plain_month_day_prototype_),
                id(plain_date_time_prototype_),
                id(plain_date_prototype_),
                id(instant_prototype_),
                id(string_prototype_),
                id(symbol_prototype_),
                id(iterator_prototype_),
                id(array_iterator_prototype_),
                id(string_iterator_prototype_),
                id(regexp_string_iterator_prototype_),
                id(iterator_wrapper_prototype_),
                id(iterator_helper_prototype_),
                id(array_values_),
                id(iterator_constructor_),
                id(promise_constructor_),
                id(promise_prototype_),
                {id(error_prototype_), id(eval_error_prototype_), id(range_error_prototype_),
                 id(reference_error_prototype_), id(syntax_error_prototype_),
                 id(type_error_prototype_), id(uri_error_prototype_),
                 id(aggregate_error_prototype_), id(suppressed_error_prototype_)},
                id(async_from_sync_prototype_),
                id(map_prototype_),
                id(map_iterator_prototype_),
                id(set_prototype_),
                id(set_iterator_prototype_),
                id(weak_map_prototype_),
                id(weak_set_prototype_),
                id(weak_ref_prototype_),
                id(finalization_prototype_),
                id(regexp_prototype_),
                id(regexp_constructor_),
                id(array_constructor_),
                id(number_format_prototype_),
                id(disposable_prototype_),
                id(async_disposable_prototype_),
                id(async_iterator_prototype_),
                intl_fallback_,
                id(collator_prototype_),
                id(date_time_format_prototype_),
                id(shadow_realm_prototype_),
                id(locale_prototype_),
                id(plural_rules_prototype_),
                id(display_names_prototype_),
                id(duration_format_prototype_),
                id(segmenter_prototype_),
                id(segments_prototype_),
                id(segment_iterator_prototype_),
                id(list_format_prototype_),
                id(relative_time_format_prototype_)};
    }
    auto make_builtin(NativeFunction function, ref<str> name, unsigned length,
                      NativeClosure closure = NativeClosure::Empty()) -> Root {
        auto root = heap_
                        .make_callable(Callable::Native(function, string(name), rstd::move(closure),
                                                        Some(identity()),
                                                        builtins::numeric_builtin(function)),
                                       Some(id(function_prototype_)))
                        .unwrap();
        (void)heap_
            .define_data_property(id(root),
                                  {string("length"_str), Value::Number(length), false, false, true})
            .unwrap();
        (void)heap_
            .define_data_property(
                id(root), {string("name"_str), Value::String(string(name)), false, false, true})
            .unwrap();
        return root;
    }
    auto abstract_module_source() -> Value {
        if (!abstract_module_source_) {
            auto ctor =
                make_builtin(NativeFunction::AbstractModuleSource, "AbstractModuleSource"_str, 0);
            auto prototype = heap_.make_object(Some(id(object_prototype_))).unwrap();
            auto getter =
                make_builtin(NativeFunction::ModuleSourceTag, "get [Symbol.toStringTag]"_str, 0);
            (void)heap_
                .define_data_property(
                    id(ctor), {string("prototype"_str), prototype.value(), false, false, false})
                .unwrap();
            (void)heap_
                .define_data_property(id(prototype),
                                      {string("constructor"_str), ctor.value(), true, false, true})
                .unwrap();
            (void)heap_
                .define_accessor_property(id(prototype),
                                          {JsSymbol::well_known(WellKnownSymbol::ToStringTag),
                                           getter.value(), Value{}, false, true})
                .unwrap();
            module_source_prototype_ = Some(heap_.make_object(Some(id(prototype))).unwrap());
            abstract_module_source_ = Some(rstd::move(ctor));
        }
        return abstract_module_source_->value();
    }
    auto make_module_source(JsString name) -> Result<Root, HeapError> {
        (void)abstract_module_source();
        return heap_.make_module_source(id(*module_source_prototype_), rstd::move(name));
    }
    template <class Context> void initialize(Context &context) {
        rstd_assert(context.intrinsics().object_prototype == id(object_prototype_));
        if (initialized_)
            return;
        heap_.make_prototype_immutable(id(object_prototype_)).unwrap();
        (void)heap_
            .define_data_property(
                id(generator_function_prototype_),
                {string("prototype"_str), generator_prototype_.value(), false, false, true})
            .unwrap();
        (void)heap_
            .define_data_property(id(generator_prototype_),
                                  {string("constructor"_str), generator_function_prototype_.value(),
                                   false, false, true})
            .unwrap();
        (void)heap_
            .define_data_property(id(generator_function_prototype_),
                                  {JsSymbol::well_known(WellKnownSymbol::ToStringTag),
                                   Value::String(string("GeneratorFunction"_str)), false, false,
                                   true})
            .unwrap();
        (void)heap_
            .define_data_property(id(generator_prototype_),
                                  {JsSymbol::well_known(WellKnownSymbol::ToStringTag),
                                   Value::String(string("Generator"_str)), false, false, true})
            .unwrap();
        auto generator_constructor =
            make_builtin(NativeFunction::GeneratorFunction, "GeneratorFunction"_str, 1);
        (void)heap_
            .define_data_property(id(generator_constructor),
                                  {string("prototype"_str), generator_function_prototype_.value(),
                                   false, false, false})
            .unwrap();
        (void)heap_
            .define_data_property(
                id(generator_function_prototype_),
                {string("constructor"_str), generator_constructor.value(), false, false, true})
            .unwrap();
        auto async_constructor =
            make_builtin(NativeFunction::AsyncFunction, "AsyncFunction"_str, 1);
        (void)heap_
            .define_data_property(
                id(async_constructor),
                {string("prototype"_str), async_function_prototype_.value(), false, false, false})
            .unwrap();
        (void)heap_
            .define_data_property(
                id(async_function_prototype_),
                {string("constructor"_str), async_constructor.value(), false, false, true})
            .unwrap();
        (void)heap_
            .define_data_property(id(async_function_prototype_),
                                  {context.symbols().well_known(WellKnownSymbol::ToStringTag),
                                   Value::String(string("AsyncFunction"_str)), false, false, true})
            .unwrap();
        auto async_generator_constructor =
            make_builtin(NativeFunction::AsyncGeneratorFunction, "AsyncGeneratorFunction"_str, 1);
        (void)heap_
            .define_data_property(id(async_generator_constructor),
                                  {string("prototype"_str),
                                   async_generator_function_prototype_.value(), false, false,
                                   false})
            .unwrap();
        (void)heap_
            .define_data_property(id(async_generator_function_prototype_),
                                  {string("constructor"_str), async_generator_constructor.value(),
                                   false, false, true})
            .unwrap();
        (void)heap_
            .define_data_property(
                id(async_generator_function_prototype_),
                {string("prototype"_str), async_generator_prototype_.value(), false, false, true})
            .unwrap();
        (void)heap_
            .define_data_property(id(async_generator_prototype_),
                                  {string("constructor"_str),
                                   async_generator_function_prototype_.value(), false, false, true})
            .unwrap();
        (void)heap_
            .define_data_property(id(async_generator_function_prototype_),
                                  {context.symbols().well_known(WellKnownSymbol::ToStringTag),
                                   Value::String(string("AsyncGeneratorFunction"_str)), false,
                                   false, true})
            .unwrap();
        (void)heap_
            .define_data_property(id(async_generator_prototype_),
                                  {context.symbols().well_known(WellKnownSymbol::ToStringTag),
                                   Value::String(string("AsyncGenerator"_str)), false, false, true})
            .unwrap();
        auto async_identity =
            make_builtin(NativeFunction::IteratorIdentity, "[Symbol.asyncIterator]"_str, 0);
        (void)heap_
            .define_data_property(id(async_iterator_prototype_),
                                  {context.symbols().well_known(WellKnownSymbol::AsyncIterator),
                                   async_identity.value(), true, false, true})
            .unwrap();
        const NativeFunction async_generator_methods[] = {NativeFunction::AsyncGeneratorNext,
                                                          NativeFunction::AsyncGeneratorReturn,
                                                          NativeFunction::AsyncGeneratorThrow};
        const NativeFunction generator_methods[] = {NativeFunction::GeneratorNext,
                                                    NativeFunction::GeneratorReturn,
                                                    NativeFunction::GeneratorThrow};
        const ref<str> generator_names[] = {"next"_str, "return"_str, "throw"_str};
        for (unsigned i = 0; i < 3; ++i) {
            auto async_method = make_builtin(async_generator_methods[i], generator_names[i], 1);
            (void)heap_
                .define_data_property(
                    id(async_generator_prototype_),
                    {string(generator_names[i]), async_method.value(), true, false, true})
                .unwrap();
            auto method = make_builtin(generator_methods[i], generator_names[i], 1);
            (void)heap_
                .define_data_property(id(generator_prototype_), {string(generator_names[i]),
                                                                 method.value(), true, false, true})
                .unwrap();
        }

        (void)heap_
            .define_data_property(id(function_prototype_),
                                  {string("length"_str), Value::Number(0), false, false, true})
            .unwrap();
        (void)heap_
            .define_data_property(
                id(function_prototype_),
                {string("name"_str), Value::String(JsString{}), false, false, true})
            .unwrap();
        (void)heap_
            .define_data_property(id(throw_type_error_),
                                  {string("length"_str), Value::Number(0), false, false, false})
            .unwrap();
        (void)heap_
            .define_data_property(
                id(throw_type_error_),
                {string("name"_str), Value::String(JsString{}), false, false, false})
            .unwrap();
        heap_.prevent_extensions(id(throw_type_error_)).unwrap();
        (void)heap_
            .define_accessor_property(id(function_prototype_),
                                      {string("caller"_str), throw_type_error_.value(),
                                       throw_type_error_.value(), false, true})
            .unwrap();
        (void)heap_
            .define_accessor_property(id(function_prototype_),
                                      {string("arguments"_str), throw_type_error_.value(),
                                       throw_type_error_.value(), false, true})
            .unwrap();
        auto call = make_builtin(NativeFunction::Call, "call"_str, 1);
        auto apply = make_builtin(NativeFunction::Apply, "apply"_str, 2);
        (void)heap_
            .define_data_property(id(function_prototype_),
                                  {string("call"_str), call.value(), true, false, true})
            .unwrap();
        (void)heap_
            .define_data_property(id(function_prototype_),
                                  {string("apply"_str), apply.value(), true, false, true})
            .unwrap();
        builtins::initialize(context, id(global_));
        builtins::async_iterator::initialize(context);
        auto function_constructor = heap_.get(id(global_), string("Function"_str)).unwrap();
        (void)heap_
            .set_prototype(id(async_generator_constructor),
                           Some(function_constructor.as_Object().id))
            .unwrap();
        (void)heap_
            .set_prototype(id(generator_constructor), Some(function_constructor.as_Object().id))
            .unwrap();
        (void)heap_.set_prototype(id(async_constructor), Some(function_constructor.as_Object().id))
            .unwrap();
        (void)heap_
            .define_data_property(id(global_),
                                  {string("eval"_str), eval_.value(), true, false, true})
            .unwrap();
        (void)heap_
            .define_data_property(id(global_),
                                  {string("globalThis"_str), global_.value(), true, false, true})
            .unwrap();
        (void)heap_
            .define_data_property(id(global_),
                                  {string("undefined"_str), Value{}, false, false, false})
            .unwrap();
        (void)heap_
            .define_data_property(
                id(global_), {string("NaN"_str), Value::Number(number::nan()), false, false, false})
            .unwrap();
        (void)heap_
            .define_data_property(
                id(global_),
                {string("Infinity"_str), Value::Number(number::infinity()), false, false, false})
            .unwrap();
        initialized_ = true;
    }
    RealmRecord(Heap &heap, usize slot)
        : heap_(heap), slot_(slot), object_prototype_(heap_.make_object().unwrap()),
          function_prototype_(
              heap_
                  .make_callable(Callable::Native(NativeFunction::Empty, JsString{},
                                                  NativeClosure::Empty(), Some(identity())),
                                 Some(id(object_prototype_)))
                  .unwrap()),
          throw_type_error_(
              heap_
                  .make_callable(Callable::Native(NativeFunction::ThrowTypeError, JsString{},
                                                  NativeClosure::Empty(), Some(identity())),
                                 Some(id(function_prototype_)))
                  .unwrap()),
          legacy_caller_(make_builtin(NativeFunction::LegacyCaller, "get caller"_str, 0)),
          legacy_arguments_(make_builtin(NativeFunction::LegacyArguments, "get arguments"_str, 0)),
          array_prototype_(heap_.make_array(0, Some(id(object_prototype_))).unwrap()),
          array_constructor_(make_builtin(NativeFunction::Array, "Array"_str, 1)),
          array_buffer_prototype_(heap_.make_object(Some(id(object_prototype_))).unwrap()),
          array_buffer_constructor_(
              make_builtin(NativeFunction::ArrayBuffer, "ArrayBuffer"_str, 1)),
          shared_array_buffer_prototype_(heap_.make_object(Some(id(object_prototype_))).unwrap()),
          shared_array_buffer_constructor_(
              make_builtin(NativeFunction::SharedArrayBuffer, "SharedArrayBuffer"_str, 1)),
          data_view_prototype_(heap_.make_object(Some(id(object_prototype_))).unwrap()),
          typed_array_prototype_(heap_.make_object(Some(id(object_prototype_))).unwrap()),
          boolean_prototype_(heap_.make_boolean(false, Some(id(object_prototype_))).unwrap()),
          number_prototype_(heap_.make_number(0, Some(id(object_prototype_))).unwrap()),
          bigint_prototype_(heap_.make_object(Some(id(object_prototype_))).unwrap()),
          date_prototype_(heap_.make_object(Some(id(object_prototype_))).unwrap()),
          duration_prototype_(heap_.make_object(Some(id(object_prototype_))).unwrap()),
          plain_time_prototype_(heap_.make_object(Some(id(object_prototype_))).unwrap()),
          zoned_date_time_prototype_(heap_.make_object(Some(id(object_prototype_))).unwrap()),
          plain_year_month_prototype_(heap_.make_object(Some(id(object_prototype_))).unwrap()),
          plain_month_day_prototype_(heap_.make_object(Some(id(object_prototype_))).unwrap()),
          plain_date_time_prototype_(heap_.make_object(Some(id(object_prototype_))).unwrap()),
          plain_date_prototype_(heap_.make_object(Some(id(object_prototype_))).unwrap()),
          instant_prototype_(heap_.make_object(Some(id(object_prototype_))).unwrap()),
          string_prototype_(heap_.make_string(JsString{}, Some(id(object_prototype_))).unwrap()),
          symbol_prototype_(heap_.make_object(Some(id(object_prototype_))).unwrap()),
          iterator_prototype_(heap_.make_object(Some(id(object_prototype_))).unwrap()),
          generator_function_prototype_(heap_.make_object(Some(id(function_prototype_))).unwrap()),
          async_function_prototype_(heap_.make_object(Some(id(function_prototype_))).unwrap()),
          generator_prototype_(heap_.make_object(Some(id(iterator_prototype_))).unwrap()),
          async_iterator_prototype_(heap_.make_object(Some(id(object_prototype_))).unwrap()),
          async_from_sync_prototype_(
              heap_.make_object(Some(id(async_iterator_prototype_))).unwrap()),
          async_generator_function_prototype_(
              heap_.make_object(Some(id(function_prototype_))).unwrap()),
          async_generator_prototype_(
              heap_.make_object(Some(id(async_iterator_prototype_))).unwrap()),
          promise_constructor_(make_builtin(NativeFunction::Promise, "Promise"_str, 1)),
          promise_prototype_(heap_.make_object(Some(id(object_prototype_))).unwrap()),
          map_prototype_(heap_.make_object(Some(id(object_prototype_))).unwrap()),
          map_iterator_prototype_(heap_.make_object(Some(id(iterator_prototype_))).unwrap()),
          set_prototype_(heap_.make_object(Some(id(object_prototype_))).unwrap()),
          set_iterator_prototype_(heap_.make_object(Some(id(iterator_prototype_))).unwrap()),
          weak_map_prototype_(heap_.make_object(Some(id(object_prototype_))).unwrap()),
          weak_set_prototype_(heap_.make_object(Some(id(object_prototype_))).unwrap()),
          weak_ref_prototype_(heap_.make_object(Some(id(object_prototype_))).unwrap()),
          finalization_prototype_(heap_.make_object(Some(id(object_prototype_))).unwrap()),
          regexp_prototype_(heap_.make_object(Some(id(object_prototype_))).unwrap()),
          regexp_constructor_(make_builtin(NativeFunction::RegExp, "RegExp"_str, 2)),
          array_iterator_prototype_(heap_.make_object(Some(id(iterator_prototype_))).unwrap()),
          string_iterator_prototype_(heap_.make_object(Some(id(iterator_prototype_))).unwrap()),
          regexp_string_iterator_prototype_(
              heap_.make_object(Some(id(iterator_prototype_))).unwrap()),
          iterator_wrapper_prototype_(heap_.make_object(Some(id(iterator_prototype_))).unwrap()),
          iterator_helper_prototype_(heap_.make_object(Some(id(iterator_prototype_))).unwrap()),
          array_values_(make_builtin(NativeFunction::ArrayValues, "values"_str, 0)),
          iterator_constructor_(make_builtin(NativeFunction::Iterator, "Iterator"_str, 0)),
          global_(heap_.make_object(Some(id(object_prototype_))).unwrap()),
          environment_(heap_, id(global_)),
          eval_(make_builtin(NativeFunction::Eval, "eval"_str, 1)),
          error_prototype_(heap_.make_object(Some(id(object_prototype_))).unwrap()),
          reference_error_prototype_(heap_.make_object(Some(id(error_prototype_))).unwrap()),
          type_error_prototype_(heap_.make_object(Some(id(error_prototype_))).unwrap()),
          syntax_error_prototype_(heap_.make_object(Some(id(error_prototype_))).unwrap()),
          range_error_prototype_(heap_.make_object(Some(id(error_prototype_))).unwrap()),
          eval_error_prototype_(heap_.make_object(Some(id(error_prototype_))).unwrap()),
          uri_error_prototype_(heap_.make_object(Some(id(error_prototype_))).unwrap()),
          aggregate_error_prototype_(heap_.make_object(Some(id(error_prototype_))).unwrap()),
          suppressed_error_prototype_(heap_.make_object(Some(id(error_prototype_))).unwrap()),
          number_format_prototype_(heap_.make_object(Some(id(object_prototype_))).unwrap()),
          disposable_prototype_(heap_.make_object(Some(id(object_prototype_))).unwrap()),
          async_disposable_prototype_(heap_.make_object(Some(id(object_prototype_))).unwrap()),
          collator_prototype_(heap_.make_object(Some(id(object_prototype_))).unwrap()),
          date_time_format_prototype_(heap_.make_object(Some(id(object_prototype_))).unwrap()),
          shadow_realm_prototype_(heap_.make_object(Some(id(object_prototype_))).unwrap()),
          locale_prototype_(heap_.make_object(Some(id(object_prototype_))).unwrap()),
          plural_rules_prototype_(heap_.make_object(Some(id(object_prototype_))).unwrap()),
          display_names_prototype_(heap_.make_object(Some(id(object_prototype_))).unwrap()),
          duration_format_prototype_(heap_.make_object(Some(id(object_prototype_))).unwrap()),
          segmenter_prototype_(heap_.make_object(Some(id(object_prototype_))).unwrap()),
          segments_prototype_(heap_.make_object(Some(id(object_prototype_))).unwrap()),
          segment_iterator_prototype_(heap_.make_object(Some(id(iterator_prototype_))).unwrap()),
          list_format_prototype_(heap_.make_object(Some(id(object_prototype_))).unwrap()),
          relative_time_format_prototype_(heap_.make_object(Some(id(object_prototype_))).unwrap()) {
        for (unsigned i = 0; i < 12; ++i) {
            typed_array_prototypes_.push(
                heap_.make_object(Some(id(typed_array_prototype_))).unwrap());
            auto function = builtins::typed_array::constructors[i];
            auto type = builtins::typed_array::types[i];
            typed_array_constructors_.push(make_builtin(function, binary_numeric::name(type), 3));
        }
    }

  public:
    RealmRecord(const RealmRecord &) = delete;
    RealmRecord(RealmRecord &&) = default;
    auto operator=(const RealmRecord &) -> RealmRecord & = delete;
    auto operator=(RealmRecord &&) -> RealmRecord & = delete;
    inline auto identity() const -> RealmId { return {heap_.identity(), slot_}; }
};
} // namespace vecjs
