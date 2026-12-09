module;
#include <rstd/macro.hpp>

export module vecjs:execution.bytecode.vm;
import :execution.bytecode.code;
import :execution.completion;
import :execution.context.data;
import :execution.environment.reference;
import :execution.interpreter.suspension;
import :parse.ast;
import rstd;

using namespace rstd::prelude;
using namespace rstd::literals;

export namespace vecjs::bytecode {

class Frame {
    const Code *code_;
    Vec<Value> values_;
    Vec<bool> initialized_;
    Vec<Reference> references_;
    usize pc_{};
    Option<ExecutionSuspension> suspension_;
    Option<Completion> received_;
    bool awaiting_yield_return_{};

    auto operand(usize depth) const -> const Value & { return values_[values_.len() - depth]; }
    auto reference() -> Reference & { return references_[references_.len() - usize(1)]; }

    void push(Value value) { values_.push(rstd::move(value)); }

    auto pop() -> Value { return values_.pop().unwrap(); }

    void replace_operands(usize count, Value value) {
        values_.truncate(values_.len() - count);
        push(rstd::move(value));
    }

    auto handle_throw(const Completion &completion) -> bool {
        if (completion.kind() != CompletionKind::Throw)
            return false;
        const auto handler = code_->handler_at(pc_ - usize(1));
        if (handler.is_none())
            return false;
        values_.truncate(code_->slots().len());
        references_.clear();
        push(*completion.value());
        pc_ = *handler;
        return true;
    }

