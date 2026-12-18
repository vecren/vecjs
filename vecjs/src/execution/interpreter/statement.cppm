module;
#include <rstd/macro.hpp>

export module vecjs:execution.interpreter.statement;
export import :execution.interpreter.request;

export import :execution.completion;
export import :execution.context.data;
export import :execution.enumeration.state;
export import :core.array.iterator.record;
export import :execution.interpreter.suspension;
import rstd;

using namespace rstd::prelude;
using namespace rstd::literals;

export namespace vecjs {
class StatementExecution {
    enum class Position {
        Enter,
        ClassAfter,
        ExportDefaultAfter,
        VariableNext,
        VariableAfter,
        ResourceValue,
        Dispose,
        AwaitDispose,
        ForInBound,
        ForOfBound,
        CatchBound,
        ListNext,
        ListAfter,
        PassThrough,
        EmptyAfter,
        LoopTest,
        LoopTestAfter,
        IfTest,
        ReturnAfter,
        ReturnAwait,
        ThrowAfter,
        ForSource,
        WithValue,
        SwitchValue,
        SwitchMatch,
        LoopAfter,
        ForInitAfter,
        ForTest,
        ForTestAfter,
        ForAfter,
        ForUpdate,
        ForUpdateAfter,
        ForInSetup,
        ForInNext,
        ForInBind,
        ForInAfter,
        ForOfSetup,
        ForOfNext,
        ForOfAwaitNext,
        ForOfAwaitClose,
        ForOfBind,
        ForOfAfter,
        ForOfDisposed,
        WithEnter,
        SwitchEnter,
        SwitchTest,
        SwitchBody,
        SwitchAfter,
        TryAfter,
        CatchAfter,
        FinallyAfter,
        LabelAfter
    };
    struct Frame {
        Option<StatementId> statement;
        Position position{Position::Enter};
        EnvironmentId environment;
        Vec<StatementId> body;
        Vec<JsString> labels;
        usize index;
        Option<usize> fallback;
        Value value;
        Value input;
        Completion pending{Completion::normal()};
        PropertyEnumerationState enumeration;
        Option<IteratorRecordData> iterator;
        Value resources;
        bool async_resources{};
    };
    Script script_;
    Option<FunctionId> function_;
    ExecutionContext context_;
    Vec<Frame> frames_;
    Completion result_{Completion::normal()};
    Option<Diagnostic> failure_;
    Option<ExecutionSuspension> suspension_;
    Option<ExpressionRequest> request_;
    Option<BindingRequest> binding_request_;
    Option<ClassRequest> class_request_;
    OperandResult operand_{OperandResult::Value(Value{})};
    bool waiting_{};
    unsigned statement_depth_{};
    bool running_{};
    bool consumed_{};

