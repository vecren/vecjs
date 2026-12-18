module;
#include <rstd/enum.hpp>
#include <rstd/macro.hpp>

export module vecjs:execution.environment.global;
export import :execution.environment.private_scope;
export import :core.heap.core;
export import :parse.ast;
export import :execution.environment.reference;
import rstd;

using namespace rstd::prelude;
using namespace rstd::literals;

export namespace vecjs {

enum class BindingFailureKind { ReferenceError, TypeError, SyntaxError, RangeError };
struct BindingFailure {
    BindingFailureKind kind;
    JsString name;
    ref<str> message;
};
inline auto binding_failure(BindingError kind, const JsString &name) -> BindingFailure {
    if (kind == BindingError::Immutable)
        return {BindingFailureKind::TypeError, name, "assignment to a constant binding"_str};
    if (kind == BindingError::Uninitialized || kind == BindingError::Missing)
        return {BindingFailureKind::ReferenceError, name, "is not initialized"_str};
    if (kind == BindingError::CyclicImport)
        return {BindingFailureKind::SyntaxError, name, "has a cyclic import binding"_str};
    rstd::panic("invalid binding transition");
}
class GlobalEnvironment {
    Heap &heap_;
    Heap::GlobalObject object_;

    auto object_id() const -> ObjectId { return object_.id(); }
    EnvironmentRoot lexical_;
    Vec<JsString> var_names_;

    static constexpr rstd::size_t property_cache_size = 128;
    Option<OrdinaryDataSlot> property_cache_[property_cache_size];

    friend class Runtime;
    using BindingScope = Heap::BindingScope;
    auto binding_scope(EnvironmentId start) const -> BindingScope {
        return heap_.binding_scope(start, object_);
    }

    struct EnvironmentScan {
        rstd::uint64_t steps{};
        bool linkable{true};
        Option<DeclarativeBindingSlot> binding;
    };
    struct EnvironmentLink {
        rstd::uint64_t start{};
        rstd::uint64_t layout_version{};
        rstd::uint64_t steps{};
        Option<DeclarativeBindingSlot> binding;

        inline auto matches(const BindingScope &environment) const -> bool {
            return environment.matches(start, layout_version);
        }
    };
    struct BindingLink {
        JsString name;
        EnvironmentLink environment;
    };

  public:
    class IndexedBinding {
        EnvironmentLink environment_;
        Heap::DataRead global_;
        friend class GlobalEnvironment;
    };

  private:
    static constexpr rstd::size_t binding_link_count = 128;
    BindingLink binding_links_[binding_link_count];

    auto global_data_slot(const JsString &name) -> Option<OrdinaryDataSlot> & {
        auto identity = name.storage_identity();
        auto index = (reinterpret_cast<rstd::size_t>(identity) >> 4) % property_cache_size;
        return property_cache_[index];
    }
    auto own_global_data(const JsString &name) -> Option<Value> {
        return heap_.own_ordinary_data_value(object_id(), name, global_data_slot(name)).unwrap();
    }
    auto indexed_global_data(const JsString &name, Heap::DataRead &link) -> const Value * {
        if (const auto *value = object_.borrow(link))
            return value;
        return heap_
            .borrow_own_ordinary_data_value(object_id(), name, global_data_slot(name), &link)
            .unwrap();
    }

    auto has_var(const JsString &name) const -> bool {
        for (const auto &declared : var_names_)
            if (declared == name)
                return true;
        return false;
    }
    static auto failure(const EnvironmentError &error, const JsString &name) -> BindingFailure {
        if (error.is_Storage())
            rstd::panic("invalid environment reference");
        return binding_failure(error.as_Binding().value, name);
    }
    void create_lexical(EnvironmentId environment, const ScopeInfo &scope) {
        for (const auto &decl : scope.lexical_names) {
            bool mutable_ =
                decl.kind != DeclarationKind::Const && decl.kind != DeclarationKind::Import;
            heap_.create_binding(environment, JsString(decl.name), mutable_, !mutable_).unwrap();
        }
    }

    auto validate_global_variables(const ScopeInfo &scope) -> Result<rstd::empty, BindingFailure> {
        for (const auto &decl : scope.functions) {
            auto own = heap_.own_property(object_id(), decl.name).unwrap();
            bool allowed = own.is_none() ? heap_.extensible(object_id()).unwrap()
                                         : own->configurable ||
                                               (!own->accessor && own->writable && own->enumerable);
            if (!allowed)
                return Err(BindingFailure{BindingFailureKind::TypeError, decl.name,
                                          "cannot declare global function"_str});
        }
        for (const auto &decl : scope.var_names) {
            if (heap_.own_property(object_id(), decl.name).unwrap().is_none() &&
                !heap_.extensible(object_id()).unwrap())
                return Err(BindingFailure{BindingFailureKind::TypeError, decl.name,
                                          "global object is not extensible"_str});
        }
        return Ok(rstd::empty{});
    }

