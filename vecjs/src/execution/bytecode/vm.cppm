module;
#include <rstd/enum.hpp>
#include <rstd/macro.hpp>

export module vecjs:execution.bytecode.vm;
import :execution.bytecode.code;
import :execution.completion;
import :execution.context.data;
import :execution.environment.reference;
import :execution.interpreter.request;
import :execution.interpreter.suspension;
import :core.array.iterator.record;
import :parse.ast;
import rstd;

using namespace rstd::prelude;
using namespace rstd::literals;

export namespace vecjs::bytecode {

class Frame {
    struct Destination {
        usize pc;
        unsigned slot;
    };
    struct PendingExit {
        const ExceptionHandler *region;
        Completion completion;
        Option<Destination> destination;
    };
    struct LoopIterator {
        IteratorRecordData record;
        Option<Value> current;
        bool asynchronous;
    };
    struct IteratorAwait {
        usize slot;
        usize done;
        bool closing;
    };
    class Delegation {
        RSTD_ENUM(Delegation, (Sync, (IteratorRecordData data;)),
                  (Async, (AsyncIteratorDelegationData data;)))
    };

    const Code *code_;
    Vec<Value> values_;
    Vec<bool> initialized_;
    Vec<Reference> references_;
    Vec<PendingExit> pending_exits_;
    Vec<Option<LoopIterator>> iterators_;
    Vec<EnvironmentId> scopes_;
    Option<EnvironmentId> outer_scope_;
    usize pc_{};
    Option<ExecutionSuspension> suspension_;
    Option<Completion> received_;
    Option<Delegation> delegation_;
    Option<IteratorAwait> iterator_await_;
    Option<BindingRequest> binding_;
    Option<Completion> binding_result_;
    bool awaiting_yield_return_{};

    auto operand(usize depth) const -> const Value & { return values_[values_.len() - depth]; }
    auto reference() -> Reference & { return references_[references_.len() - usize(1)]; }

    void push(Value value) { values_.push(rstd::move(value)); }

    auto pop() -> Value { return values_.pop().unwrap(); }

    void replace_operands(usize count, Value value) {
        values_.truncate(values_.len() - count);
        push(rstd::move(value));
    }

    auto pending_exit() -> PendingExit & { return pending_exits_[pending_exits_.len() - usize(1)]; }

    template <class Context> void restore_scope(Context &context) {
        context.set_lexical(scopes_.is_empty() ? *outer_scope_ : scopes_[scopes_.len() - usize(1)]);
    }
    template <class Context> void jump(Context &context, usize target) {
        if (!scopes_.is_empty()) {
            auto depth = usize(code_->instructions()[target].scope_depth);
            if (depth < scopes_.len()) {
                scopes_.truncate(depth);
                restore_scope(context);
            }
        }
        pc_ = target;
    }

    template <class Context>
    auto finish_iterator_step(Context &context, usize slot, usize done, Completion result)
        -> Completion {
        auto &iterator = iterators_[slot];
        if (result.abrupt() || result.value().is_none()) {
            iterator = None();
            if (result.abrupt())
                return result;
            jump(context, done);
        } else {
            iterator->current = Some(Value(*result.value()));
        }
        return Completion::normal();
    }
    void finish_iterator_close(usize slot, Completion closed) {
        iterators_[slot] = None();
        auto &pending = pending_exit();
        if (closed.abrupt())
            pending.destination = None();
        pending.completion = rstd::move(closed);
    }
    void await_iterator(IteratorAwait action, Value value) {
        iterator_await_ = Some(rstd::move(action));
        suspension_ = Some(ExecutionSuspension{rstd::move(value), false, SuspensionKind::Await});
    }

    template <class Context>
    auto resume_iterator(Context &context, Completion received, Span span)
        -> Result<Completion, Diagnostic> {
        auto action = iterator_await_.take().unwrap();
        if (action.closing) {
            finish_iterator_close(action.slot,
                                  context.finish_async_iterator_close(
                                      rstd::move(received), rstd::move(pending_exit().completion)));
            return Ok(Completion::normal());
        }
        if (!received.abrupt())
            received = rstd_try(context.async_iterator_value(*received.value(), span));
        return Ok(finish_iterator_step(context, action.slot, action.done, rstd::move(received)));
    }

