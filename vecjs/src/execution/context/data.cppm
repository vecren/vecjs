export module vecjs:execution.context.data;
export import :core.value.core;
export import :execution.environment.private_scope;
export import :execution.modules.script;
export import :execution.realm.id;
import rstd;

using namespace rstd::prelude;

export namespace vecjs {
enum class GeneratorKind { None, Sync, Async };
struct ExecutionContext {
    EnvironmentId lexical;
    Option<EnvironmentId> variable;
    PrivateEnvironment private_environment;
    bool strict{};
    GeneratorKind generator_kind{GeneratorKind::None};
    Option<ScriptOrModule> active_script{};
    Option<RealmId> realm{};

    auto duplicate() const -> ExecutionContext {
        return {lexical,
                variable,
                private_environment,
                strict,
                generator_kind,
                active_script.is_some() ? Some(ScriptOrModule(*active_script))
                                        : None<ScriptOrModule>(),
                realm};
    }
    template <class Visit> void trace(Visit &visit) const {
        visit(lexical);
        if (variable.is_some())
            visit(*variable);
    }
};
} // namespace vecjs