    void forget_var_name(const JsString &name) {
        for (usize i; i < var_names_.len(); ++i)
            if (var_names_[i] == name) {
                var_names_.remove(i);
                break;
            }
    }

    template <class Context>
    auto resolve_environment(Context &context, EnvironmentId start, const JsString &name,
                             bool strict, Span span, EnvironmentScan *scan = nullptr)
        -> Result<Option<ReferenceResult>, Diagnostic> {
        for (auto current = Some(start); current.is_some();) {
            rstd_try(context.tick(span));
            auto id = *current;
            if (scan)
                ++scan->steps;
            auto environment =
                heap_.lookup_environment_binding(id, name, scan && scan->linkable).unwrap();
            current = environment.outer;
            if (environment.object.is_none()) {
                if (environment.binding.is_some()) {
                    if (scan)
                        scan->binding = environment.binding;
                    return Ok(Some(ReferenceResult::Reference(Reference{
                        ReferenceBase::Declarative(id, environment.binding), name, strict})));
                }
                continue;
            }
            if (scan)
                scan->linkable = false;
            auto value = Value::Object(*environment.object);
            auto binding = heap_.root(value).unwrap();
            auto found = rstd_try(context.has(value, PropertyKey(name), span));
            if (found.abrupt())
                return Ok(Some(ReferenceResult::Abrupt(rstd::move(found))));
            if (!found.value()->to_boolean())
                continue;
            if (environment.with_environment) {
                auto excluded = rstd_try(context.get(
                    value, PropertyKey(context.symbols().well_known(WellKnownSymbol::Unscopables)),
                    span));
                if (excluded.abrupt())
                    return Ok(Some(ReferenceResult::Abrupt(rstd::move(excluded))));
                if (excluded.value()->is_Object()) {
                    auto excluded_root = heap_.root(*excluded.value()).unwrap();
                    auto blocked =
                        rstd_try(context.get(excluded_root.value(), PropertyKey(name), span));
                    if (blocked.abrupt())
                        return Ok(Some(ReferenceResult::Abrupt(rstd::move(blocked))));
                    if (blocked.value()->to_boolean())
                        continue;
                }
            }
            return Ok(Some(ReferenceResult::Reference(Reference{
                ReferenceBase::ObjectEnvironment(*environment.object, environment.with_environment),
                name, strict})));
        }
        return Ok(None<ReferenceResult>());
    }

    template <class Context>
    auto resolve_global(Context &context, const JsString &name, bool strict, Span span)
        -> Result<ReferenceResult, Diagnostic> {
        auto global_found =
            rstd_try(context.has(Value::Object(object_id()), PropertyKey(name), span));
        if (global_found.abrupt())
            return Ok(ReferenceResult::Abrupt(rstd::move(global_found)));
        if (global_found.value()->to_boolean())
            return Ok(ReferenceResult::Reference(
                Reference{ReferenceBase::ObjectEnvironment(object_id()), name, strict}));
        return Ok(
            ReferenceResult::Reference(Reference{ReferenceBase::Unresolvable(), name, strict}));
    }

    template <class Context>
    static auto charge_lookup(Context &context, Span span, rstd::uint64_t steps)
        -> Result<rstd::empty, Diagnostic> {
        if constexpr (requires { context.tick_many(span, steps); })
            return context.tick_many(span, steps);
        for (rstd::uint64_t i{}; i < steps; ++i)
            rstd_try(context.tick(span));
        return Ok(rstd::empty{});
    }

    template <class Context, class Linked, class Resolved, class Global>
    auto with_name_binding(Context &context, EnvironmentId start, const JsString &name, bool strict,
                           Span span, Linked linked, Resolved resolved, Global global,
                           EnvironmentLink *local = nullptr) -> decltype(global()) {
        const auto scope = binding_scope(start);
        auto version = heap_.binding_layout_version();
        if (local && local->matches(scope)) {
            rstd_try(charge_lookup(context, span, local->steps));
            return local->binding.is_some() ? linked(*local->binding) : global();
        }
        auto identity = name.storage_identity();
        auto index = ((reinterpret_cast<rstd::size_t>(identity) >> 4) ^ start.slot.to_primitive()) %
                     binding_link_count;
        auto &link = binding_links_[index];
        if (link.environment.matches(scope) && link.name.storage_identity() == identity) {
            if (local)
                *local = link.environment;
            rstd_try(charge_lookup(context, span, link.environment.steps));
            if (link.environment.binding.is_some())
                return linked(*link.environment.binding);
        } else {
            auto root = heap_.root(start).unwrap();
            EnvironmentScan scan;
            auto resolution =
                rstd_try(resolve_environment(context, start, name, strict, span, &scan));
            if (scan.linkable) {
                link = BindingLink{
                    name, EnvironmentLink{scope.identity(), version, scan.steps, scan.binding}};
                if (local)
                    *local = link.environment;
            }
            if (scan.binding.is_some())
                return linked(*scan.binding);
            if (resolution.is_some())
                return resolved(*resolution);
        }
        return global();
    }