    StatementExecution(Script script, ExecutionContext context, slice<StatementId> body,
                       Option<FunctionId> function = None())
        : script_(rstd::move(script)), function_(function), context_(rstd::move(context)) {
        push_list(body, context_.lexical,
                  function ? &script_.scope(script_.function(*function).scope)
                           : &script_.global_scope());
    }
    void push_list(slice<StatementId> body, EnvironmentId environment,
                   const ScopeInfo *scope = nullptr) {
        Frame frame{
            .statement = None(), .position = Position::ListNext, .environment = environment};
        if (scope) {
            auto kind = scope->resource_kind();
            frame.async_resources = kind && *kind == DeclarationKind::AwaitUsing;
        }
        for (auto statement : body)
            frame.body.push(StatementId(statement));
        frames_.push(rstd::move(frame));
    }
    void push_statement(StatementId statement, EnvironmentId environment,
                        slice<JsString> labels = {}) {
        Frame frame{.statement = Some(statement), .environment = environment};
        for (const auto &label : labels)
            frame.labels.push(JsString(label));
        frames_.push(rstd::move(frame));
        ++statement_depth_;
    }
    template <class Context> void finish(Context &context, Completion result) {
        result_ = rstd::move(result);
        auto &current = frames_[frames_.len() - usize(1)];
        if (!current.resources.is_Undefined()) {
            current.position = Position::Dispose;
            return;
        }
        auto roots = context.retain(*this);
        auto frame = frames_.pop().unwrap();
        context.set_lexical(frame.environment);
        if (frame.statement.is_some())
            --statement_depth_;
    }
    template <class Context>
    void evaluate(Context &context, ExpressionId expression, Position after,
                  ExpressionMode mode = ExpressionMode::Value, Option<JsString> name = None()) {
        rstd_assert(!waiting_);
        frames_[frames_.len() - usize(1)].position = after;
        request_ = Some(ExpressionRequest{script_, expression, context.snapshot(), mode,
                                          rstd::move(name), function_});
        result_ = Completion::normal();
        operand_ = OperandResult::Value(Value{});
        waiting_ = true;
    }
    template <class Context>
    void bind(Context &context, PatternId pattern, Value value, bool initialize, Position after,
              Option<ExpressionId> source = None()) {
        rstd_assert(!waiting_);
        frames_[frames_.len() - usize(1)].position = after;
        binding_request_ = Some(BindingRequest{script_, pattern, context.snapshot(),
                                               rstd::move(value), initialize, rstd::move(source)});
        result_ = Completion::normal();
        operand_ = OperandResult::Value(Value{});
        waiting_ = true;
    }
    template <class Context>
    void bind_for(Context &context, ScopeId scope, const ForBinding &binding, Value value,
                  Position after) {
        bool initialize =
            binding.is_Declaration() && binding.as_Declaration().kind != DeclarationKind::Var;
        if (initialize)
            context.enter_scope(script_, scope, false);
        auto pattern = binding.is_Declaration() ? binding.as_Declaration().pattern
                                                : binding.as_Assignment().pattern;
        bind(context, pattern, rstd::move(value), initialize, after);
    }
    static auto continues(const Completion &result, slice<JsString> labels) -> bool {
        if (!result.abrupt())
            return true;
        if (result.kind() != CompletionKind::Continue)
            return false;
        if (result.target().is_none())
            return true;
        for (const auto &label : labels)
            if (label == *result.target())
                return true;
        return false;
    }
    static auto breakable(Completion result, Value value) -> Completion {
        result = rstd::move(result).update_empty(rstd::move(value));
        if (result.kind() == CompletionKind::Break && result.target().is_none())
            return Completion::normal(*result.value());
        return result;
    }
    template <class Context> void finish_try(Context &context, Frame &frame) {
        const auto &attempt = script_.statement(*frame.statement).data.as_Try();
        context.set_lexical(frame.environment);
        if (attempt.finalizer.is_some()) {
            frame.pending = rstd::move(result_);
            frame.position = Position::FinallyAfter;
            push_statement(*attempt.finalizer, context.lexical());
        } else
            finish(context, rstd::move(result_).update_empty(Value{}));
    }
    auto span() const -> Span {
        const auto &frame = frames_[frames_.len() - usize(1)];
        if (frame.statement.is_some())
            return script_.statement(*frame.statement).span;
        if (frame.index < frame.body.len())
            return script_.statement(frame.body[frame.index]).span;
        if (!frame.body.is_empty())
            return script_.statement(frame.body[frame.body.len() - usize(1)]).span;
        return {};
    }
    template <class Context> auto advance(Context &context) -> Result<rstd::empty, Diagnostic> {
        auto &frame = frames_[frames_.len() - usize(1)];
        auto location = span();
        switch (frame.position) {
        case Position::Dispose:
        case Position::AwaitDispose: {
            auto closed = rstd_try(context.dispose_resources(frame.resources, result_, location));
            if (!closed.abrupt() && closed.value()) {
                if (frame.position == Position::Dispose)
                    frame.pending = rstd::move(result_);
                frame.position = Position::AwaitDispose;
                suspension_ = Some(ExecutionSuspension{rstd::move(closed).take_value(), false,
                                                       SuspensionKind::Await});
                break;
            }
            frame.resources = Value{};
            if (closed.abrupt())
                result_ = rstd::move(closed);
            else if (frame.position == Position::AwaitDispose)
                result_ = rstd::move(frame.pending);
            if (frame.statement && script_.statement(*frame.statement).data.is_ForOf())
                frame.position = Position::ForOfDisposed;
            else
                finish(context, rstd::move(result_));
            break;
        }
        case Position::ListNext:
            if (frame.index == frame.body.len())
                finish(context, rstd::move(frame.pending));
            else {
                auto next = frame.body[frame.index++];
                frame.position = Position::ListAfter;
                push_statement(next, context.lexical());
            }
            break;
        case Position::ListAfter:
            if (frame.pending.value().is_some())
                result_ = rstd::move(result_).update_empty(*frame.pending.value());
            frame.pending = rstd::move(result_);
            if (frame.pending.abrupt())
                finish(context, rstd::move(frame.pending));
            else
                frame.position = Position::ListNext;
            break;
        case Position::PassThrough:
            finish(context, rstd::move(result_));
            break;
        case Position::EmptyAfter:
            finish(context, rstd::move(result_).update_empty(Value{}));
            break;
        case Position::LoopTest:
            evaluate(context, script_.statement(*frame.statement).data.as_Loop().test,
                     Position::LoopTestAfter);
            break;
        case Position::LoopTestAfter:
            if (result_.abrupt())
                finish(context, rstd::move(result_));
            else if (!result_.value()->to_boolean())
                finish(context, Completion::normal(frame.value));
            else {
                frame.position = Position::LoopAfter;
                push_statement(script_.statement(*frame.statement).data.as_Loop().body,
                               context.lexical());
            }
            break;
        case Position::IfTest: {
            const auto &branch = script_.statement(*frame.statement).data.as_If();
            if (result_.abrupt())
                finish(context, rstd::move(result_));
            else {
                frame.position = Position::EmptyAfter;
                if (result_.value()->to_boolean())
                    push_statement(branch.consequent, context.lexical());
                else if (branch.alternate.is_some())
                    push_statement(*branch.alternate, context.lexical());
                else
                    finish(context, Completion::normal(Value{}));
            }
            break;
        }
        case Position::ReturnAfter:
            if (!result_.abrupt() && context_.generator_kind == GeneratorKind::Async) {
                suspension_ =
                    Some(ExecutionSuspension{*result_.value(), false, SuspensionKind::Await});
                frame.position = Position::ReturnAwait;
                break;
            }
            [[fallthrough]];
        case Position::ReturnAwait:
            finish(context,
                   result_.abrupt() ? rstd::move(result_) : Completion::return_(*result_.value()));
            break;
        case Position::ThrowAfter:
            finish(context,
                   result_.abrupt() ? rstd::move(result_) : Completion::throw_(*result_.value()));
            break;
        case Position::ForSource: {
            context.set_lexical(frame.environment);
            if (operand_.is_Reference()) {
                const auto &data = script_.statement(*frame.statement).data;
                auto expression =
                    data.is_ForIn() ? data.as_ForIn().object : data.as_ForOf().iterable;
                result_ = rstd_try(context.get(operand_, script_.expression(expression).span));
            }
            operand_ = OperandResult::Value(Value{});
            if (result_.abrupt())
                finish(context, rstd::move(result_));
            else {
                frame.input = *result_.value();
                frame.position = script_.statement(*frame.statement).data.is_ForIn()
                                     ? Position::ForInSetup
                                     : Position::ForOfSetup;
            }
            break;
        }
        case Position::WithValue:
        case Position::SwitchValue:
            if (result_.abrupt())
                finish(context, rstd::move(result_));
            else {
                frame.input = *result_.value();
                frame.position = frame.position == Position::WithValue ? Position::WithEnter
                                                                       : Position::SwitchEnter;
            }
            break;
        case Position::LoopAfter:
            if (!continues(result_, frame.labels.as_slice()))
                finish(context, breakable(rstd::move(result_), frame.value));
            else {
                if (result_.value().is_some())
                    frame.value = *result_.value();
                frame.position = Position::LoopTest;
            }
            break;
        case Position::ForInitAfter: {
            const auto &loop = script_.statement(*frame.statement).data.as_For();
            if (result_.abrupt())
                finish(context, rstd::move(result_));
            else {
                if (loop.per_iteration)
                    context.next_iteration(script_, loop.scope);
                frame.position = Position::ForTest;
            }
            break;
        }
        case Position::ForTest: {
            const auto &loop = script_.statement(*frame.statement).data.as_For();
            if (loop.test.is_some())
                evaluate(context, *loop.test, Position::ForTestAfter);
            else {
                result_ = Completion::normal(Value::Boolean(true));
                frame.position = Position::ForTestAfter;
            }
            break;
        }
        case Position::ForTestAfter:
            if (result_.abrupt())
                finish(context, rstd::move(result_));
            else if (!result_.value()->to_boolean())
                finish(context, Completion::normal(frame.value));
            else {
                frame.position = Position::ForAfter;
                push_statement(script_.statement(*frame.statement).data.as_For().body,
                               context.lexical());
            }
            break;
        case Position::ForAfter: {
            const auto &loop = script_.statement(*frame.statement).data.as_For();
            if (!continues(result_, frame.labels.as_slice()))
                finish(context, breakable(rstd::move(result_), frame.value));
            else {
                if (result_.value().is_some())
                    frame.value = *result_.value();
                if (loop.per_iteration)
                    context.next_iteration(script_, loop.scope);
                frame.position = Position::ForUpdate;
            }
            break;
        }
        case Position::ForUpdate: {
            const auto &loop = script_.statement(*frame.statement).data.as_For();
            if (loop.update.is_some())
                evaluate(context, *loop.update, Position::ForUpdateAfter);
            else
                frame.position = Position::ForTest;
            break;
        }
        case Position::ForUpdateAfter:
            if (result_.abrupt())
                finish(context, rstd::move(result_));
            else
                frame.position = Position::ForTest;
            break;
        case Position::ForInSetup: {
            if (frame.input.is_Null() || frame.input.is_Undefined())
                finish(context, Completion::normal(Value{}));
            else {
                auto object = rstd_try(context.to_object(frame.input, location));
                if (object.abrupt())
                    finish(context, rstd::move(object));
                else {
                    frame.enumeration = PropertyEnumerationState(object.value()->as_Object().id);
                    frame.input = Value{};
                    frame.position = Position::ForInNext;
                }
            }
            break;
        }
        case Position::ForInNext: {
            auto next = rstd_try(context.enumerate(frame.enumeration, location));
            if (next.is_Abrupt())
                finish(context, rstd::move(next.as_Abrupt().value));
            else if (next.is_Done())
                finish(context, Completion::normal(frame.value));
            else if (next.is_Key()) {
                frame.input = Value::String(next.as_Key().name);
                frame.position = Position::ForInBind;
            }
            break;
        }
        case Position::ForInBind: {
            const auto &loop = script_.statement(*frame.statement).data.as_ForIn();
            bind_for(context, loop.scope, loop.binding, frame.input, Position::ForInBound);
            frame.input = Value{};
            break;
        }
        case Position::ForInBound:
            if (result_.abrupt())
                finish(context, rstd::move(result_));
            else {
                frame.position = Position::ForInAfter;
                push_statement(script_.statement(*frame.statement).data.as_ForIn().body,
                               context.lexical());
            }
            break;
        case Position::ForInAfter:
            context.set_lexical(frame.environment);
            if (!continues(result_, frame.labels.as_slice()))
                finish(context, breakable(rstd::move(result_), frame.value));
            else {
                if (result_.value().is_some())
                    frame.value = *result_.value();
                frame.position = Position::ForInNext;
            }
            break;
        case Position::ForOfSetup: {
            auto acquired =
                rstd_try(script_.statement(*frame.statement).data.as_ForOf().asynchronous
                             ? context.get_async_iterator(frame.input, location)
                             : context.get_iterator(frame.input, location));
            if (acquired.is_Abrupt())
                finish(context, rstd::move(acquired.as_Abrupt().completion));
            else {
                frame.iterator = Some(rstd::move(acquired.as_Iterator().record));
                frame.input = Value{};
                frame.position = Position::ForOfNext;
            }
            break;
        }
        case Position::ForOfNext: {
            if (script_.statement(*frame.statement).data.as_ForOf().asynchronous) {
                auto next = rstd_try(context.async_iterator_next(*frame.iterator, location));
                if (next.abrupt())
                    finish(context, rstd::move(next));
                else {
                    suspension_ =
                        Some(ExecutionSuspension{*next.value(), false, SuspensionKind::Await});
                    frame.position = Position::ForOfAwaitNext;
                }
                break;
            }
            auto next = rstd_try(context.iterator_step(*frame.iterator, location));
            if (next.abrupt())
                finish(context, rstd::move(next));
            else if (next.value().is_none())
                finish(context, Completion::normal(frame.value));
            else {
                frame.input = *next.value();
                frame.position = Position::ForOfBind;
            }
            break;
        }
        case Position::ForOfAwaitNext: {
            if (result_.abrupt()) {
                finish(context, rstd::move(result_));
                break;
            }
            auto next = rstd_try(context.async_iterator_value(*result_.value(), location));
            if (next.abrupt())
                finish(context, rstd::move(next));
            else if (next.value().is_none())
                finish(context, Completion::normal(frame.value));
            else {
                frame.input = *next.value();
                frame.position = Position::ForOfBind;
            }
            break;
        }
        case Position::ForOfAwaitClose: {
            auto closed =
                context.finish_async_iterator_close(rstd::move(result_), rstd::move(frame.pending));
            finish(context, breakable(rstd::move(closed), frame.value));
            break;
        }
        case Position::ForOfBind: {
            const auto &loop = script_.statement(*frame.statement).data.as_ForOf();
            if (loop.binding.is_Declaration() &&
                is_resource_binding(loop.binding.as_Declaration().kind)) {
                const auto &binding = loop.binding.as_Declaration();
                context.enter_scope(script_, loop.scope, false);
                frame.async_resources = binding.kind == DeclarationKind::AwaitUsing;
                auto registered = rstd_try(context.add_resource(frame.resources, frame.input,
                                                                frame.async_resources,
                                                                frame.async_resources, location));
                if (registered.abrupt()) {
                    result_ = rstd::move(registered);
                    frame.position = Position::ForOfAfter;
                } else {
                    bind(context, binding.pattern, frame.input, true, Position::ForOfBound);
                }
            } else {
                bind_for(context, loop.scope, loop.binding, frame.input, Position::ForOfBound);
            }
            frame.input = Value{};
            break;
        }
        case Position::ForOfBound:
            frame.position = Position::ForOfAfter;
            if (!result_.abrupt())
                push_statement(script_.statement(*frame.statement).data.as_ForOf().body,
                               context.lexical());
            break;
        case Position::ForOfAfter:
            if (!frame.resources.is_Undefined()) {
                frame.position = Position::Dispose;
                break;
            }
            [[fallthrough]];
        case Position::ForOfDisposed:
            context.set_lexical(frame.environment);
            if (!continues(result_, frame.labels.as_slice())) {
                auto status = rstd::move(result_).update_empty(frame.value);
                if (script_.statement(*frame.statement).data.as_ForOf().asynchronous) {
                    frame.pending = rstd::move(status);
                    auto closing =
                        rstd_try(context.close_async_iterator(*frame.iterator, location));
                    if (!closing.abrupt() && closing.value().is_some()) {
                        suspension_ = Some(
                            ExecutionSuspension{*closing.value(), false, SuspensionKind::Await});
                        frame.position = Position::ForOfAwaitClose;
                    } else {
                        auto closed = context.finish_async_iterator_close(
                            rstd::move(closing), rstd::move(frame.pending));
                        finish(context, breakable(rstd::move(closed), frame.value));
                    }
                    break;
                }
                auto closed =
                    rstd_try(context.close_iterator(*frame.iterator, rstd::move(status), location));
                finish(context, breakable(rstd::move(closed), frame.value));
            } else {
                if (result_.value().is_some())
                    frame.value = *result_.value();
                frame.position = Position::ForOfNext;
            }
            break;
        case Position::WithEnter: {
            const auto &with = script_.statement(*frame.statement).data.as_With();
            auto entered = rstd_try(context.enter_with(frame.input, location));
            frame.input = Value{};
            if (entered.abrupt())
                finish(context, rstd::move(entered));
            else {
                frame.position = Position::EmptyAfter;
                push_statement(with.body, context.lexical());
            }
            break;
        }
        case Position::SwitchEnter: {
            const auto &selection = script_.statement(*frame.statement).data.as_Switch();
            context.enter_scope(script_, selection.scope, true);
            frame.position = Position::SwitchTest;
            break;
        }
        case Position::SwitchTest: {
            const auto &selection = script_.statement(*frame.statement).data.as_Switch();
            if (frame.index == selection.clauses.len()) {
                if (frame.fallback.is_some())
                    frame.index = *frame.fallback;
                frame.input = Value{};
                frame.position = Position::SwitchBody;
            } else {
                const auto &clause = selection.clauses[frame.index];
                if (clause.test.is_none()) {
                    frame.fallback = Some(usize(frame.index));
                    ++frame.index;
                } else {
                    evaluate(context, *clause.test, Position::SwitchMatch);
                }
            }
            break;
        }
        case Position::SwitchMatch:
            if (result_.abrupt())
                finish(context, rstd::move(result_));
            else if (strict_equal(frame.input, *result_.value())) {
                frame.input = Value{};
                frame.position = Position::SwitchBody;
            } else {
                ++frame.index;
                frame.position = Position::SwitchTest;
            }
            break;
        case Position::SwitchBody: {
            const auto &selection = script_.statement(*frame.statement).data.as_Switch();
            if (frame.index == selection.clauses.len())
                finish(context, Completion::normal(frame.value));
            else {
                frame.position = Position::SwitchAfter;
                push_list(selection.clauses[frame.index].body.as_slice(), context.lexical());
            }
            break;
        }
        case Position::SwitchAfter:
            result_ = rstd::move(result_).update_empty(frame.value);
            if (result_.abrupt())
                finish(context, breakable(rstd::move(result_), frame.value));
            else {
                frame.value = *result_.value();
                ++frame.index;
                frame.position = Position::SwitchBody;
            }
            break;
        case Position::TryAfter: {
            const auto &attempt = script_.statement(*frame.statement).data.as_Try();
            if (result_.kind() == CompletionKind::Throw && attempt.handler.is_some()) {
                const auto &handler = *attempt.handler;
                if (handler.parameter.is_some()) {
                    context.enter_catch(script_, handler);
                    bind(context, *handler.parameter, *result_.value(), true, Position::CatchBound);
                } else {
                    result_ = Completion::normal();
                    frame.position = Position::CatchAfter;
                    push_statement(handler.body, context.lexical());
                }
            } else
                finish_try(context, frame);
            break;
        }
        case Position::CatchBound:
            frame.position = Position::CatchAfter;
            if (!result_.abrupt())
                push_statement(script_.statement(*frame.statement).data.as_Try().handler->body,
                               context.lexical());
            break;
        case Position::CatchAfter:
            finish_try(context, frame);
            break;
        case Position::FinallyAfter:
            if (!result_.abrupt())
                result_ = rstd::move(frame.pending);
            finish(context, rstd::move(result_).update_empty(Value{}));
            break;
        case Position::LabelAfter: {
            const auto &label = script_.statement(*frame.statement).data.as_Label();
            if (result_.kind() == CompletionKind::Break && result_.target().is_some() &&
                *result_.target() == label.name)
                result_ = result_.value().is_some() ? Completion::normal(*result_.value())
                                                    : Completion::normal();
            finish(context, rstd::move(result_));
            break;
        }
        case Position::VariableNext: {
            const auto &variable = script_.statement(*frame.statement).data.as_Variable();
            if (frame.index == variable.declarations.len())
                finish(context, Completion::normal());
            else {
                const auto &declaration = variable.declarations[frame.index];
                if (variable.kind == DeclarationKind::Var && declaration.initializer.is_none())
                    ++frame.index;
                else if (is_resource_binding(variable.kind))
                    evaluate(context, *declaration.initializer, Position::ResourceValue,
                             ExpressionMode::Value,
                             Some(JsString(*script_.binding_identifier(declaration.pattern))));
                else
                    bind(context, declaration.pattern, Value{},
                         variable.kind != DeclarationKind::Var, Position::VariableAfter,
                         declaration.initializer);
            }
            break;
        }
        case Position::ResourceValue: {
            const auto &variable = script_.statement(*frame.statement).data.as_Variable();
            const auto &declaration = variable.declarations[frame.index];
            auto &owner = frames_[frames_.len() - usize(2)];
            if (!result_.abrupt())
                result_ = rstd_try(context.add_resource(
                    owner.resources, *result_.value(), owner.async_resources,
                    variable.kind == DeclarationKind::AwaitUsing, declaration.span));
            if (result_.abrupt())
                finish(context, rstd::move(result_));
            else
                bind(context, declaration.pattern, *result_.value(), true, Position::VariableAfter);
            break;
        }
        case Position::VariableAfter:
            if (result_.abrupt())
                finish(context, rstd::move(result_));
            else {
                ++frame.index;
                frame.position = Position::VariableNext;
            }
            break;
        case Position::ClassAfter:
            if (result_.abrupt())
                finish(context, rstd::move(result_));
            else {
                const auto &info = script_.class_info(
                    script_.statement(*frame.statement).data.as_Class().definition);
                context.initialize_class_binding(context.lexical(), *info.name, *result_.value());
                finish(context, Completion::normal());
            }
            break;
        case Position::ExportDefaultAfter:
            if (result_.abrupt())
                finish(context, rstd::move(result_));
            else {
                context.initialize_class_binding(context.lexical(), default_export_binding_name(),
                                                 *result_.value());
                finish(context, Completion::normal());
            }
            break;
        case Position::Enter: {
            const auto &data = script_.statement(*frame.statement).data;
            switch (data.tag()) {
            case StatementData::Tag::Class:
                frame.position = Position::ClassAfter;
                class_request_ =
                    Some(ClassRequest{script_, data.as_Class().definition, context.snapshot()});
                result_ = Completion::normal();
                waiting_ = true;
                break;
            case StatementData::Tag::Variable:
                frame.position = Position::VariableNext;
                break;
            case StatementData::Tag::Block: {
                const auto &block = data.as_Block();
                context.enter_scope(script_, block.scope, true);
                frame.position = Position::PassThrough;
                push_list(block.body.as_slice(), context.lexical(), &script_.scope(block.scope));
                break;
            }
            case StatementData::Tag::With:
                evaluate(context, data.as_With().object, Position::WithValue);
                break;
            case StatementData::Tag::If:
                evaluate(context, data.as_If().test, Position::IfTest);
                break;
            case StatementData::Tag::Expression:
                evaluate(context, data.as_Expression().expression, Position::PassThrough);
                break;
            case StatementData::Tag::ExportDefault:
                evaluate(context, data.as_ExportDefault().expression, Position::ExportDefaultAfter,
                         ExpressionMode::Value, Some(JsString::from_utf8("default"_str)));
                break;
            case StatementData::Tag::Return:
                if (data.as_Return().value.is_some())
                    evaluate(context, *data.as_Return().value, Position::ReturnAfter);
                else
                    finish(context, Completion::return_(Value{}));
                break;
            case StatementData::Tag::Throw:
                evaluate(context, data.as_Throw().value, Position::ThrowAfter);
                break;
            case StatementData::Tag::Loop: {
                const auto &loop = data.as_Loop();
                if (loop.do_first) {
                    frame.position = Position::LoopAfter;
                    push_statement(loop.body, context.lexical());
                } else
                    frame.position = Position::LoopTest;
                break;
            }
            case StatementData::Tag::For: {
                const auto &loop = data.as_For();
                context.enter_scope(script_, loop.scope, false);
                auto kind = script_.scope(loop.scope).resource_kind();
                frame.async_resources = kind && *kind == DeclarationKind::AwaitUsing;
                frame.position = Position::ForInitAfter;
                if (loop.initializer.is_some())
                    push_statement(*loop.initializer, context.lexical());
                else
                    result_ = Completion::normal();
                break;
            }
            case StatementData::Tag::ForIn:
                context.enter_for_head(script_, data.as_ForIn().scope);
                evaluate(context, data.as_ForIn().object, Position::ForSource,
                         ExpressionMode::Operand);
                break;
            case StatementData::Tag::ForOf:
                context.enter_for_head(script_, data.as_ForOf().scope);
                evaluate(context, data.as_ForOf().iterable, Position::ForSource,
                         ExpressionMode::Operand);
                break;
            case StatementData::Tag::Switch:
                evaluate(context, data.as_Switch().value, Position::SwitchValue);
                break;
            case StatementData::Tag::Try:
                frame.position = Position::TryAfter;
                push_statement(data.as_Try().body, context.lexical());
                break;
            case StatementData::Tag::Label:
                frame.labels.push(JsString(data.as_Label().name));
                frame.position = Position::LabelAfter;
                push_statement(data.as_Label().body, context.lexical(), frame.labels.as_slice());
                break;
            default: {
                auto result = rstd_try(context.atomic(script_, *frame.statement));
                finish(context, rstd::move(result));
                break;
            }
            }
            break;
        }
        }
        return Ok(rstd::empty{});
    }

