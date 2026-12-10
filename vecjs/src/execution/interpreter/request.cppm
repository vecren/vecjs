module;
#include <rstd/enum.hpp>

export module vecjs:execution.interpreter.request;
export import :parse.ast;
export import :execution.environment.reference;
export import :execution.context.data;
export import :execution.completion;
export import :parse.source;
export import :execution.realm.id;
import rstd;
using namespace rstd::prelude;

export namespace vecjs {
enum class ExpressionMode { Value, Operand };
struct ExpressionRequest {
    Script script;
    ExpressionId expression;
    ExecutionContext context;
    ExpressionMode mode{ExpressionMode::Value};
    Option<JsString> name{};
    Option<FunctionId> function{};
    template <class V, class E> void trace(V &, E &environment) const {
        context.trace(environment);
    }
};
struct BindingRequest {
    Script script;
    PatternId pattern;
    ExecutionContext context;
    Value value;
    bool initialize{};
    Option<ExpressionId> source{};
    Option<ExpressionId> initializer{};
    template <class V, class E> void trace(V &visit, E &environment) const {
        visit(value);
        context.trace(environment);
    }
};
struct ClassRequest {
    Script script;
    ClassId definition;
    ExecutionContext context;
    Option<JsString> name{};
    template <class V, class E> void trace(V &, E &environment) const {
        context.trace(environment);
    }
};
struct CallView {
    Value callee;
    Value receiver;
    slice<Value> arguments;
    Span span;
    RealmId caller_realm;

    template <class V, class E> void trace(V &value, E &) const {
        value(callee);
        value(receiver);
        for (const auto &argument : arguments)
            value(argument);
    }
};
struct CallRequest {
    Value callee;
    Value receiver;
    Vec<Value> arguments;
    Span span;
    Option<RealmId> caller_realm{};
    auto view(RealmId fallback_realm) const -> CallView {
        return {callee, receiver, arguments.as_slice(), span,
                caller_realm.is_some() ? *caller_realm : fallback_realm};
    }
    template <class V> void trace(V &value) const {
        value(callee);
        value(receiver);
        for (const auto &argument : arguments)
            value(argument);
    }
    template <class V, class E> void trace(V &value, E &) const { trace(value); }
};
class CallPreparation {
    RSTD_ENUM(CallPreparation, (Call, (CallRequest value;)), (Abrupt, (Completion value;)))
};
} // namespace vecjs