    template <class Context>
    auto read_linked_binding(Context &context, DeclarativeBindingSlot slot, const JsString &name,
                             Value *receiver) -> ValueResult {
        auto result = heap_.get_binding(slot, name);
        if (result.is_err())
            return ValueResult::from_completion(
                context.binding_error(failure(result.unwrap_err(), name)));
        if (receiver)
            *receiver = Value{};
        return ValueResult::normal(rstd::move(result).unwrap());
    }

    template <class Context>
    auto read_resolution(Context &context, ReferenceResult &resolved, bool allow_unresolvable,
                         Value *receiver, Span span) -> Result<ValueResult, Diagnostic> {
        if (resolved.is_Abrupt())
            return Ok(ValueResult::from_completion(rstd::move(resolved.as_Abrupt().completion)));
        const auto &reference = resolved.as_Reference().value;
        if (allow_unresolvable && reference.base.is_Unresolvable())
            return Ok(ValueResult::normal(Value{}));
        auto result = rstd_try(get_value(context, reference, span));
        if (receiver && !result.abrupt())
            *receiver = reference.with_base();
        return Ok(rstd::move(result));
    }

    template <class Context>
    auto load_global(Context &context, EnvironmentId start, const JsString &name, bool strict,
                     bool allow_unresolvable, Value *receiver, Span span)
        -> Result<ValueResult, Diagnostic> {
        auto value = own_global_data(name);
        if (value.is_some()) {
            // Account for both HasProperty checks and the property read.
            rstd_try(charge_lookup(context, span, 3));
            if (receiver)
                *receiver = Value{};
            return Ok(ValueResult::normal(rstd::move(*value)));
        }
        auto root = heap_.root(start).unwrap();
        auto resolved = rstd_try(resolve_global(context, name, strict, span));
        return read_resolution(context, resolved, allow_unresolvable, receiver, span);
    }

  public:
    GlobalEnvironment(Heap &heap, ObjectId object)
        : heap_(heap), object_(heap.root_global_object(object).unwrap()),
          lexical_(heap.make_environment().unwrap()) {}
    auto lexical() const -> EnvironmentId { return lexical_.value(); }
    template <class Update>
    auto try_update_number(const EnvironmentId &start, const IndexedBinding &binding, Update update)
        -> bool {
        return try_update_in_scope(binding_scope(start), binding, update);
    }

  private:
    template <class Update>
    auto try_update_in_scope(const BindingScope &start, const IndexedBinding &binding,
                             Update &update) -> bool {
        const auto &link = binding.environment_;
        if (!link.matches(start))
            return false;
        auto steps = link.steps;
        auto apply = [&](double &number) { return update(number, steps); };
        if (link.binding.is_some())
            return heap_.try_update_number(*link.binding, apply);
        // Global resolution, GetBindingValue and SetMutableBinding cost 1 + 2 + 2.
        steps += 5;
        return heap_.try_update_number(Heap::GlobalBinding{object_, binding.global_.slot()}, apply);
    }
    template <class Update>
    auto try_update_and_read_in_scope(const BindingScope &start, const IndexedBinding &binding,
                                      Update update) -> bool {
        const auto &link = binding.environment_;
        auto advance = [&](double &number, rstd::uint64_t steps) {
            // The header reads the same ordinary cell again after the update.
            const auto read_steps = link.steps + (link.binding.is_some() ? 0 : 3);
            return update(number, steps + read_steps);
        };
        return try_update_in_scope(start, binding, advance);
    }
    template <class Charge>
    auto try_store_in_scope(const BindingScope &start, const IndexedBinding &binding,
                            const Value &value, Charge charge) -> bool {
        const auto &link = binding.environment_;
        if (!link.matches(start))
            return false;
        if (link.binding.is_some())
            return heap_
                .write_direct_binding(*link.binding, value, [&] { return charge(link.steps); })
                .unwrap();
        // Global resolution and SetMutableBinding cost 1 + 2.
        return heap_
            .write_direct_binding(Heap::GlobalBinding{object_, binding.global_.slot()}, value,
                                  [&] { return charge(link.steps + 3); })
            .unwrap();
    }
    template <class Context>
    auto try_prepare_and_load_in_scope(Context &context, const BindingScope &start,
                                       const IndexedBinding &binding, Value &destination)
        -> Option<BindingTarget> {
        const auto source = borrow_in_scope(start, binding);
        if (!source.value || !context.try_charge_instructions(1, source.steps))
            return None();
        destination = *source.value;
        const auto &slot = binding.environment_.binding;
        if (slot.is_some())
            return Some(BindingTarget::Declarative(*slot));
        return Some(BindingTarget::Global(binding.global_.slot()));
    }
    template <class Context>
    auto try_prepare_in_scope(Context &context, const BindingScope &start,
                              const IndexedBinding &binding) -> Option<BindingTarget> {
        const auto &link = binding.environment_;
        if (!link.matches(start))
            return None();
        if (link.binding.is_some()) {
            if (context.try_charge_fused_steps(link.steps))
                return Some(BindingTarget::Declarative(*link.binding));
        } else if (start.borrow(binding.global_) &&
                   context.try_charge_fused_steps(link.steps + 1)) {
            return Some(BindingTarget::Global(binding.global_.slot()));
        }
        return None();
    }

