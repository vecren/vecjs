module;
#include <rstd/macro.hpp>

export module vecjs:execution.context.rooted;
export import :execution.context.data;
export import :core.heap.core;
import rstd;

using namespace rstd::prelude;

export namespace vecjs {
class RootedExecutionContext {
    EnvironmentRoot lexical_;
    Option<EnvironmentRoot> variable_;
    PrivateEnvironment private_;
    bool strict_{};
    GeneratorKind generator_kind_{GeneratorKind::None};
    Option<ScriptOrModule> active_script_;
    Option<RealmId> realm_;
    rstd::uint64_t call_scope_{};
    friend class Runtime;

    RootedExecutionContext(EnvironmentRoot lexical, Option<EnvironmentRoot> variable,
                           const PrivateEnvironment &private_environment, bool strict,
                           GeneratorKind kind, const Option<ScriptOrModule> &script,
                           Option<RealmId> realm)
        : lexical_(rstd::move(lexical)), variable_(rstd::move(variable)),
          private_(private_environment), strict_(strict), generator_kind_(kind),
          active_script_(script.is_some() ? Some(ScriptOrModule(*script)) : None<ScriptOrModule>()),
          realm_(realm) {}

    // Activation has already validated the execution and script Realms.
    RootedExecutionContext(Heap &heap, const ExecutionContext &context)
        : lexical_(heap.root(context.lexical).unwrap()), private_(context.private_environment),
          strict_(context.strict), generator_kind_(context.generator_kind),
          active_script_(context.active_script.is_some()
                             ? Some(ScriptOrModule(*context.active_script))
                             : None<ScriptOrModule>()),
          realm_(context.realm) {
        if (context.variable.is_some())
            variable_ =
                Some(*context.variable == context.lexical ? EnvironmentRoot(lexical_)
                                                          : heap.root(*context.variable).unwrap());
    }

    auto duplicate() const -> RootedExecutionContext {
        auto variable =
            variable_.is_some() ? Some(EnvironmentRoot(*variable_)) : None<EnvironmentRoot>();
        return RootedExecutionContext(EnvironmentRoot(lexical_), rstd::move(variable), private_,
                                      strict_, generator_kind_, active_script_, realm_);
    }

    inline auto shares_call_scope(rstd::uint64_t scope) const -> bool {
        return scope && call_scope_ == scope;
    }
    auto match_call_scope(const FunctionCode &code, RealmId realm, bool strict) -> rstd::uint64_t {
        if (!matches_ordinary_call(code.environment, realm, strict, code.private_environment,
                                   code.script_or_module))
            return 0;
        if (!call_scope_) {
            static rstd::uint64_t next = 1;
            call_scope_ = __atomic_fetch_add(&next, 1, __ATOMIC_RELAXED);
            if (!call_scope_)
                rstd::panic("call scope identity exhausted");
        }
        return call_scope_;
    }
    void invalidate_call_scope() { call_scope_ = 0; }

  public:
    explicit RootedExecutionContext(EnvironmentRoot lexical, Option<RealmId> realm = None())
        : lexical_(rstd::move(lexical)), realm_(realm) {
        rstd_assert(realm.is_none() || realm->heap == lexical_.value().heap);
    }
    static auto retain(Heap &heap, const ExecutionContext &context)
        -> Result<RootedExecutionContext, HeapError> {
        auto lexical = rstd_try(heap.root(context.lexical));
        if (context.realm.is_some() && context.realm->heap != context.lexical.heap)
            return Err(HeapError::ForeignRealm);
        if (context.active_script.is_some() &&
            context.active_script->realm_id().heap != context.lexical.heap)
            return Err(HeapError::ForeignRealm);
        Option<EnvironmentRoot> variable;
        if (context.variable.is_some())
            variable = Some(rstd_try(heap.root(*context.variable)));
        return Ok(RootedExecutionContext(
            rstd::move(lexical), rstd::move(variable), context.private_environment, context.strict,
            context.generator_kind, context.active_script, context.realm));
    }
    auto snapshot() const -> ExecutionContext {
        return {lexical_.value(),
                variable_.is_some() ? Some(variable_->value()) : None<EnvironmentId>(),
                private_,
                strict_,
                generator_kind_,
                active_script_.is_some() ? Some(ScriptOrModule(*active_script_))
                                         : None<ScriptOrModule>(),
                realm_};
    }
    auto realm() const -> const Option<RealmId> & { return realm_; }
    auto matches_ordinary_call(EnvironmentId lexical, RealmId realm, bool strict,
                               const PrivateEnvironment &private_environment,
                               const Option<ScriptOrModule> &script) const -> bool {
        return realm_.is_some() && *realm_ == realm && strict_ == strict &&
               variable_.is_none() && generator_kind_ == GeneratorKind::None &&
               lexical_.value() == lexical && private_.same_identity(private_environment) &&
               active_script_.is_some() == script.is_some() &&
               (script.is_none() || active_script_->same_identity(*script));
    }
    auto set_realm(RealmId realm) -> Result<rstd::empty, HeapError> {
        if (realm.heap != lexical_.value().heap)
            return Err(HeapError::ForeignRealm);
        invalidate_call_scope();
        realm_ = Some(realm);
        return Ok(rstd::empty{});
    }
    auto lexical() const -> const EnvironmentRoot & { return lexical_; }
    auto variable() const -> const Option<EnvironmentRoot> & { return variable_; }
    auto private_environment() const -> const PrivateEnvironment & { return private_; }
    auto strict() const -> bool { return strict_; }
    auto generator_kind() const -> GeneratorKind { return generator_kind_; }
    auto active_script() const -> const Option<ScriptOrModule> & { return active_script_; }
    auto take_active_script() -> Option<ScriptOrModule> {
        invalidate_call_scope();
        return rstd::exchange(active_script_, None<ScriptOrModule>());
    }
    auto set_lexical(EnvironmentRoot lexical) -> Result<rstd::empty, HeapError> {
        if (lexical.value().heap != lexical_.value().heap)
            return Err(HeapError::ForeignEnvironment);
        invalidate_call_scope();
        lexical_ = rstd::move(lexical);
        return Ok(rstd::empty{});
    }
    auto set_variable(Option<EnvironmentRoot> variable) -> Result<rstd::empty, HeapError> {
        if (variable.is_some() && variable->value().heap != lexical_.value().heap)
            return Err(HeapError::ForeignEnvironment);
        invalidate_call_scope();
        variable_ = rstd::move(variable);
        return Ok(rstd::empty{});
    }
    void set_private_environment(PrivateEnvironment value) {
        invalidate_call_scope();
        private_ = rstd::move(value);
    }
    void set_strict(bool value) {
        invalidate_call_scope();
        strict_ = value;
    }
    void set_generator_kind(GeneratorKind value) {
        invalidate_call_scope();
        generator_kind_ = value;
    }
    auto set_active_script(Option<ScriptOrModule> value) -> Result<rstd::empty, HeapError> {
        if (value.is_some() && value->realm_id().heap != lexical_.value().heap)
            return Err(HeapError::ForeignRealm);
        invalidate_call_scope();
        active_script_ = rstd::move(value);
        return Ok(rstd::empty{});
    }
};
} // namespace vecjs