    template <class Context>
    auto transfer(Context &context, Completion &completion,
                  Option<Destination> destination = None()) -> bool {
        if (!completion.abrupt() && destination.is_none())
            return false;
        const auto target = destination.is_some() ? Some(usize(destination->pc)) : None<usize>();
        const auto *handler = code_->transfer_handler(
            pc_ - usize(1), completion.kind() == CompletionKind::Throw, target);
        if (!handler && destination.is_none())
            return false;
        const auto next_pc = handler ? handler->target : destination->pc;
        while (!pending_exits_.is_empty() &&
               !pending_exits_[pending_exits_.len() - usize(1)].region->in_finally(next_pc))
            pending_exits_.pop();
        values_.truncate(code_->slots().len());
        references_.clear();
        if (handler && handler->is_finally()) {
            pending_exits_.push(
                PendingExit{handler, rstd::move(completion), rstd::move(destination)});
        } else if (handler) {
            push(*completion.value());
        } else if (destination->slot != 0) {
            values_[usize(destination->slot - 1)] = *completion.value();
        }
        jump(context, next_pc);
        return true;
    }

    template <class Context>
    auto advance_delegation(Context &context, Completion received, Span span)
        -> Result<Completion, Diagnostic> {
        const bool sync = delegation_->is_Sync();
        auto result = rstd_try(
            sync ? context.delegate(delegation_->as_Sync().data, rstd::move(received), span)
                 : context.delegate(delegation_->as_Async().data, rstd::move(received), span));
        if (result.is_Complete()) {
            delegation_ = None();
            auto completion = rstd::move(result.as_Complete().completion);
            if (completion.abrupt())
                return Ok(rstd::move(completion));
            push(completion.value().is_some() ? *completion.value() : Value{});
        } else if (result.is_Await()) {
            suspension_ =
                Some(ExecutionSuspension{result.as_Await().value, false, SuspensionKind::Await});
        } else {
            suspension_ = Some(ExecutionSuspension{result.as_Yield().result, sync});
        }
        return Ok(Completion::normal());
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
                jump(context, argument);
                break;
            case Op::JumpIfFalse:
                if (!pop().to_boolean())
                    jump(context, argument);
                break;
            case Op::JumpIfNullish: {
                auto condition = pop();
                if (condition.is_Null() || condition.is_Undefined())
                    jump(context, argument);
                break;
            }
            case Op::Leave: {
                auto completion = Completion::normal(pop());
                transfer(context, completion, Some(Destination{argument, instruction.flags}));
                break;
            }
            case Op::EndFinally: {
                if (pending_exits_.is_empty() ||
                    pending_exits_[pending_exits_.len() - usize(1)].region->finally_end != pc_)
                    return Err(Diagnostic{DiagnosticKind::HostError, span,
                                          "no pending completion for EndFinally"_str});
                auto pending = pending_exits_.pop().unwrap();
                if (!pending.destination.is_some())
                    return Ok(rstd::move(pending.completion));
                transfer(context, pending.completion, rstd::move(pending.destination));
                break;
            }
            case Op::IteratorOpen: {
                auto &iterator = iterators_[argument];
                if (iterator.is_some())
                    return Err(Diagnostic{DiagnosticKind::HostError, span,
                                          "bytecode iterator slot is occupied"_str});
                const bool async = instruction.flags != 0;
                auto acquired = rstd_try(context.get_iterator(operand(usize(1)), async, span));
                if (acquired.is_Abrupt())
                    return Ok(rstd::move(acquired.as_Abrupt().completion));
                iterator =
                    Some(LoopIterator{rstd::move(acquired.as_Iterator().record), None(), async});
                (void)pop();
                break;
            }
            case Op::IteratorStep: {
                const auto slot = usize(instruction.flags);
                auto &iterator = iterators_[slot];
                if (iterator.is_none() || iterator->current.is_some())
                    return Err(Diagnostic{DiagnosticKind::HostError, span,
                                          "bytecode iterator is not ready to advance"_str});
                const bool async = iterator->asynchronous;
                auto step = rstd_try(async ? context.async_iterator_next(iterator->record, span)
                                           : context.iterator_step(iterator->record, span));
                if (async && !step.abrupt()) {
                    await_iterator(IteratorAwait{slot, argument, false}, *step.value());
                    return Ok(Completion::normal());
                }
                auto result = finish_iterator_step(context, slot, argument, rstd::move(step));
                if (result.abrupt())
                    return Ok(rstd::move(result));
                break;
            }
            case Op::IteratorValue: {
                auto &iterator = iterators_[argument];
                if (iterator.is_none() || iterator->current.is_none())
                    return Err(Diagnostic{DiagnosticKind::HostError, span,
                                          "bytecode iterator has no current value"_str});
                push(iterator->current.take().unwrap());
                break;
            }
            case Op::IteratorClose: {
                auto &iterator = iterators_[argument];
                if (iterator.is_none())
                    break;
                if (pending_exits_.is_empty())
                    return Err(Diagnostic{DiagnosticKind::HostError, span,
                                          "bytecode iterator close has no pending completion"_str});
                if (iterator->asynchronous) {
                    auto closing = rstd_try(context.close_async_iterator(iterator->record, span));
                    if (!closing.abrupt() && closing.value().is_some()) {
                        await_iterator(IteratorAwait{argument, {}, true}, *closing.value());
                        return Ok(Completion::normal());
                    }
                    finish_iterator_close(
                        argument, context.finish_async_iterator_close(
                                      rstd::move(closing), rstd::move(pending_exit().completion)));
                } else {
                    auto closed = rstd_try(context.close_iterator(
                        iterator->record, rstd::move(pending_exit().completion), span));
                    finish_iterator_close(argument, rstd::move(closed));
                }
                break;
            }
            case Op::EnterScope:
            case Op::EnterCatch: {
                if (outer_scope_.is_none())
                    outer_scope_ = Some(context.snapshot().lexical);
                auto environment = instruction.op == Op::EnterScope
                                       ? context.enter_scope(code_->script(), ScopeId{argument},
                                                             instruction.flags != 0)
                                       : context.enter_catch(code_->script(), PatternId{argument});
                scopes_.push(rstd::move(environment));
                break;
            }
            case Op::ExitScope:
                (void)scopes_.pop();
                restore_scope(context);
                break;
            case Op::NextIteration:
                scopes_[scopes_.len() - usize(1)] =
                    context.next_iteration(code_->script(), ScopeId{argument});
                break;
            case Op::BindPattern:
                binding_ = Some(BindingRequest{code_->script(), PatternId{argument},
                                               context.snapshot(), pop(), instruction.flags != 0});
                return Ok(Completion::normal());
            case Op::CreateClosure: {
                Option<JsString> name;
                if (instruction.flags != 0)
                    name = Some(JsString(
                        code_->constants()[usize(instruction.flags - 1)].as_String().value));
                auto closure =
                    rstd_try(context.create_closure(code_->script(), ExpressionId{argument}, name));
                push(*closure.value());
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
            case Op::YieldStar: {
                const bool async = code_->suspension_mode() == SuspensionMode::AsyncGenerator;
                auto iterator = rstd_try(context.get_iterator(operand(usize(1)), async, span));
                if (iterator.is_Abrupt())
                    return Ok(rstd::move(iterator.as_Abrupt().completion));
                auto record = rstd::move(iterator.as_Iterator().record);
                delegation_ =
                    Some(async ? Delegation::Async(AsyncIteratorDelegationData{rstd::move(record)})
                               : Delegation::Sync(rstd::move(record)));
                (void)pop();
                auto completion =
                    rstd_try(advance_delegation(context, Completion::normal(Value{}), span));
                if (completion.abrupt() || suspended())
                    return Ok(rstd::move(completion));
                break;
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
          references_(Vec<Reference>::with_capacity(code.max_references())),
          iterators_(Vec<Option<LoopIterator>>::with_capacity(code.iterator_slots())) {
        for (const auto &slot : code.slots()) {
            push(Value{});
            initialized_.push(slot.kind == SlotKind::Parameter || slot.kind == SlotKind::Var);
        }
        for (usize i{}; i < code.iterator_slots(); ++i)
            iterators_.push(None());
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
    auto has_binding() const -> bool { return binding_.is_some(); }
    auto take_binding() -> BindingRequest { return binding_.take().unwrap(); }
    void resume_binding(Completion result) { binding_result_ = Some(rstd::move(result)); }

    template <class V, class E> void trace(V &value, E &environment) const {
        for (const auto &slot : values_)
            value(slot);
        for (const auto &reference : references_)
            reference.trace(value, environment);
        for (const auto &pending : pending_exits_)
            pending.completion.trace(value);
        for (const auto &iterator : iterators_) {
            if (iterator.is_none())
                continue;
            iterator->record.trace(value);
            if (iterator->current.is_some())
                value(*iterator->current);
        }
        if (suspension_.is_some())
            value(suspension_->value);
        if (received_.is_some())
            received_->trace(value);
        if (delegation_.is_some()) {
            if (delegation_->is_Sync())
                delegation_->as_Sync().data.trace(value);
            else
                delegation_->as_Async().data.trace(value);
        }
        if (outer_scope_.is_some())
            environment(*outer_scope_);
        for (auto scope : scopes_)
            environment(scope);
        if (binding_.is_some())
            binding_->trace(value, environment);
        if (binding_result_.is_some())
            binding_result_->trace(value);
    }

  private:
    template <class Context> auto run_frame(Context &context) -> Result<Completion, Diagnostic> {
        rstd_assert(!suspended() && !has_binding());
        if (!scopes_.is_empty())
            restore_scope(context);
        if (binding_result_.is_some()) {
            auto completion = binding_result_.take().unwrap();
            if (completion.abrupt() && !transfer(context, completion))
                return Ok(rstd::move(completion));
        }
        if (received_.is_some()) {
            auto received = received_.take().unwrap();
            if (iterator_await_.is_some()) {
                rstd_try(context.tick(span()));
                auto completion = rstd_try(resume_iterator(context, rstd::move(received), span()));
                if (completion.abrupt() && !transfer(context, completion))
                    return Ok(rstd::move(completion));
            } else if (delegation_.is_some()) {
                rstd_try(context.tick(span()));
                auto completion =
                    rstd_try(advance_delegation(context, rstd::move(received), span()));
                if ((completion.abrupt() && !transfer(context, completion)) || suspended())
                    return Ok(rstd::move(completion));
            } else {
                const bool awaited_return = awaiting_yield_return_;
                awaiting_yield_return_ = false;
                if (!received.abrupt()) {
                    auto value = received.value().is_some() ? *received.value() : Value{};
                    if (awaited_return) {
                        auto completion = Completion::return_(rstd::move(value));
                        if (!transfer(context, completion))
                            return Ok(rstd::move(completion));
                    } else {
                        push(rstd::move(value));
                    }
                } else if (received.kind() == CompletionKind::Return && !awaited_return &&
                           code_->suspension_mode() == SuspensionMode::AsyncGenerator &&
                           code_->instructions()[pc_ - usize(1)].op == Op::Yield) {
                    suspension_ =
                        Some(ExecutionSuspension{*received.value(), false, SuspensionKind::Await});
                    awaiting_yield_return_ = true;
                    return Ok(Completion::normal());
                } else if (!transfer(context, received)) {
                    return Ok(rstd::move(received));
                }
            }
        }
        for (;;) {
            auto completion = rstd_try(dispatch(context));
            if (!transfer(context, completion))
                return Ok(rstd::move(completion));
        }
    }

  public:
    template <class Context> auto run(Context &context) -> Result<Completion, Diagnostic> {
        auto result = run_frame(context);
        if (result.is_err()) {
            auto error = result.unwrap_err();
            error.set_source(code_->source());
            return Err(rstd::move(error));
        }
        return result;
    }
};

class Execution {
    rstd::rc::Rc<Code> code_;
    Frame frame_;
    ExecutionContext context_;
    bool script_body_;
    bool started_{};
    bool resuming_{};

  public:
    Execution(rstd::rc::Rc<Code> code, ExecutionContext context, bool script_body = false)
        : code_(rstd::move(code)), frame_(*code_), context_(rstd::move(context)),
          script_body_(script_body) {}

    auto context() const -> const ExecutionContext & { return context_; }
    auto span() const -> Span { return frame_.span(); }
    auto source() const -> const Source & { return code_->source(); }
    auto script_body() const -> bool { return script_body_; }
    auto started() const -> bool { return started_; }
    auto resuming() const -> bool { return resuming_; }
    auto suspended() const -> bool { return frame_.suspended(); }
    auto suspension() const -> ExecutionSuspension { return frame_.suspension(); }
    void resume(Completion completion) {
        resuming_ = true;
        frame_.resume(rstd::move(completion));
    }
    auto has_binding() const -> bool { return frame_.has_binding(); }
    auto take_binding() -> BindingRequest { return frame_.take_binding(); }
    void resume_binding(Completion completion) { frame_.resume_binding(rstd::move(completion)); }
    void set_parameter(usize slot, Value value) { frame_.set_parameter(slot, rstd::move(value)); }

    template <class V, class E> void trace(V &value, E &environment) const {
        frame_.trace(value, environment);
        context_.trace(environment);
    }

    template <class Context> auto run(Context &context) -> Result<Completion, Diagnostic> {
        started_ = true;
        resuming_ = false;
        return frame_.run(context);
    }
};

} // namespace vecjs::bytecode