  public:
    template <class Context>
    auto try_prepare_binding(Context &context, const EnvironmentId &start,
                             const IndexedBinding &binding) -> Option<BindingTarget> {
        return try_prepare_in_scope(context, binding_scope(start), binding);
    }
    template <class Context>
    auto load_prepared(Context &context, const BindingTarget &target, const JsString &name,
                       bool strict, Span span) -> Result<ValueResult, Diagnostic> {
        if (target.is_Declarative()) {
            const auto &slot = target.as_Declarative().slot;
            if (const auto *value = heap_.borrow_direct_binding(slot))
                return Ok(ValueResult::normal(*value));
            return Ok(read_linked_binding(context, slot, name, nullptr));
        }
        if (const auto *value = object_.borrow(target.as_Global().slot)) {
            rstd_try(charge_lookup(context, span, 2));
            return Ok(ValueResult::normal(*value));
        }
        return get_value(context, target.materialize(name, strict), span);
    }

    template <class Context>
    auto try_store_prepared(Context &context, const BindingTarget &target, const Value &value)
        -> bool {
        if (target.is_Declarative())
            return heap_
                .write_direct_binding(target.as_Declarative().slot, value, [] { return true; })
                .unwrap();
        return heap_
            .write_direct_binding(Heap::GlobalBinding{object_, target.as_Global().slot}, value,
                                  [&] { return context.try_charge_fused_steps(2); })
            .unwrap();
    }

    template <class Context>
    auto resolve(Context &context, EnvironmentId start, const JsString &name, bool strict,
                 Span span, IndexedBinding *indexed = nullptr)
        -> Result<ReferenceResult, Diagnostic> {
        return with_name_binding(
            context, start, name, strict, span,
            [&](DeclarativeBindingSlot slot) -> Result<ReferenceResult, Diagnostic> {
                return Ok(ReferenceResult::Reference(Reference{
                    ReferenceBase::Declarative(slot.environment(), Some(slot)), name, strict}));
            },
            [](ReferenceResult &result) -> Result<ReferenceResult, Diagnostic> {
                return Ok(rstd::move(result));
            },
            [&]() -> Result<ReferenceResult, Diagnostic> {
                Option<OrdinaryDataSlot> slot;
                if (indexed) {
                    if (indexed_global_data(name, indexed->global_))
                        slot = Some(OrdinaryDataSlot(indexed->global_.slot()));
                } else {
                    auto &shared = global_data_slot(name);
                    if (heap_.has_own_ordinary_data(object_id(), name, shared).unwrap())
                        slot = shared;
                }
                if (slot.is_some()) {
                    rstd_try(context.tick(span));
                    return Ok(ReferenceResult::Reference(Reference{
                        ReferenceBase::ObjectEnvironment(object_id(), false, slot), name, strict}));
                }
                auto root = heap_.root(start).unwrap();
                return resolve_global(context, name, strict, span);
            },
            indexed ? &indexed->environment_ : nullptr);
    }
    auto get(const Reference &reference) const -> Result<PropertyRead, BindingFailure> {
        if (reference.base.is_Unresolvable())
            return Err(BindingFailure{BindingFailureKind::ReferenceError, reference.name,
                                      "is not defined"_str});
        if (reference.base.is_ObjectEnvironment()) {
            auto object = reference.base.as_ObjectEnvironment().object;
            if (!heap_.has(object, reference.name).unwrap()) {
                if (reference.strict)
                    return Err(BindingFailure{BindingFailureKind::ReferenceError, reference.name,
                                              "is not defined"_str});
                return Ok(PropertyRead::Value(Value{}));
            }
            return Ok(heap_.get_access(object, reference.name).unwrap());
        }
        const auto &binding = reference.base.as_Declarative();
        auto result = binding.slot.is_some()
                          ? heap_.get_binding(*binding.slot, reference.name)
                          : heap_.get_binding(binding.environment, reference.name);
        return rstd::move(result)
            .map([](Value value) { return PropertyRead::Value(rstd::move(value)); })
            .map_err([&](const EnvironmentError &error) { return failure(error, reference.name); });
    }
    auto put(const Reference &reference, Value value) -> Result<PropertyWrite, BindingFailure> {
        if (reference.base.is_Declarative()) {
            const auto &binding = reference.base.as_Declarative();
            auto result = binding.slot.is_some()
                              ? heap_.set_binding(*binding.slot, reference.name, rstd::move(value),
                                                  reference.strict)
                              : heap_.set_binding(binding.environment, reference.name,
                                                  rstd::move(value), reference.strict);
            return rstd::move(result)
                .map([](rstd::empty) { return PropertyWrite::Stored(true); })
                .map_err(
                    [&](const EnvironmentError &error) { return failure(error, reference.name); });
        }
        if (reference.base.is_Unresolvable() && reference.strict)
            return Err(BindingFailure{BindingFailureKind::ReferenceError, reference.name,
                                      "is not defined"_str});
        auto object = reference.base.is_Unresolvable()
                          ? object_id()
                          : reference.base.as_ObjectEnvironment().object;
        if (reference.strict && !heap_.has(object, reference.name).unwrap())
            return Err(BindingFailure{BindingFailureKind::ReferenceError, reference.name,
                                      "is not defined"_str});
        auto access = heap_.set_access(object, reference.name, rstd::move(value)).unwrap();
        if (access.is_Stored() && !access.as_Stored().success && reference.strict)
            return Err(BindingFailure{BindingFailureKind::TypeError, reference.name,
                                      "is not writable"_str});
        return Ok(rstd::move(access));
    }