    template <class Context> auto dispatch(Context &context) -> Result<Completion, Diagnostic> {
        const auto instructions = code_->instructions();
        const auto slots = code_->slots();
        while (pc_ < instructions.len()) {
            const auto &instruction = instructions[pc_++];
            const auto argument = instruction.operand;
            const auto span = instruction.span;
            rstd_try(context.tick(span));

            switch (instruction.op) {
            case Op::Constant:
                push(code_->constants()[argument]);
                break;
            case Op::LoadSlot:
                if (!initialized_[argument])
                    return Ok(context.uninitialized_local(slots[argument].name));
                push(values_[argument]);
                break;
            case Op::StoreSlot:
                if (!initialized_[argument])
                    return Ok(context.uninitialized_local(slots[argument].name));
                if (slots[argument].kind == SlotKind::Const)
                    return Ok(context.immutable_local(slots[argument].name));
                values_[argument] = operand(usize(1));
                break;
            case Op::InitSlot:
                if (initialized_[argument])
                    return Err(Diagnostic{DiagnosticKind::HostError, span,
                                          "bytecode slot is already initialized"_str});
                values_[argument] = pop();
                initialized_[argument] = true;
                break;
            case Op::ResetSlot:
                values_[argument] = Value{};
                initialized_[argument] = false;
                break;
            case Op::LoadThis:
            case Op::LoadNewTarget: {
                auto result =
                    rstd_try(instruction.op == Op::LoadThis ? context.load_this(span)
                                                            : context.load_new_target(span));
                if (result.abrupt())
                    return Ok(rstd::move(result));
                push(*result.value());
                break;
            }
            case Op::ResolveName: {
                const auto &name = code_->constants()[argument].as_String().value;
                auto result = rstd_try(context.resolve_name(name, span));
                if (result.is_Abrupt())
                    return Ok(rstd::move(result.as_Abrupt().completion));
                references_.push(rstd::move(result.as_Reference().value));
                break;
            }
            case Op::ResolveProperty:
                references_.push(context.property_reference(operand(usize(2)), operand(usize(1))));
                values_.truncate(values_.len() - usize(2));
                break;
            case Op::LoadReference: {
                auto result = rstd_try(context.load_reference(reference(), span));
                if (result.abrupt())
                    return Ok(rstd::move(result));
                push(*result.value());
                break;
            }
            case Op::StoreReference: {
                auto result =
                    rstd_try(context.store_reference(reference(), operand(usize(1)), span));
                if (result.abrupt())
                    return Ok(rstd::move(result));
                (void)references_.pop();
                break;
            }
            case Op::UpdateReference: {
                auto previous = rstd_try(context.load_reference(reference(), span));
                if (previous.abrupt())
                    return Ok(rstd::move(previous));
                push(*previous.value());
                auto numeric = rstd_try(context.to_numeric(operand(usize(1)), span));
                if (numeric.abrupt())
                    return Ok(rstd::move(numeric));
                auto next = context.update_numeric(*numeric.value(), (instruction.flags & 1u) != 0);
                auto stored = rstd_try(context.store_reference(reference(), next, span));
                if (stored.abrupt())
                    return Ok(rstd::move(stored));
                const bool prefix = (instruction.flags & 2u) != 0;
                replace_operands(usize(1), prefix ? rstd::move(next) : *numeric.value());
                (void)references_.pop();
                break;
            }
            case Op::LoadName:
            case Op::LoadNameForCall: {
                bool for_call = instruction.op == Op::LoadNameForCall;
                const auto &name = code_->constants()[argument].as_String().value;
                Value receiver;
                auto result =
                    rstd_try(context.load_name(name, span, for_call ? &receiver : nullptr));
                if (result.abrupt())
                    return Ok(rstd::move(result));
                push(*result.value());
                if (for_call)
                    push(rstd::move(receiver));
                break;
            }
            case Op::LoadProperty:
            case Op::LoadPropertyForCall: {
                bool for_call = instruction.op == Op::LoadPropertyForCall;
                Value receiver;
                auto result = rstd_try(context.load_property(operand(usize(2)), operand(usize(1)),
                                                             span, for_call ? &receiver : nullptr));
                if (result.abrupt())
                    return Ok(rstd::move(result));
                replace_operands(usize(2), *result.value());
                if (for_call)
                    push(rstd::move(receiver));
                break;
            }
            case Op::Call:
            case Op::CallEval:
            case Op::TailCall: {
                // Reentrant calls borrow the live operand stack until they return.
                const auto stack = values_.as_slice();
                const auto consumed = argument + usize(2);
                const auto start = stack.len() - consumed;
                const auto arguments = stack.get(start + usize(2), argument).unwrap();
                const auto &callee = stack[start];
                const auto &receiver = stack[start + usize(1)];
                if (instruction.op == Op::TailCall)
                    return context.tail_call(callee, receiver, arguments, span);
                auto result = rstd_try(instruction.op == Op::CallEval
                                           ? context.call_eval(callee, receiver, arguments, span)
                                           : context.call(callee, receiver, arguments, span));
                if (result.abrupt())
                    return Ok(rstd::move(result));
                replace_operands(consumed, *result.value());
                break;
            }
            case Op::MakeArray: {
                const auto stack = values_.as_slice();
                const auto elements = stack.get(stack.len() - argument, argument).unwrap();
                auto result = rstd_try(context.make_array(elements, span));
                if (result.abrupt())
                    return Ok(rstd::move(result));
                replace_operands(argument, *result.value());
                break;
            }
            case Op::Construct: {
                const auto stack = values_.as_slice();
                const auto consumed = argument + usize(1);
                const auto start = stack.len() - consumed;
                const auto arguments = stack.get(start + usize(1), argument).unwrap();
                auto result = rstd_try(context.construct(stack[start], arguments, span));
                if (result.abrupt())
                    return Ok(rstd::move(result));
                replace_operands(consumed, *result.value());
                break;
            }
            case Op::Drop:
                (void)pop();
                break;
            case Op::Dup:
                push(operand(usize(1)));
                break;
            case Op::Unary: {
                auto operation = static_cast<UnaryOperator>(argument.to_primitive());
                auto result = rstd_try(context.unary(operation, operand(usize(1)), span));
                if (result.abrupt())
                    return Ok(rstd::move(result));
                replace_operands(usize(1), *result.value());
                break;
            }
            case Op::Binary:
            case Op::Compound: {
                auto operation = static_cast<Punctuator>(argument.to_primitive());
                auto result = rstd_try(
                    instruction.op == Op::Binary
                        ? context.binary(operation, operand(usize(2)), operand(usize(1)), span)
                        : context.compound(operation, operand(usize(2)), operand(usize(1)), span));
                if (result.abrupt())
                    return Ok(rstd::move(result));
                replace_operands(usize(2), *result.value());
                break;
            }
            case Op::Relation: {
                const auto operation = static_cast<RelationalOperator>(argument.to_primitive());
                auto result = rstd_try(
                    context.relation(operation, operand(usize(2)), operand(usize(1)), span));
                if (result.abrupt())
                    return Ok(rstd::move(result));
                replace_operands(usize(2), *result.value());
                break;
            }
            case Op::UpdateSlot: {
                if (!initialized_[argument])
                    return Ok(context.uninitialized_local(slots[argument].name));
                auto result = rstd_try(context.to_numeric(values_[argument], span));
                if (result.abrupt())
                    return Ok(rstd::move(result));
                auto next = context.update_numeric(*result.value(), (instruction.flags & 1u) != 0);
                if (slots[argument].kind == SlotKind::Const)
                    return Ok(context.immutable_local(slots[argument].name));
                values_[argument] = next;
                bool prefix = (instruction.flags & 2u) != 0;
                push(prefix ? rstd::move(next) : *result.value());
                break;
            }
            case Op::Jump:
                pc_ = argument;
                break;
            case Op::JumpIfFalse:
                if (!pop().to_boolean())
                    pc_ = argument;
                break;
            case Op::JumpIfNullish: {
                auto condition = pop();
                if (condition.is_Null() || condition.is_Undefined())
                    pc_ = argument;
                break;
            }
            case Op::Return:
                return Ok(Completion::return_(pop()));
            case Op::Throw:
                return Ok(Completion::throw_(pop()));
            case Op::Await:
            case Op::Yield: {
                const auto kind =
                    instruction.op == Op::Await ? SuspensionKind::Await : SuspensionKind::Yield;
                suspension_ = Some(ExecutionSuspension{pop(), false, kind});
                return Ok(Completion::normal());
            }
            }
        }
        return Err(Diagnostic{DiagnosticKind::HostError,
                              {},
                              "bytecode execution ran past the final instruction"_str});
    }

