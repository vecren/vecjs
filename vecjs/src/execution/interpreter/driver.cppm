module;
#include <rstd/enum.hpp>
#include <rstd/macro.hpp>

export module vecjs:execution.interpreter.driver;
export import :execution.interpreter.statement;
export import :execution.interpreter.expression;
export import :execution.interpreter.binding;
export import :execution.interpreter.class_;
import :execution.bytecode.vm;
import rstd;
using namespace rstd::prelude;
using namespace rstd::literals;

export namespace vecjs {
class InterpreterExecution {
    class State {
        RSTD_ENUM(State, (Statement, (StatementExecution value;)),
                  (Expression, (ExpressionExecution value;)), (Binding, (BindingExecution value;)),
                  (Class, (ClassExecution value;)), (Bytecode, (bytecode::Execution value;)))
    };
    struct Frame {
        State state;
        unsigned outer_depth{};

        explicit Frame(bytecode::Execution &&execution)
            : state(State::Bytecode(rstd::move(execution))) {}
        explicit Frame(StatementExecution &&execution)
            : state(State::Statement(rstd::move(execution))) {}
        explicit Frame(ExpressionExecution &&execution, unsigned depth = 0)
            : state(State::Expression(rstd::move(execution))), outer_depth(depth) {}
        explicit Frame(BindingExecution &&execution, unsigned depth = 0)
            : state(State::Binding(rstd::move(execution))), outer_depth(depth) {}
        explicit Frame(ClassExecution &&execution, unsigned depth = 0)
            : state(State::Class(rstd::move(execution))), outer_depth(depth) {}
    };
    Vec<Frame> frames_;
    Completion completion_{Completion::normal()};
    OperandResult operand_{OperandResult::Value(Value{})};
    Option<CallRequest> tail_call_;
    Option<Diagnostic> failure_;
    bool statements_{};
    bool consumed_{};
    bool running_{};

    void push_expression(ExpressionRequest request, unsigned depth) {
        frames_.emplace_back(ExpressionExecution(rstd::move(request.script), request.expression,
                                                 rstd::move(request.context), request.mode,
                                                 rstd::move(request.name), request.function),
                             depth);
    }
    void push_binding(BindingRequest request, unsigned depth) {
        frames_.emplace_back(BindingExecution(rstd::move(request)), depth);
    }
    void push_class(ClassRequest request, unsigned depth) {
        frames_.emplace_back(ClassExecution(rstd::move(request)), depth);
    }
    void discard_top() { frames_.truncate(frames_.len() - usize(1)); }
    auto push_bytecode_request(bytecode::Execution &state, unsigned depth) -> bool {
        if (state.has_binding())
            push_binding(state.take_binding(), depth);
        else if (state.has_class())
            push_class(state.take_class(), depth);
        else
            return false;
        return true;
    }