    template <class Context>
    auto get_value(Context &context, const Reference &reference, Span span)
        -> Result<ValueResult, Diagnostic> {
        if (reference.base.is_Declarative()) {
            const auto &binding = reference.base.as_Declarative();
            if (binding.slot.is_some())
                return Ok(read_linked_binding(context, *binding.slot, reference.name, nullptr));
        }
        if (!reference.base.is_ObjectEnvironment()) {
            auto result = get(reference);
            if (result.is_err())
                return Ok(ValueResult::from_completion(context.binding_error(result.unwrap_err())));
            return Ok(ValueResult::normal(rstd::move(result.unwrap().as_Value().value)));
        }
        const auto &environment = reference.base.as_ObjectEnvironment();
        if (!environment.with_environment && environment.object == object_id()) {
            if (environment.slot.is_some()) {
                if (const auto *value = object_.borrow(*environment.slot)) {
                    rstd_try(charge_lookup(context, span, 2));
                    return Ok(ValueResult::normal(*value));
                }
            }
            auto value = own_global_data(reference.name);
            if (value.is_some()) {
                rstd_try(context.tick(span));
                rstd_try(context.tick(span));
                return Ok(ValueResult::normal(rstd::move(*value)));
            }
        }
        auto object = Value::Object(environment.object);
        auto found = rstd_try(context.has(object, PropertyKey(reference.name), span));
        if (found.abrupt())
            return Ok(ValueResult::from_completion(rstd::move(found)));
        if (!found.value()->to_boolean()) {
            if (reference.strict)
                return Ok(ValueResult::from_completion(context.binding_error(
                    {BindingFailureKind::ReferenceError, reference.name, "is not defined"_str})));
            return Ok(ValueResult::normal(Value{}));
        }
        auto result = rstd_try(context.get(object, PropertyKey(reference.name), span));
        return Ok(ValueResult::from_completion(rstd::move(result)));
    }

    template <class Context>
    auto get(Context &context, const Reference &reference, Span span)
        -> Result<Completion, Diagnostic> {
        auto result = rstd_try(get_value(context, reference, span));
        return Ok(rstd::move(result).into_completion());
    }

    template <class Context>
    auto load_value(Context &context, EnvironmentId start, const JsString &name, bool strict,
                    bool allow_unresolvable, Value *receiver, Span span)
        -> Result<ValueResult, Diagnostic> {
        return with_name_binding(
            context, start, name, strict, span,
            [&](DeclarativeBindingSlot slot) -> Result<ValueResult, Diagnostic> {
                return Ok(read_linked_binding(context, slot, name, receiver));
            },
            [&](ReferenceResult &result) {
                return read_resolution(context, result, allow_unresolvable, receiver, span);
            },
            [&] {
                return load_global(context, start, name, strict, allow_unresolvable, receiver,
                                   span);
            });
    }

    struct BorrowedBinding {
        const Value *value;
        rstd::uint64_t steps;
    };
    // The linked value can be borrowed until the next reentrant operation.
    inline auto borrow_binding(const EnvironmentId &start, const IndexedBinding &binding) const
        -> BorrowedBinding {
        return borrow_in_scope(binding_scope(start), binding);
    }