  public:
    explicit Frame(const Code &code)
        : code_(&code), values_(Vec<Value>::with_capacity(code.slots().len() + code.max_stack())),
          initialized_(Vec<bool>::with_capacity(code.slots().len())),
          references_(Vec<Reference>::with_capacity(code.max_references())) {
        for (const auto &slot : code.slots()) {
            push(Value{});
            initialized_.push(slot.kind == SlotKind::Parameter || slot.kind == SlotKind::Var);
        }
    }
    Frame(const Frame &) = delete;
    auto operator=(const Frame &) -> Frame & = delete;
    Frame(Frame &&) = default;
    auto operator=(Frame &&) -> Frame & = default;

    void set_parameter(usize slot, Value value) {
        rstd_assert(code_->slots()[slot].kind == SlotKind::Parameter);
        values_[slot] = rstd::move(value);
    }

    auto span() const -> Span {
        return code_->instructions()[pc_ == usize{} ? usize{} : pc_ - usize(1)].span;
    }
    auto suspended() const -> bool { return suspension_.is_some(); }
    auto suspension() const -> ExecutionSuspension { return *suspension_; }
    void resume(Completion completion) {
        rstd_assert(suspended() && received_.is_none());
        suspension_ = None();
        received_ = Some(rstd::move(completion));
    }

    template <class V, class E> void trace(V &value, E &environment) const {
        for (const auto &slot : values_)
            value(slot);
        for (const auto &reference : references_)
            reference.trace(value, environment);
        if (suspension_.is_some())
            value(suspension_->value);
        if (received_.is_some())
            received_->trace(value);
    }

    template <class Context> auto run(Context &context) -> Result<Completion, Diagnostic> {
        rstd_assert(!suspended());
        if (received_.is_some()) {
            auto received = received_.take().unwrap();
            const bool awaited_return = awaiting_yield_return_;
            awaiting_yield_return_ = false;
            if (!received.abrupt()) {
                auto value = received.value().is_some() ? *received.value() : Value{};
                if (awaited_return)
                    return Ok(Completion::return_(rstd::move(value)));
                push(rstd::move(value));
            } else if (received.kind() == CompletionKind::Return && !awaited_return &&
                       code_->suspension_mode() == SuspensionMode::AsyncGenerator &&
                       code_->instructions()[pc_ - usize(1)].op == Op::Yield) {
                suspension_ =
                    Some(ExecutionSuspension{*received.value(), false, SuspensionKind::Await});
                awaiting_yield_return_ = true;
                return Ok(Completion::normal());
            } else if (!handle_throw(received)) {
                return Ok(rstd::move(received));
            }
        }
        for (;;) {
            auto result = dispatch(context);
            if (result.is_err()) {
                auto error = result.unwrap_err();
                error.set_source(code_->source());
                return Err(rstd::move(error));
            }
            auto completion = result.unwrap();
            if (!handle_throw(completion))
                return Ok(rstd::move(completion));
        }
    }
};

class Execution {
    rstd::rc::Rc<Code> code_;
    Frame frame_;
    ExecutionContext context_;
    bool script_body_;
    bool started_{};

  public:
    Execution(rstd::rc::Rc<Code> code, ExecutionContext context, bool script_body = false)
        : code_(rstd::move(code)), frame_(*code_), context_(rstd::move(context)),
          script_body_(script_body) {}

    auto context() const -> const ExecutionContext & { return context_; }
    auto span() const -> Span { return frame_.span(); }
    auto source() const -> const Source & { return code_->source(); }
    auto script_body() const -> bool { return script_body_; }
    auto started() const -> bool { return started_; }
    auto suspended() const -> bool { return frame_.suspended(); }
    auto suspension() const -> ExecutionSuspension { return frame_.suspension(); }
    void resume(Completion completion) { frame_.resume(rstd::move(completion)); }
    void set_parameter(usize slot, Value value) { frame_.set_parameter(slot, rstd::move(value)); }

    template <class V, class E> void trace(V &value, E &environment) const {
        frame_.trace(value, environment);
        context_.trace(environment);
    }

    template <class Context> auto run(Context &context) -> Result<Completion, Diagnostic> {
        started_ = true;
        return frame_.run(context);
    }
};

} // namespace vecjs::bytecode