    template <class Context> auto advance(Context &context) -> Result<rstd::empty, Diagnostic> {
        auto &frame = frames_[frames_.len() - usize(1)];
        if (frame.state.is_Bytecode()) {
            auto &state = frame.state.as_Bytecode().value;
            if constexpr (requires { context.advance_bytecode(state); }) {
                auto result = rstd_try(context.advance_bytecode(state));
                if (!push_bytecode_request(state, frame.outer_depth) && !state.suspended()) {
                    completion_ = rstd::move(result);
                    rstd_assert(frames_.len() == usize(1));
                    discard_top();
                }
            } else
                return Err(Diagnostic{
                    DiagnosticKind::HostError, {}, "execution context cannot resume bytecode"_str});
        } else if (frame.state.is_Statement()) {
            auto &state = frame.state.as_Statement().value;
            if (rstd_try(state.step(context, frame.outer_depth))) {
                completion_ = rstd::move(state).take_completion();
                rstd_assert(frames_.len() == usize(1));
                discard_top();
            } else if (state.has_expression()) {
                auto depth = frame.outer_depth + state.logical_depth();
                push_expression(state.take_expression(), depth);
            } else if (state.has_binding()) {
                auto depth = frame.outer_depth + state.logical_depth();
                push_binding(state.take_binding(), depth);
            } else if (state.has_class()) {
                auto depth = frame.outer_depth + state.logical_depth();
                push_class(state.take_class(), depth);
            }
        } else if (frame.state.is_Expression()) {
            auto &state = frame.state.as_Expression().value;
            if (rstd_try(state.step(context, frame.outer_depth))) {
                if (state.has_tail_call()) {
                    tail_call_ = Some(state.take_tail_call());
                    frames_ = Vec<Frame>{};
                    completion_ = Completion::normal();
                    operand_ = OperandResult::Value(Value{});
                    return Ok(rstd::empty{});
                }
                auto result = rstd::move(state).take_result();
                discard_top();
                if (frames_.is_empty())
                    operand_ = rstd::move(result);
                else {
                    auto &parent = frames_[frames_.len() - usize(1)].state;
                    if (parent.is_Statement())
                        parent.as_Statement().value.resume_expression(rstd::move(result));
                    else if (parent.is_Binding())
                        parent.as_Binding().value.resume_expression(rstd::move(result));
                    else
                        parent.as_Class().value.resume_expression(rstd::move(result));
                }
            } else if (state.has_binding()) {
                auto depth = frame.outer_depth + state.logical_depth();
                push_binding(state.take_binding(), depth);
            } else if (state.has_class()) {
                auto depth = frame.outer_depth + state.logical_depth();
                push_class(state.take_class(), depth);
            }
        } else if (frame.state.is_Binding()) {
            auto &state = frame.state.as_Binding().value;
            if (rstd_try(state.step(context, frame.outer_depth))) {
                auto result = rstd::move(state).take_completion();
                discard_top();
                if (frames_.is_empty())
                    completion_ = rstd::move(result);
                else {
                    auto &parent = frames_[frames_.len() - usize(1)].state;
                    if (parent.is_Statement())
                        parent.as_Statement().value.resume_binding(rstd::move(result));
                    else if (parent.is_Bytecode())
                        parent.as_Bytecode().value.resume_binding(rstd::move(result));
                    else
                        parent.as_Expression().value.resume_binding(rstd::move(result));
                }
            } else if (state.has_expression()) {
                auto depth = frame.outer_depth + state.logical_depth();
                push_expression(state.take_expression(), depth);
            }
        } else {
            auto &state = frame.state.as_Class().value;
            if (rstd_try(state.step(context, frame.outer_depth))) {
                auto result = rstd::move(state).take_completion();
                discard_top();
                if (frames_.is_empty())
                    completion_ = rstd::move(result);
                else {
                    auto &parent = frames_[frames_.len() - usize(1)].state;
                    if (parent.is_Statement())
                        parent.as_Statement().value.resume_class(rstd::move(result));
                    else if (parent.is_Bytecode())
                        parent.as_Bytecode().value.resume_class(rstd::move(result));
                    else
                        parent.as_Expression().value.resume_class(rstd::move(result));
                }
            } else if (state.has_expression()) {
                auto depth = frame.outer_depth + state.logical_depth();
                push_expression(state.take_expression(), depth);
            }
        }
        return Ok(rstd::empty{});
    }

  public:
    explicit InterpreterExecution(bytecode::Execution state) : statements_(true) {
        frames_.emplace_back(rstd::move(state));
        push_bytecode_request(frames_[usize()].state.as_Bytecode().value, 0);
    }
    explicit InterpreterExecution(ClassExecution state) : statements_(true) {
        frames_.emplace_back(rstd::move(state));
    }
    explicit InterpreterExecution(StatementExecution state) : statements_(true) {
        frames_.emplace_back(rstd::move(state));
    }
    explicit InterpreterExecution(BindingExecution state) : statements_(true) {
        frames_.emplace_back(rstd::move(state));
    }
    explicit InterpreterExecution(ExpressionExecution state) {
        frames_.emplace_back(rstd::move(state));
    }
    InterpreterExecution(InterpreterExecution &&other)
        : frames_(rstd::move(other.frames_)), completion_(rstd::move(other.completion_)),
          operand_(rstd::move(other.operand_)), tail_call_(rstd::move(other.tail_call_)),
          failure_(rstd::move(other.failure_)), statements_(other.statements_),
          consumed_(other.consumed_) {
        rstd_assert(!other.running_);
        other.tail_call_ = None();
        other.completion_ = Completion::normal();
        other.operand_ = OperandResult::Value(Value{});
        other.failure_ = None();
        other.consumed_ = true;
    }
    auto operator=(InterpreterExecution &&other) -> InterpreterExecution & {
        rstd_assert(!running_ && !other.running_);
        if (this != &other) {
            frames_ = rstd::move(other.frames_);
            completion_ = rstd::move(other.completion_);
            operand_ = rstd::move(other.operand_);
            tail_call_ = rstd::move(other.tail_call_);
            other.tail_call_ = None();
            failure_ = rstd::move(other.failure_);
            statements_ = other.statements_;
            consumed_ = other.consumed_;
            other.completion_ = Completion::normal();
            other.operand_ = OperandResult::Value(Value{});
            other.failure_ = None();
            other.consumed_ = true;
        }
        return *this;
    }
    auto returns_completion() const -> bool { return statements_; }
    auto suspended() const -> bool {
        if (frames_.is_empty())
            return false;
        const auto &state = frames_[frames_.len() - usize(1)].state;
        if (state.is_Bytecode())
            return state.as_Bytecode().value.suspended();
        return state.is_Expression()
                   ? state.as_Expression().value.suspended()
                   : state.is_Statement() && state.as_Statement().value.suspended();
    }
    auto suspension() const -> ExecutionSuspension {
        rstd_assert(suspended() && !running_);
        const auto &state = frames_[frames_.len() - usize(1)].state;
        if (state.is_Bytecode())
            return state.as_Bytecode().value.suspension();
        return state.is_Expression() ? state.as_Expression().value.suspension()
                                     : state.as_Statement().value.suspension();
    }
    void resume(Completion received) {
        rstd_assert(suspended() && !running_);
        auto &state = frames_[frames_.len() - usize(1)].state;
        if (state.is_Bytecode())
            state.as_Bytecode().value.resume(rstd::move(received));
        else if (state.is_Expression())
            state.as_Expression().value.resume(rstd::move(received));
        else
            state.as_Statement().value.resume(rstd::move(received));
    }
    auto has_tail_call() const -> bool { return tail_call_.is_some(); }
    auto take_tail_call() -> CallRequest {
        rstd_assert(has_tail_call() && !running_);
        auto request = rstd::move(*tail_call_);
        tail_call_ = None();
        consumed_ = true;
        return request;
    }
    auto completed() const -> bool {
        return frames_.is_empty() && failure_.is_none() && !has_tail_call();
    }
    auto failed() const -> bool { return failure_.is_some(); }
    auto completion() const -> const Completion & {
        rstd_assert(statements_ && completed() && !consumed_);
        return completion_;
    }
    auto operand() const -> const OperandResult & {
        rstd_assert(!statements_ && completed() && !consumed_);
        return operand_;
    }
    auto take_completion() && -> Completion {
        rstd_assert(statements_ && completed() && !consumed_);
        consumed_ = true;
        auto result = rstd::move(completion_);
        completion_ = Completion::normal();
        return result;
    }
    auto take_operand() && -> OperandResult {
        rstd_assert(!statements_ && completed() && !consumed_);
        consumed_ = true;
        auto result = rstd::move(operand_);
        operand_ = OperandResult::Value(Value{});
        return result;
    }
    template <class Visit> void visit_owned_symbols(Visit &visit) const {
        auto value = [&](const Value &edge) {
            if (edge.is_Symbol())
                visit(edge.as_Symbol().value);
        };
        auto environment = [](EnvironmentId) {};
        trace(value, environment);
    }