  private:
    [[gnu::noinline]] auto borrow_inner_binding(const IndexedBinding &binding, EnvironmentId start,
                                                const JsString &name, rstd::uint64_t budget,
                                                bool has_binding_context) const -> BorrowedBinding {
        // Keep an existing link when a new activation or an inner scope uses the same site.
        const auto &link = binding.environment_;
        if (!link.start || !budget || (!has_binding_context && link.binding.is_none()))
            return {};
        auto found = heap_.borrow_declarative_binding(start, name, budget);
        if (found.is_err())
            return {};
        auto read = found.unwrap();
        return {read.value, read.steps};
    }
    inline auto borrow_in_scope(const BindingScope &start, const IndexedBinding &binding) const
        -> BorrowedBinding {
        const auto &link = binding.environment_;
        if (!link.matches(start))
            return {};
        if (link.binding.is_some())
            return {heap_.borrow_direct_binding(*link.binding), link.steps};
        return {start.borrow(binding.global_), link.steps + 3};
    }

  public:
    template <class Context>
    auto load_binding(Context &context, EnvironmentId start, IndexedBinding &binding,
                      const JsString &name, bool strict, bool allow_unresolvable,
                      Value &destination, Value *receiver, Span span) -> Result<bool, Diagnostic> {
        auto write_outcome = [&](ValueResult result) {
            const bool abrupt = result.abrupt();
            destination = rstd::move(result).take_value();
            return abrupt;
        };
        return with_name_binding(
            context, start, name, strict, span,
            [&](DeclarativeBindingSlot slot) -> Result<bool, Diagnostic> {
                auto result = heap_.get_binding(slot, name);
                if (result.is_err()) {
                    destination =
                        context.binding_error(failure(result.unwrap_err(), name)).take_value();
                    return Ok(true);
                }
                if (receiver)
                    *receiver = Value{};
                destination = rstd::move(result).unwrap();
                return Ok(false);
            },
            [&](ReferenceResult &resolved) -> Result<bool, Diagnostic> {
                return Ok(write_outcome(rstd_try(
                    read_resolution(context, resolved, allow_unresolvable, receiver, span))));
            },
            [&]() -> Result<bool, Diagnostic> {
                if (const auto *value = indexed_global_data(name, binding.global_)) {
                    rstd_try(charge_lookup(context, span, 3));
                    if (receiver)
                        *receiver = Value{};
                    destination = *value;
                    return Ok(false);
                }
                auto root = heap_.root(start).unwrap();
                auto resolved = rstd_try(resolve_global(context, name, strict, span));
                return Ok(write_outcome(rstd_try(
                    read_resolution(context, resolved, allow_unresolvable, receiver, span))));
            },
            &binding.environment_);
    }
    template <class Context>
    auto load(Context &context, EnvironmentId start, const JsString &name, bool strict,
              bool allow_unresolvable, Value *receiver, Span span)
        -> Result<Completion, Diagnostic> {
        auto result =
            rstd_try(load_value(context, start, name, strict, allow_unresolvable, receiver, span));
        return Ok(rstd::move(result).into_completion());
    }

  private:
    template <class Context, class Stored>
    auto write_reference(Context &context, const Reference &reference, const Value &value,
                         Span span, Stored finish) -> Result<Completion, Diagnostic> {
        if (reference.base.is_Declarative() ||
            (reference.base.is_Unresolvable() && reference.strict)) {
            auto result = put(reference, value);
            if (result.is_err())
                return Ok(context.binding_error(result.unwrap_err()));
            return Ok(finish(result.unwrap().as_Stored().success));
        }
        auto object = Value::Object(reference.base.is_Unresolvable()
                                        ? object_id()
                                        : reference.base.as_ObjectEnvironment().object);
        if (reference.base.is_ObjectEnvironment()) {
            const auto &environment = reference.base.as_ObjectEnvironment();
            if (!environment.with_environment && environment.object == object_id()) {
                const auto *slot = environment.slot.is_some() && object_.borrow(*environment.slot)
                                       ? &*environment.slot
                                       : nullptr;
                if (!slot) {
                    auto &cached = global_data_slot(reference.name);
                    if (heap_.has_own_ordinary_data(object_id(), reference.name, cached).unwrap())
                        slot = &*cached;
                }
                if (slot) {
                    // Charge HasProperty and Set before the slot write.
                    rstd_try(charge_lookup(context, span, 2));
                    auto stored = heap_.write_own_ordinary_data_value(*slot, value).unwrap();
                    return Ok(finish(stored.unwrap()));
                }
            }
            auto found = rstd_try(context.has(object, PropertyKey(reference.name), span));
            if (found.abrupt())
                return Ok(rstd::move(found));
            if (!found.value()->to_boolean() && reference.strict)
                return Ok(context.binding_error(
                    {BindingFailureKind::ReferenceError, reference.name, "is not defined"_str}));
        }
        auto result =
            rstd_try(context.set(object, PropertyKey(reference.name), value, object, span));
        if (result.abrupt())
            return Ok(rstd::move(result));
        return Ok(finish(result.value()->as_Boolean().value));
    }