    void fail(Diagnostic error) {
        error.set_source(script_.source());
        failure_ = Some(rstd::move(error));
        frames_ = Vec<Frame>{};
        suspension_ = None();
        request_ = None();
        binding_request_ = None();
        class_request_ = None();
        waiting_ = false;
        result_ = Completion::normal();
        operand_ = OperandResult::Value(Value{});
        statement_depth_ = 0;
    }

    void clear_moved() {
        frames_ = Vec<Frame>{};
        result_ = Completion::normal();
        failure_ = None();
        suspension_ = None();
        request_ = None();
        binding_request_ = None();
        class_request_ = None();
        operand_ = OperandResult::Value(Value{});
        waiting_ = false;
        statement_depth_ = 0;
        consumed_ = true;
    }

  public:
    static auto script(Script script, ExecutionContext context) -> StatementExecution {
        auto body = script.statements();
        return StatementExecution(rstd::move(script), rstd::move(context), body);
    }
    static auto function(Script script, FunctionId function, ExecutionContext context)
        -> StatementExecution {
        auto body = script.function(function).body.as_slice();
        return StatementExecution(rstd::move(script), rstd::move(context), body, Some(function));
    }
    StatementExecution(StatementExecution &&other)
        : script_(rstd::move(other.script_)), function_(other.function_),
          context_(rstd::move(other.context_)), frames_(rstd::move(other.frames_)),
          result_(rstd::move(other.result_)), failure_(rstd::move(other.failure_)),
          suspension_(rstd::move(other.suspension_)), request_(rstd::move(other.request_)),
          binding_request_(rstd::move(other.binding_request_)),
          class_request_(rstd::move(other.class_request_)), operand_(rstd::move(other.operand_)),
          waiting_(other.waiting_), statement_depth_(other.statement_depth_),
          consumed_(other.consumed_) {
        rstd_assert(!other.running_);
        other.clear_moved();
    }
    auto operator=(StatementExecution &&other) -> StatementExecution & {
        rstd_assert(!running_ && !other.running_);
        if (this != &other) {
            script_ = rstd::move(other.script_);
            function_ = other.function_;
            context_ = rstd::move(other.context_);
            frames_ = rstd::move(other.frames_);
            result_ = rstd::move(other.result_);
            failure_ = rstd::move(other.failure_);
            suspension_ = rstd::move(other.suspension_);
            request_ = rstd::move(other.request_);
            binding_request_ = rstd::move(other.binding_request_);
            class_request_ = rstd::move(other.class_request_);
            operand_ = rstd::move(other.operand_);
            waiting_ = other.waiting_;
            statement_depth_ = other.statement_depth_;
            consumed_ = other.consumed_;
            other.clear_moved();
        }
        return *this;
    }
    auto suspended() const -> bool { return suspension_.is_some(); }
    auto suspension() const -> ExecutionSuspension {
        rstd_assert(suspended() && !running_);
        return *suspension_;
    }
    void resume(Completion received) {
        rstd_assert(suspended() && !running_ && received.value().is_some());
        rstd_assert(received.kind() == CompletionKind::Normal ||
                    received.kind() == CompletionKind::Throw);
        suspension_ = None();
        result_ = rstd::move(received);
    }
    auto logical_depth() const -> unsigned { return statement_depth_; }
    auto has_class() const -> bool { return class_request_.is_some(); }
    auto take_class() -> ClassRequest {
        rstd_assert(waiting_ && class_request_.is_some() && !running_);
        auto request = rstd::move(*class_request_);
        class_request_ = None();
        return request;
    }
    void resume_class(Completion result) {
        rstd_assert(waiting_ && class_request_.is_none() && !running_);
        waiting_ = false;
        result_ = rstd::move(result);
    }
    auto has_binding() const -> bool { return binding_request_.is_some(); }
    auto take_binding() -> BindingRequest {
        rstd_assert(waiting_ && binding_request_.is_some() && !running_);
        auto request = rstd::move(*binding_request_);
        binding_request_ = None();
        return request;
    }
    void resume_binding(Completion result) {
        rstd_assert(waiting_ && binding_request_.is_none() && !running_);
        waiting_ = false;
        result_ = rstd::move(result);
    }
    auto has_expression() const -> bool { return request_.is_some(); }
    auto waiting() const -> bool { return waiting_; }
    auto take_expression() -> ExpressionRequest {
        rstd_assert(waiting_ && request_.is_some() && !running_);
        auto result = rstd::move(*request_);
        request_ = None();
        return result;
    }
    void resume_expression(OperandResult result) {
        rstd_assert(waiting_ && request_.is_none() && !running_);
        waiting_ = false;
        if (result.is_Reference())
            operand_ = rstd::move(result);
        else {
            result_ = result.is_Abrupt() ? rstd::move(result.as_Abrupt().completion)
                                         : Completion::normal(result.as_Value().value);
            operand_ = OperandResult::Value(Value{});
        }
    }
    void reject_expression(Diagnostic error) {
        rstd_assert(waiting_ && request_.is_none() && !running_);
        fail(rstd::move(error));
    }
    auto completed() const -> bool { return frames_.is_empty() && failure_.is_none(); }
    auto failed() const -> bool { return failure_.is_some(); }
    auto completion() const -> const Completion & {
        rstd_assert(completed() && !consumed_);
        return result_;
    }
    auto take_completion() && -> Completion {
        rstd_assert(completed() && !consumed_);
        consumed_ = true;
        auto result = rstd::move(result_);
        result_ = Completion::normal();
        return result;
    }
    template <class VisitValue, class VisitEnvironment>
    void trace(VisitValue &value, VisitEnvironment &environment) const {
        if (!frames_.is_empty())
            context_.trace(environment);
        result_.trace(value);
        if (suspension_.is_some())
            value(suspension_->value);
        operand_.trace(value, environment);
        if (request_.is_some())
            request_->trace(value, environment);
        if (binding_request_.is_some())
            binding_request_->trace(value, environment);
        if (class_request_.is_some())
            class_request_->trace(value, environment);
        for (const auto &frame : frames_) {
            environment(frame.environment);
            value(frame.value);
            value(frame.input);
            value(frame.resources);
            frame.pending.trace(value);
            frame.enumeration.trace(value);
            if (frame.iterator.is_some())
                frame.iterator->trace(value);
        }
    }
    template <class Context>
    auto step(Context &context, unsigned outer_depth = 0) -> Result<bool, Diagnostic> {
        if (failure_.is_some())
            return Err(Diagnostic(*failure_));
        if (frames_.is_empty())
            return Ok(true);
        if (running_)
            return Err(Diagnostic{DiagnosticKind::ResourceLimit, span(),
                                  "statement execution is already running"_str});
        if (waiting_ || suspended())
            return Ok(false);
        running_ = true;
        auto work = [&]() -> Result<rstd::empty, Diagnostic> {
            auto roots = context.retain(*this);
            if (statement_depth_ > 0xffffffffu - outer_depth)
                return Err(Diagnostic{DiagnosticKind::ResourceLimit, span(),
                                      "execution depth exceeded"_str});
            auto active =
                rstd_try(context.activate(context_, outer_depth + statement_depth_, span()));
            rstd_try(context.tick(span()));
            rstd_try(advance(context));
            context_ = context.snapshot();
            return Ok(rstd::empty{});
        }();
        running_ = false;
        if (work.is_err()) {
            auto error = work.unwrap_err();
            error.set_source(script_.source());
            fail(Diagnostic(error));
            return Err(rstd::move(error));
        }
        return Ok(frames_.is_empty());
    }
};
} // namespace vecjs