  private:
    template <class V, class E> void trace_prefix(usize count, V &value, E &environment) const {
        if (tail_call_.is_some())
            tail_call_->trace(value);
        completion_.trace(value);
        operand_.trace(value, environment);
        for (usize i{}; i < count; ++i) {
            const auto &frame = frames_[i];
            if (frame.state.is_Statement())
                frame.state.as_Statement().value.trace(value, environment);
            else if (frame.state.is_Expression())
                frame.state.as_Expression().value.trace(value, environment);
            else if (frame.state.is_Binding())
                frame.state.as_Binding().value.trace(value, environment);
            else if (frame.state.is_Class())
                frame.state.as_Class().value.trace(value, environment);
            else
                frame.state.as_Bytecode().value.trace(value, environment);
        }
    }
    struct FrameRoots {
        const InterpreterExecution &owner;
        usize count;
        template <class V, class E> void trace(V &value, E &environment) const {
            owner.trace_prefix(count, value, environment);
        }
    };

  public:
    template <class V, class E> void trace(V &value, E &environment) const {
        trace_prefix(frames_.len(), value, environment);
    }
    template <class Context> auto step(Context &context) -> Result<bool, Diagnostic> {
        if (failure_.is_some())
            return Err(Diagnostic(*failure_));
        if (frames_.is_empty())
            return Ok(true);
        if (running_)
            return Err(Diagnostic{
                DiagnosticKind::ResourceLimit, {}, "interpreter execution is already running"_str});
        if (suspended())
            return Ok(false);
        running_ = true;
        auto result = [&]() -> Result<rstd::empty, Diagnostic> {
            if (frames_[frames_.len() - usize(1)].state.is_Bytecode())
                return advance(context);
            FrameRoots frames{*this, frames_.len()};
            auto roots = [&] {
                if constexpr (requires { context.retain_frames(frames); })
                    return context.retain_frames(frames);
                else
                    return context.retain(*this);
            }();
            if constexpr (requires { context.collect_if_needed(); })
                context.collect_if_needed();
            // The top frame takes its own snapshot before mutating. Only its callers stay parked.
            --frames.count;
            return advance(context);
        }();
        running_ = false;
        if (result.is_err()) {
            auto error = result.unwrap_err();
            failure_ = Some(Diagnostic(error));
            frames_ = Vec<Frame>{};
            completion_ = Completion::normal();
            operand_ = OperandResult::Value(Value{});
            return Err(rstd::move(error));
        }
        return Ok(frames_.is_empty());
    }
};
} // namespace vecjs