  public:
    template <class Context>
    auto put(Context &context, const Reference &reference, Value value, Span span)
        -> Result<Completion, Diagnostic> {
        return write_reference(context, reference, value, span, [](bool stored) {
            return Completion::normal(Value::Boolean(stored));
        });
    }
    template <class Context>
    auto store(Context &context, const Reference &reference, const Value &value, Span span)
        -> Result<Completion, Diagnostic> {
        return write_reference(context, reference, value, span, [&](bool stored) {
            if (!stored && reference.strict)
                return context.type_error("property is not writable"_str);
            return Completion::normal();
        });
    }
    template <class Context>
    auto delete_reference(Context &context, const Reference &reference, Span span)
        -> Result<Completion, Diagnostic> {
        if (!reference.base.is_ObjectEnvironment())
            return Ok(Completion::normal(Value::Boolean(delete_reference(reference))));
        auto result = rstd_try(
            context.delete_property(Value::Object(reference.base.as_ObjectEnvironment().object),
                                    PropertyKey(reference.name), span));
        if (!result.abrupt() && result.value()->as_Boolean().value)
            forget_var_name(reference.name);
        return Ok(rstd::move(result));
    }
    auto initialize(EnvironmentId environment, const JsString &name, Value value)
        -> Result<rstd::empty, BindingFailure> {
        return heap_.initialize_binding(environment, name, rstd::move(value))
            .map_err([&](const EnvironmentError &error) { return failure(error, name); });
    }
    auto delete_reference(const Reference &reference) -> bool {
        if (reference.base.is_Unresolvable())
            return true;
        if (reference.base.is_Declarative())
            return heap_.delete_binding(reference.base.as_Declarative().environment, reference.name)
                .unwrap();
        bool removed =
            heap_.delete_property(reference.base.as_ObjectEnvironment().object, reference.name)
                .unwrap();
        if (removed)
            forget_var_name(reference.name);
        return removed;
    }
    auto instantiate(const ScopeInfo &scope) -> Result<rstd::empty, BindingFailure> {
        for (const auto &decl : scope.lexical_names) {
            auto own = heap_.own_property(object_id(), decl.name).unwrap();
            if (heap_.has_binding(lexical(), decl.name).unwrap() ||
                (own.is_some() && !own->configurable))
                return Err(BindingFailure{BindingFailureKind::SyntaxError, decl.name,
                                          "conflicting global declaration"_str});
        }
        for (const auto &decl : scope.var_names) {
            if (heap_.has_binding(lexical(), decl.name).unwrap())
                return Err(BindingFailure{BindingFailureKind::SyntaxError, decl.name,
                                          "conflicting global declaration"_str});
        }
        auto validated = validate_global_variables(scope);
        if (validated.is_err())
            return Err(validated.unwrap_err());
        create_lexical(lexical(), scope);
        return Ok(rstd::empty{});
    }
  private:
    void instantiate_global_var(const JsString &name, bool deletable) {
        if (heap_.own_property(object_id(), name).unwrap().is_none())
            (void)heap_.define_data_property(object_id(), {name, Value{}, true, true, deletable})
                .unwrap();
        if (!has_var(name))
            var_names_.push(JsString(name));
    }

  public:
    auto instantiate_block_functions(slice<JsString> names, EnvironmentId start,
                                     Option<EnvironmentId> variable, bool eval) -> Vec<JsString> {
        Vec<JsString> blocked;
        const auto stop = variable ? *variable : lexical();
        for (const auto &name : names) {
            bool conflict = false;
            for (auto current = start; current != stop;
                 current = heap_.outer_environment(current).unwrap().unwrap()) {
                if (heap_.conflicts_with_eval_var(current, name).unwrap()) {
                    conflict = true;
                    break;
                }
            }
            if (!variable && (heap_.has_binding(stop, name).unwrap() ||
                              (!heap_.own_property(object_id(), name).unwrap() &&
                               !heap_.extensible(object_id()).unwrap())))
                conflict = true;
            if (conflict)
                blocked.push(JsString(name));
            else if (!variable)
                instantiate_global_var(name, eval);
            else if (!heap_.has_binding(stop, name).unwrap()) {
                heap_.create_binding(stop, JsString(name), true, false, true).unwrap();
                heap_.initialize_binding(stop, name, Value{}).unwrap();
            }
        }
        return blocked;
    }
    void instantiate_variables(const ScopeInfo &scope, bool deletable = false) {
        for (const auto &decl : scope.var_names)
            instantiate_global_var(decl.name, deletable);
    }
    void bind_function(const JsString &name, Value value, bool deletable = false) {
        auto property = heap_.own_property(object_id(), name).unwrap();
        if (property.is_none() || property->configurable)
            (void)heap_
                .define_data_property(object_id(), {name, rstd::move(value), true, true, deletable})
                .unwrap();
        else
            (void)heap_
                .define_data_property(object_id(), {name, rstd::move(value), property->writable,
                                                    property->enumerable, property->configurable})
                .unwrap();
    }
    auto instantiate_eval(const ScopeInfo &scope, EnvironmentId lexical,
                          Option<EnvironmentId> variable, bool strict)
        -> Result<rstd::empty, BindingFailure> {
        if (!strict) {
            auto stop = variable.is_some() ? *variable : this->lexical();
            if (variable.is_none()) {
                for (const auto &decl : scope.var_names)
                    if (heap_.has_binding(stop, decl.name).unwrap())
                        return Err(BindingFailure{BindingFailureKind::SyntaxError, decl.name,
                                                  "conflicting eval declaration"_str});
            }
            for (auto current = lexical; current != stop;
                 current = heap_.outer_environment(current).unwrap().unwrap()) {
                for (const auto &decl : scope.var_names)
                    if (heap_.conflicts_with_eval_var(current, decl.name).unwrap())
                        return Err(BindingFailure{BindingFailureKind::SyntaxError, decl.name,
                                                  "conflicting eval declaration"_str});
            }
        }
        if (variable.is_none()) {
            auto checked = validate_global_variables(scope);
            if (checked.is_err())
                return Err(checked.unwrap_err());
        }
        create_lexical(lexical, scope);
        return Ok(rstd::empty{});
    }
    auto bind_eval_function(Option<EnvironmentId> variable, const JsString &name, Value value)
        -> Result<rstd::empty, BindingFailure> {
        if (variable.is_none()) {
            bind_function(name, rstd::move(value), true);
            return Ok(rstd::empty{});
        }
        if (!heap_.has_binding(*variable, name).unwrap()) {
            heap_.create_binding(*variable, JsString(name), true, false, true).unwrap();
            return initialize(*variable, name, rstd::move(value));
        }
        return heap_.set_binding(*variable, name, rstd::move(value), false)
            .map_err([&](const EnvironmentError &error) { return failure(error, name); });
    }
    void instantiate_eval_variables(const ScopeInfo &scope, Option<EnvironmentId> variable) {
        if (variable.is_none()) {
            instantiate_variables(scope, true);
            return;
        }
        for (const auto &decl : scope.var_names) {
            if (heap_.has_binding(*variable, decl.name).unwrap())
                continue;
            heap_.create_binding(*variable, JsString(decl.name), true, false, true).unwrap();
            heap_.initialize_binding(*variable, decl.name, Value{}).unwrap();
        }
    }
    void create_lexical_bindings(EnvironmentId environment, const ScopeInfo &scope) {
        create_lexical(environment, scope);
    }
    void instantiate_module(const ScopeInfo &scope, EnvironmentId environment) {
        for (const auto &decl : scope.var_names) {
            if (heap_.has_binding(environment, decl.name).unwrap())
                continue;
            heap_.create_binding(environment, JsString(decl.name), true).unwrap();
            heap_.initialize_binding(environment, decl.name, Value{}).unwrap();
        }
        for (const auto &decl : scope.lexical_names) {
            if (decl.kind == DeclarationKind::Import)
                continue;
            bool mutable_ = decl.kind != DeclarationKind::Const;
            heap_.create_binding(environment, JsString(decl.name), mutable_, !mutable_).unwrap();
        }
    }
    auto enter(const ScopeInfo &scope, EnvironmentId outer) -> EnvironmentRoot {
        auto root = heap_.make_environment(Some(outer)).unwrap();
        create_lexical(root.value(), scope);
        return root;
    }
    auto enter_uninitialized(const ScopeInfo &scope, EnvironmentId outer) -> EnvironmentRoot {
        auto root = heap_.make_environment(Some(outer)).unwrap();
        for (const auto &declaration : scope.lexical_names)
            heap_.create_binding(root.value(), JsString(declaration.name), true).unwrap();
        return root;
    }
    auto enter_catch(EnvironmentId outer, const Pattern &pattern) -> EnvironmentRoot {
        auto root = pattern.data.is_Target() ? heap_.make_simple_catch_environment(outer).unwrap()
                                             : heap_.make_environment(Some(outer)).unwrap();
        for (const auto &name : pattern.bound_names)
            heap_.create_binding(root.value(), JsString(name.name), true).unwrap();
        return root;
    }
    auto next_iteration(const ScopeInfo &scope, EnvironmentId previous) -> EnvironmentRoot {
        auto outer = heap_.outer_environment(previous).unwrap().unwrap();
        auto next = enter(scope, outer);
        for (const auto &decl : scope.lexical_names)
            heap_
                .initialize_binding(next.value(), decl.name,
                                    heap_.get_binding(previous, decl.name).unwrap())
                .unwrap();
        return next;
    }
};
} // namespace vecjs
