module;
#include <rstd/enum.hpp>
#include <rstd/macro.hpp>

export module vecjs:execution.bytecode.vm;
import :execution.bytecode.code;
import :execution.completion;
import :execution.context.data;
import :execution.environment.reference;
import :execution.enumeration.state;
import :execution.interpreter.request;
import :execution.interpreter.suspension;
import :execution.operators.number;
import :execution.operators.string;
import :execution.operators.strict;
import :core.array.iterator.record;
import :core.object;
import :parse.ast;
import rstd;

using ::alloc::boxed::Box;
using namespace rstd::prelude;
using namespace rstd::literals;

export namespace vecjs::bytecode {

enum class BindingLoad { Miss, Value, Property };
enum class SlotCall { Miss, Returned, Thrown, Linked };

class Frame {
    class SavedReference {
        RSTD_ENUM(SavedReference, (Binding, (BindingTarget target; usize index;)),
                  (Named, (ObjectId base; usize index;)), (Indexed, (ObjectId base; double key;)),
                  (Full, (Reference value;)))

      public:
        template <class V, class E> void trace(V &value, E &environment) const {
            if (is_Binding())
                as_Binding().target.trace(value, environment);
            else if (is_Named())
                value(Value::Object(as_Named().base));
            else if (is_Indexed())
                value(Value::Object(as_Indexed().base));
            else
                as_Full().value.trace(value, environment);
        }
    };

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
        bool asynchronous;
    };
    class LoopSource {
        RSTD_ENUM(LoopSource, (Iterator, (LoopIterator data;)),
                  (Enumeration, (PropertyEnumerationState state;)))
    };
    struct LoopIteration {
        LoopSource source;
        Option<Value> current;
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
    struct Continuation {
        Option<ExecutionSuspension> suspension;
        Option<Completion> received;
        Option<Delegation> delegation;
        Option<IteratorAwait> iterator_await;
        Option<BindingRequest> binding;
        Option<Completion> binding_result;
        Option<ClassRequest> class_request;
        Option<Completion> class_result;
        bool awaiting_yield_return{};
        bool awaiting_disposal{};
        // The last block is a weak handle. Only active scopes belong to the root set.
        usize block_entry{};
        EnvironmentId block{};

        template <class V, class E> void trace(V &value, E &environment) const {
            if (suspension.is_some())
                value(suspension->value);
            if (received.is_some())
                received->trace(value);
            if (delegation.is_some()) {
                if (delegation->is_Sync())
                    delegation->as_Sync().data.trace(value);
                else
                    delegation->as_Async().data.trace(value);
            }
            if (binding.is_some())
                binding->trace(value, environment);
            if (binding_result.is_some())
                binding_result->trace(value);
            if (class_request.is_some())
                class_request->trace(value, environment);
            if (class_result.is_some())
                class_result->trace(value);
        }
    };

    const Code *code_;
    Vec<Value> values_;
    usize value_limit_;
    usize stack_top_;
    slice<Value> borrowed_parameters_{};
    Vec<bool> initialized_;
    Vec<SavedReference> references_;
    Vec<Vec<Value>> argument_lists_;
    Vec<PendingExit> pending_exits_;
    Vec<Option<LoopIteration>> iterators_;
    Vec<EnvironmentId> scopes_;
    Option<EnvironmentId> outer_scope_;
    usize pc_{};
    Option<Box<Continuation>> continuation_;
    bool yielded_operand_{};

    auto continuation() -> Continuation & {
        if (continuation_.is_none())
            continuation_ = Some(Box<Continuation>::make());
        return **continuation_;
    }

    // Verified code fixes the slot layout and maximum operand depth.
    inline auto value_slot(usize index) -> Value & {
        if (index >= value_limit_)
            rstd::panic("bytecode value slot out of bounds");
        return values_.data()[index.to_primitive()];
    }
    inline auto value_slot(usize index) const -> const Value & {
        if (index >= value_limit_)
            rstd::panic("bytecode value slot out of bounds");
        return values_.data()[index.to_primitive()];
    }
    inline auto active_values() const -> slice<Value> {
        return slice<Value>::from_raw_parts(values_.data(), stack_top_);
    }
    inline auto operand(usize depth) const -> const Value & {
        return value_slot(stack_top_ - depth);
    }
    inline auto reference() -> SavedReference & {
        return references_[references_.len() - usize(1)];
    }
    inline void drop_reference() { references_.truncate(references_.len() - usize(1)); }
    void push_reference(Reference &&value) {
        references_.push(SavedReference::Full(rstd::move(value)));
    }
    template <class Context> auto full_reference(Context &context) -> Reference & {
        auto &saved = reference();
        if (saved.is_Binding()) {
            const auto &binding = saved.as_Binding();
            saved = SavedReference::Full(
                context.materialize_binding(binding.target, code_->binding_names()[binding.index]));
        } else if (saved.is_Named()) {
            const auto &named = saved.as_Named();
            saved = SavedReference::Full(context.property_reference(
                Value::Object(named.base), code_->named_property(named.index).key.value()));
        } else if (saved.is_Indexed()) {
            const auto &indexed = saved.as_Indexed();
            saved = SavedReference::Full(context.property_reference(Value::Object(indexed.base),
                                                                    Value::Number(indexed.key)));
        }
        return saved.as_Full().value;
    }
    template <class Context>
    auto load_reference(Context &context, Span span) -> Result<ValueResult, Diagnostic> {
        auto &saved = reference();
        if (!saved.is_Binding())
            return context.load_reference(full_reference(context), span);
        const auto &binding = saved.as_Binding();
        return context.load_prepared(binding.target, code_->binding_names()[binding.index], span);
    }
    template <class Context>
    inline auto try_store_reference(Context &context, const Value &value) -> bool {
        auto &saved = reference();
        if (saved.is_Binding())
            return context.try_store_prepared(saved.as_Binding().target, value);
        if (saved.is_Named()) {
            const auto &named = saved.as_Named();
            return context.try_store_property(named.base, code_->named_property(named.index).key,
                                              value);
        }
        if (saved.is_Indexed()) {
            const auto &indexed = saved.as_Indexed();
            return context.try_store_array_element(indexed.base, indexed.key, value);
        }
        return context.try_store_property(saved.as_Full().value, value);
    }
    template <class Context> auto try_delete_reference(Context &context) -> bool {
        const auto &saved = reference();
        if (saved.is_Named()) {
            const auto &named = saved.as_Named();
            return context.try_delete_property(named.base, code_->named_property(named.index).key);
        }
        return saved.is_Full() && context.try_delete_property(saved.as_Full().value);
    }
    template <class Context>
    auto store_reference(Context &context, const Value &value, Span span)
        -> Result<Completion, Diagnostic> {
        if (try_store_reference(context, value))
            return Ok(Completion::normal());
        return context.store_reference(full_reference(context), value, span);
    }

    inline void push(const Value &value) { value_slot(stack_top_++) = value; }
    inline void push(Value &&value) { value_slot(stack_top_++) = rstd::move(value); }

    inline auto pop() -> Value {
        auto &slot = value_slot(--stack_top_);
        Value value(rstd::move(slot));
        slot.release_owned_payload();
        return value;
    }

    inline void pop_into(Value &destination) {
        auto &slot = value_slot(--stack_top_);
        destination = rstd::move(slot);
        slot.release_owned_payload();
    }

    inline void drop() { value_slot(--stack_top_).release_owned_payload(); }

    template <class Context>
    auto discard_fused_result(Context &context) -> Result<rstd::empty, Diagnostic> {
        rstd_try(context.tick_fused_step(code_->operations()[pc_++].span));
        drop();
        return Ok(rstd::empty{});
    }

    inline void truncate_stack(usize top) {
        while (stack_top_ > top)
            drop();
    }

    inline void replace_operands(usize count, Value &&value) {
        if (count == usize()) {
            push(rstd::move(value));
            return;
        }
        const auto start = stack_top_ - count;
        value_slot(start) = rstd::move(value);
        truncate_stack(start + usize(1));
    }

    auto argument_list() -> Vec<Value> & {
        return argument_lists_[argument_lists_.len() - usize(1)];
    }
    inline auto call_arguments(const Operation &instruction) const -> slice<Value> {
        if (instruction.flags != 0) [[unlikely]]
            return argument_lists_[argument_lists_.len() - usize(1)].as_slice();
        return active_values().get(stack_top_ - instruction.operand, instruction.operand).unwrap();
    }
    inline void consume_argument_list(const Operation &instruction) {
        if (instruction.flags != 0) [[unlikely]]
            (void)argument_lists_.pop();
    }

    auto pending_exit() -> PendingExit & { return pending_exits_[pending_exits_.len() - usize(1)]; }

    template <class Context> void restore_scope(Context &context) {
        context.set_lexical(scopes_.is_empty() ? *outer_scope_ : scopes_[scopes_.len() - usize(1)]);
    }
    template <class Context>
    [[gnu::noinline]] void unwind_jump_scopes(Context &context, usize target) {
        const auto depth = usize(code_->scope_depth_at(target));
        if (depth < scopes_.len()) {
            scopes_.truncate(depth);
            restore_scope(context);
        }
    }
    template <class Context> inline void jump(Context &context, usize target) {
        const bool backward = target < pc_;
        if (!scopes_.is_empty()) [[unlikely]]
            unwind_jump_scopes(context, target);
        pc_ = target;
        if constexpr (requires { context.collect_if_needed(); })
            if (backward)
                context.collect_if_needed();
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
        auto &state = continuation();
        state.iterator_await = Some(rstd::move(action));
        state.suspension =
            Some(ExecutionSuspension{rstd::move(value), false, SuspensionKind::Await});
    }

    template <class Context>
    auto resume_iterator(Context &context, Completion received, Span span)
        -> Result<Completion, Diagnostic> {
        auto action = continuation().iterator_await.take().unwrap();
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
        truncate_stack(code_->slots().len());
        references_.clear();
        argument_lists_.clear();
        if (handler && handler->is_finally()) {
            pending_exits_.push(
                PendingExit{handler, rstd::move(completion), rstd::move(destination)});
        } else if (handler) {
            push(*completion.value());
        } else if (destination->slot != 0) {
            value_slot(usize(destination->slot - 1)) = *completion.value();
        }
        jump(context, next_pc);
        return true;
    }

    template <class Context>
    auto advance_delegation(Context &context, Completion received, Span span)
        -> Result<Completion, Diagnostic> {
        auto &state = continuation();
        const bool sync = state.delegation->is_Sync();
        auto result = rstd_try(
            sync ? context.delegate(state.delegation->as_Sync().data, rstd::move(received), span)
                 : context.delegate(state.delegation->as_Async().data, rstd::move(received), span));
        if (result.is_Complete()) {
            state.delegation = None();
            auto completion = rstd::move(result.as_Complete().completion);
            if (completion.abrupt())
                return Ok(rstd::move(completion));
            push(completion.value().is_some() ? *completion.value() : Value{});
        } else if (result.is_Await()) {
            state.suspension =
                Some(ExecutionSuspension{result.as_Await().value, false, SuspensionKind::Await});
        } else {
            state.suspension = Some(ExecutionSuspension{result.as_Yield().result, sync});
        }
        return Ok(Completion::normal());
    }

    template <class Context>
    auto update_reference(Context &context, const Operation &instruction)
        -> Result<Completion, Diagnostic> {
        const auto span = instruction.span;
        auto previous = rstd_try(load_reference(context, span));
        if (previous.abrupt())
            return Ok(rstd::move(previous).into_completion());
        push(rstd::move(previous).take_value());
        const bool increment = (instruction.flags & 1u) != 0;
        const bool prefix = (instruction.flags & 2u) != 0;
        auto &current = value_slot(stack_top_ - usize(1));
        if (current.is_Number()) {
            auto next =
                Value::Number(operators::update_number(current.as_Number().value, increment));
            auto stored = rstd_try(store_reference(context, next, span));
            if (stored.abrupt())
                return Ok(rstd::move(stored));
            if (prefix)
                current = rstd::move(next);
        } else {
            auto numeric = rstd_try(context.to_numeric(operand(usize(1)), span));
            if (numeric.abrupt())
                return Ok(rstd::move(numeric));
            auto next = context.update_numeric(*numeric.value(), increment);
            auto stored = rstd_try(store_reference(context, next, span));
            if (stored.abrupt())
                return Ok(rstd::move(stored));
            replace_operands(usize(1),
                             prefix ? rstd::move(next) : rstd::move(numeric).take_value());
        }
        drop_reference();
        return Ok(Completion::normal());
    }

    // The caller has advanced the PC and charged the instruction. An empty result continues.
    template <class Context>
    auto dispatch_extended(Context &context, const Operation &instruction)
        -> Result<Option<Completion>, Diagnostic> {
        const auto argument = instruction.operand;
        const auto span = instruction.span;
        switch (instruction.op) {
        case Op::CallProperty: {
            const auto consumed = argument + usize(2);
            const auto start = stack_top_ - consumed;
            auto &callee = value_slot(start);
            bool projected = false;
            const auto &key = code_->named_property(code_->operations()[pc_].operand).key;
            const bool thrown =
                rstd_try(context.call_property(callee, value_slot(start + usize(1)),
                                               call_arguments(instruction), span, key, projected));
            if (thrown)
                return Ok(Some(Completion::throw_(rstd::move(callee))));
            truncate_stack(start + usize(1));
            if (projected)
                ++pc_;
            break;
        }
        case Op::LoadThis:
        case Op::LoadNewTarget: {
            auto result = rstd_try(instruction.op == Op::LoadThis ? context.load_this(span)
                                                                  : context.load_new_target(span));
            if (result.abrupt())
                return Ok(Some(rstd::move(result)));
            push(rstd::move(result).take_value());
            break;
        }
        case Op::ResolveNamedProperty: {
            const auto &property = code_->named_property(argument);
            if (!context.try_charge_instructions(1))
                rstd_try(context.tick(property.access_span));
            auto &base = value_slot(stack_top_ - usize(1));
            if (instruction.flags && base.is_Object()) {
                const auto id = base.as_Object().id;
                if (instruction.flags == Operation::delete_named &&
                    context.try_delete_property(id, property.key, 1)) {
                    base.replace_Boolean(true);
                    ++pc_;
                    break;
                }
                if (instruction.flags == Operation::store_named_input) {
                    const auto source = code_->operations()[pc_];
                    const auto *value =
                        source.op == Op::Constant
                            ? &code_->constants()[source.operand]
                            : slot_input(source.operand,
                                         initialized_.is_empty() ? nullptr : initialized_.data(),
                                         values_.data());
                    if (value &&
                        context.try_store_named_property(id, *code_, argument, *value, 2)) {
                        const bool discard =
                            code_->operations()[pc_ + usize(1)].op == Op::StoreReferenceDrop;
                        pc_ += usize(2);
                        if (discard && context.try_charge_fused_steps(1)) {
                            drop();
                            ++pc_;
                        } else {
                            base = *value;
                            if (discard)
                                rstd_try(discard_fused_result(context));
                        }
                        break;
                    }
                }
            }
            if (base.is_Object())
                references_.push(SavedReference::Named(base.as_Object().id, argument));
            else
                push_reference(context.property_reference(base, property.key.value()));
            drop();
            break;
        }
        case Op::ResolvePrivate: {
            const auto &name = code_->constants()[argument].as_String().value;
            push_reference(context.private_reference(pop(), name));
            break;
        }
        case Op::PrivateIn: {
            const auto &name = code_->constants()[argument].as_String().value;
            auto result = rstd_try(context.private_in(name, operand(usize(1)), span));
            if (result.abrupt())
                return Ok(Some(rstd::move(result)));
            replace_operands(usize(1), rstd::move(result).take_value());
            break;
        }
        case Op::ResolveSuper:
            push_reference(context.super_reference(operand(usize(2)), operand(usize(1))));
            truncate_stack(stack_top_ - usize(2));
            break;
        case Op::LoadReference: {
            auto result = rstd_try(load_reference(context, span));
            if (result.abrupt())
                return Ok(Some(rstd::move(result).into_completion()));
            push(rstd::move(result).take_value());
            break;
        }
        case Op::ReadReference:
        case Op::ReadReferenceForCall: {
            const bool for_call = instruction.op == Op::ReadReferenceForCall;
            Value receiver;
            auto result = rstd_try(
                context.read(full_reference(context), span, for_call ? &receiver : nullptr));
            if (result.abrupt())
                return Ok(Some(rstd::move(result).into_completion()));
            push(rstd::move(result).take_value());
            if (for_call)
                push(rstd::move(receiver));
            drop_reference();
            break;
        }
        case Op::DropReference:
            drop_reference();
            break;
        case Op::DeleteReference: {
            if (try_delete_reference(context)) {
                drop_reference();
                push(Value::Boolean(true));
                break;
            }
            auto result = rstd_try(context.delete_reference(full_reference(context), span));
            if (result.abrupt())
                return Ok(Some(rstd::move(result)));
            drop_reference();
            push(rstd::move(result).take_value());
            break;
        }
        case Op::UpdateReference: {
            auto completion = rstd_try(update_reference(context, instruction));
            if (completion.abrupt())
                return Ok(Some(rstd::move(completion)));
            break;
        }
        case Op::LoadName:
        case Op::LoadNameForCall: {
            bool for_call = instruction.op == Op::LoadNameForCall;
            const auto &name = code_->constants()[argument].as_String().value;
            Value receiver;
            auto result = rstd_try(context.load_name(name, span, for_call ? &receiver : nullptr,
                                                     instruction.flags != 0));
            if (result.abrupt())
                return Ok(Some(rstd::move(result).into_completion()));
            push(rstd::move(result).take_value());
            if (for_call)
                push(rstd::move(receiver));
            break;
        }
        case Op::BeginArguments:
            argument_lists_.push(Vec<Value>{});
            break;
        case Op::AppendArgument:
            argument_list().push(pop());
            break;
        case Op::SpreadArguments: {
            auto result = rstd_try(context.spread_values(operand(usize(1)), span, [&](Value item) {
                argument_list().push(rstd::move(item));
            }));
            if (result.abrupt())
                return Ok(Some(rstd::move(result)));
            drop();
            break;
        }
        case Op::MakeArray: {
            const auto first = stack_top_ - argument;
            const auto elements = active_values().get(first, argument).unwrap();
            context.make_array(value_slot(first), elements);
            if (argument == usize())
                ++stack_top_;
            else
                truncate_stack(first + usize(1));
            break;
        }
        case Op::AppendArray:
            context.append_array(operand(usize(2)), operand(usize(1)));
            drop();
            break;
        case Op::ArrayHole: {
            auto result = context.array_hole(operand(usize(1)));
            if (result.abrupt())
                return Ok(Some(rstd::move(result)));
            break;
        }
        case Op::SpreadArray: {
            auto result =
                rstd_try(context.spread_array(operand(usize(2)), operand(usize(1)), span));
            if (result.abrupt())
                return Ok(Some(rstd::move(result)));
            drop();
            break;
        }
        case Op::CreateObjectStores: {
            auto &object = value_slot(stack_top_++);
            context.make_object(object);
            const auto slot = code_->operations()[pc_].operand;
            if (initialized_[slot] || !context.try_charge_instructions(1))
                break;
            const auto id = object.as_Object().id;
            pop_into(value_slot(slot));
            initialized_[slot] = true;
            ++pc_;
            auto read = [&](usize index) {
                return slot_input(index, initialized_.data(), values_.data());
            };
            pc_ += context.try_initialize_object(id, *code_, pc_ - usize(2), read);
            break;
        }
        case Op::CreateObject: {
            auto read_field = [&](const Operation &source, rstd::uint64_t &steps) -> const Value * {
                if (source.op == Op::Constant)
                    return &code_->constants()[source.operand];
                if (source.op == Op::LoadSlot)
                    return slot_input(source.operand,
                                      initialized_.is_empty() ? nullptr : initialized_.data(),
                                      values_.data());
                const auto linked = context.borrow_binding(*code_, source.operand);
                if (!linked.value || linked.steps > ~rstd::uint64_t(0) - steps)
                    return nullptr;
                steps += linked.steps;
                return linked.value;
            };
            if (argument != usize()) {
                const auto start = stack_top_ - argument - usize(1);
                const auto count = 4 * instruction.flags + 1;
                auto project = [&](const JsString &name, rstd::uint64_t &steps) -> const Value * {
                    const Value *result = nullptr;
                    const auto *fields = &code_->operations()[pc_];
                    for (unsigned i = 0; i < instruction.flags; ++i) {
                        const auto *field = fields + 4 * i;
                        const auto *value = read_field(field[2], steps);
                        if (!value)
                            return nullptr;
                        if (code_->constants()[field->operand].as_String().value == name)
                            result = value;
                    }
                    return result;
                };
                if (context.try_literal_call(value_slot(start), value_slot(start + usize(1)),
                                             argument - usize(1), count, project)) {
                    pc_ += usize(count);
                    truncate_stack(start + usize(1));
                    break;
                }
            }
            auto &object = value_slot(stack_top_++);
            if (instruction.flags == 1) {
                const auto *field = &code_->operations()[pc_];
                rstd::uint64_t steps{};
                const auto *value = read_field(field[2], steps);
                if (value && context.try_charge_instructions(4, steps)) {
                    const auto &name = code_->constants()[field->operand].as_String().value;
                    context.make_single(object, name, *value);
                    pc_ += usize(4);
                } else {
                    context.make_object(object);
                }
                break;
            }
            context.make_object(object);
            if (instruction.flags > 1) {
                const auto layout = code_->operations()[pc_ + usize(3)].operand;
                if (layout != usize()) {
                    const Value *values[LiteralLayout::limit];
                    unsigned count{};
                    for (; count < instruction.flags; ++count) {
                        rstd::uint64_t steps{};
                        const auto &source = code_->operations()[pc_ + usize(2)];
                        values[count] = read_field(source, steps);
                        if (!values[count] || !context.try_charge_instructions(4, steps))
                            break;
                        pc_ += usize(4);
                    }
                    if (count)
                        context.define_initial_fields(
                            object, code_->literal_layouts_[layout - usize(1)],
                            slice<const Value *>::from_raw_parts(values, usize(count)));
                    break;
                }
            }
            for (auto remaining = instruction.flags; remaining; --remaining) {
                const auto *field = &code_->operations()[pc_];
                rstd::uint64_t steps{};
                const auto *value = read_field(field[2], steps);
                if (!value || !context.try_charge_instructions(4, steps))
                    break;
                const auto &key = code_->constants()[field->operand];
                if (field[3].flags == Operation::initial_field)
                    context.define_initial_field(object, key.as_String().value, *value,
                                                 instruction.flags);
                else
                    context.define_literal_property(object, key, Value(*value), false);
                pc_ += usize(4);
            }
            break;
        }
        case Op::ToPropertyKey: {
            const auto &key = operand(usize(1));
            if (PropertyKey::accepts(key))
                break;
            auto result = rstd_try(context.to_property_key(key, span));
            if (result.abrupt())
                return Ok(Some(rstd::move(result)));
            replace_operands(usize(1), rstd::move(result).take_value());
            break;
        }
        case Op::DefineObjectProperty:
        case Op::DefineObjectPrototype:
            context.define_literal_property(operand(usize(3)), operand(usize(2)),
                                            rstd::move(value_slot(stack_top_ - usize(1))),
                                            instruction.op == Op::DefineObjectPrototype);
            truncate_stack(stack_top_ - usize(2));
            break;
        case Op::DefineObjectMethod: {
            auto result = context.define_literal_method(code_->script(), ExpressionId{argument},
                                                        operand(usize(2)), operand(usize(1)));
            if (result.abrupt())
                return Ok(Some(rstd::move(result)));
            drop();
            break;
        }
        case Op::SpreadObject: {
            auto result =
                rstd_try(context.copy_properties(operand(usize(2)), operand(usize(1)), span));
            if (result.abrupt())
                return Ok(Some(rstd::move(result)));
            drop();
            break;
        }
        case Op::AppendTemplate: {
            const auto &suffix = code_->constants()[argument].as_String().value;
            auto result = rstd_try(
                context.append_template(operand(usize(2)), operand(usize(1)), suffix, span));
            if (result.abrupt())
                return Ok(Some(rstd::move(result)));
            replace_operands(usize(2), rstd::move(result).take_value());
            break;
        }
        case Op::CreateRegExp:
            push(context.regexp_literal(code_->script(), ExpressionId{argument}));
            break;
        case Op::GetTemplateObject:
            push(rstd_try(context.template_object(code_->script(), ExpressionId{argument})));
            break;
        case Op::Construct: {
            const auto start = stack_top_ - argument - usize(1);
            auto &callee = value_slot(start);
            if (rstd_try(context.construct(callee, call_arguments(instruction), span)))
                return Ok(Some(Completion::throw_(rstd::move(callee))));
            consume_argument_list(instruction);
            truncate_stack(start + usize(1));
            break;
        }
        case Op::Unary: {
            auto operation = static_cast<UnaryOperator>(argument.to_primitive());
            auto result = rstd_try(context.unary(operation, operand(usize(1)), span));
            if (result.abrupt())
                return Ok(Some(rstd::move(result)));
            replace_operands(usize(1), rstd::move(result).take_value());
            break;
        }
        case Op::Relation: {
            const auto operation = static_cast<RelationalOperator>(argument.to_primitive());
            auto result =
                rstd_try(context.relation(operation, operand(usize(2)), operand(usize(1)), span));
            if (result.abrupt())
                return Ok(Some(rstd::move(result)));
            replace_operands(usize(2), rstd::move(result).take_value());
            break;
        }
        case Op::JumpIfNullish: {
            const auto tag = operand(usize(1)).tag();
            drop();
            if (tag == Value::Tag::Null || tag == Value::Tag::Undefined)
                jump(context, argument);
            break;
        }
        case Op::JumpIfNullishCallee: {
            const auto &callee = operand(usize(2));
            if (callee.is_Null() || callee.is_Undefined())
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
                return Ok(Some(rstd::move(pending.completion)));
            transfer(context, pending.completion, rstd::move(pending.destination));
            break;
        }
        case Op::IteratorOpen: {
            auto &iterator = iterators_[argument];
            if (iterator.is_some())
                return Err(Diagnostic{DiagnosticKind::HostError, span,
                                      "bytecode iterator slot is occupied"_str});
            const auto mode = static_cast<IterationMode>(instruction.flags);
            if (mode == IterationMode::PropertyNames) {
                PropertyEnumerationState state;
                const auto &source = operand(usize(1));
                if (!source.is_Undefined() && !source.is_Null()) {
                    auto object = rstd_try(context.to_object(source, span));
                    if (object.abrupt())
                        return Ok(Some(rstd::move(object)));
                    state = PropertyEnumerationState(object.value()->as_Object().id);
                }
                iterator = Some(LoopIteration{LoopSource::Enumeration(rstd::move(state)), None()});
                drop();
                break;
            }
            const bool async = mode == IterationMode::Async;
            auto acquired = rstd_try(context.get_iterator(operand(usize(1)), async, span));
            if (acquired.is_Abrupt())
                return Ok(Some(rstd::move(acquired.as_Abrupt().completion)));
            iterator = Some(LoopIteration{LoopSource::Iterator(LoopIterator{
                                              rstd::move(acquired.as_Iterator().record), async}),
                                          None()});
            drop();
            break;
        }
        case Op::IteratorStep: {
            const auto slot = usize(instruction.flags);
            auto &iterator = iterators_[slot];
            if (iterator.is_none() || iterator->current.is_some())
                return Err(Diagnostic{DiagnosticKind::HostError, span,
                                      "bytecode iterator is not ready to advance"_str});
            auto &source = iterator->source;
            if (source.is_Enumeration()) {
                auto step = rstd_try(context.enumerate(source.as_Enumeration().state, span));
                if (step.is_Abrupt())
                    return Ok(Some(rstd::move(step.as_Abrupt().value)));
                if (step.is_Done()) {
                    iterator = None();
                    jump(context, argument);
                } else if (step.is_Key()) {
                    iterator->current = Some(Value::String(rstd::move(step.as_Key().name)));
                } else {
                    --pc_;
                }
                break;
            }
            auto &data = source.as_Iterator().data;
            const bool async = data.asynchronous;
            auto step = rstd_try(async ? context.async_iterator_next(data.record, span)
                                       : context.iterator_step(data.record, span));
            if (async && !step.abrupt()) {
                await_iterator(IteratorAwait{slot, argument, false}, *step.value());
                return Ok(Some(Completion::normal()));
            }
            auto result = finish_iterator_step(context, slot, argument, rstd::move(step));
            if (result.abrupt())
                return Ok(Some(rstd::move(result)));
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
        case Op::AddResource: {
            auto result = rstd_try(context.add_resource(value_slot(argument), operand(usize(1)),
                                                        (instruction.flags & 1) != 0,
                                                        (instruction.flags & 2) != 0, span));
            if (result.abrupt())
                return Ok(Some(rstd::move(result)));
            break;
        }
        case Op::DisposeResources: {
            auto &stack = value_slot(argument);
            if (stack.is_Undefined())
                break;
            if (pending_exits_.is_empty())
                return Err(Diagnostic{DiagnosticKind::HostError, span,
                                      "resource scope has no pending completion"_str});
            auto *state = continuation_ ? &**continuation_ : nullptr;
            const auto &feedback =
                state && state->received ? *state->received : pending_exit().completion;
            auto closed = rstd_try(context.dispose_resources(stack, feedback, span));
            if (state)
                state->received = None();
            if (!closed.abrupt() && closed.value()) {
                auto &saved = continuation();
                saved.awaiting_disposal = true;
                saved.suspension = Some(ExecutionSuspension{rstd::move(closed).take_value(), false,
                                                            SuspensionKind::Await});
                return Ok(Some(Completion::normal()));
            }
            stack = Value{};
            if (closed.abrupt())
                return Ok(Some(rstd::move(closed)));
            break;
        }
        case Op::IteratorClose: {
            auto &iterator = iterators_[argument];
            if (iterator.is_none())
                break;
            if (pending_exits_.is_empty())
                return Err(Diagnostic{DiagnosticKind::HostError, span,
                                      "bytecode iterator close has no pending completion"_str});
            if (iterator->source.is_Enumeration()) {
                iterator = None();
                break;
            }
            auto &data = iterator->source.as_Iterator().data;
            if (data.asynchronous) {
                auto closing = rstd_try(context.close_async_iterator(data.record, span));
                if (!closing.abrupt() && closing.value().is_some()) {
                    await_iterator(IteratorAwait{argument, {}, true}, *closing.value());
                    return Ok(Some(Completion::normal()));
                }
                finish_iterator_close(
                    argument, context.finish_async_iterator_close(
                                  rstd::move(closing), rstd::move(pending_exit().completion)));
            } else {
                auto closed = rstd_try(context.close_iterator(
                    data.record, rstd::move(pending_exit().completion), span));
                finish_iterator_close(argument, rstd::move(closed));
            }
            break;
        }
        case Op::EnterScope:
        case Op::EnterCatch: {
            if (outer_scope_.is_none())
                outer_scope_ = Some(context.snapshot().lexical);
            if (instruction.op == Op::EnterScope && instruction.flags == Operation::reuse_block) {
                auto &cache = continuation();
                if (cache.block_entry != pc_ || !context.try_reenter_block(cache.block)) {
                    cache.block = context.enter_scope(code_->script(), ScopeId{argument}, false);
                    cache.block_entry = pc_;
                }
                scopes_.push(EnvironmentId(cache.block));
                break;
            }
            auto environment = instruction.op == Op::EnterScope
                                   ? context.enter_scope(code_->script(), ScopeId{argument},
                                                         instruction.flags != 0)
                                   : context.enter_catch(code_->script(), PatternId{argument});
            scopes_.push(rstd::move(environment));
            break;
        }
        case Op::EnterWith: {
            if (outer_scope_.is_none())
                outer_scope_ = Some(context.snapshot().lexical);
            auto result = rstd_try(context.enter_with(operand(usize(1)), span));
            if (result.abrupt())
                return Ok(Some(rstd::move(result)));
            drop();
            scopes_.push(context.snapshot().lexical);
            break;
        }
        case Op::ExitScope:
            (void)scopes_.pop();
            restore_scope(context);
            break;
        case Op::NextIteration:
            if (instruction.flags == Operation::reuse_iteration)
                break;
            scopes_[scopes_.len() - usize(1)] =
                context.next_iteration(code_->script(), ScopeId{argument});
            break;
        case Op::LoadBindingSlotForCall: {
            if (!context.try_charge_fused_steps(instruction.flags)) [[unlikely]]
                rstd_try(context.charge_lookup(span, instruction.flags));
            const auto *callee = slot_input(argument, initialized_.data(), values_.data());
            if (!callee)
                return Ok(Some(context.uninitialized_local(code_->slots()[argument].name)));
            push(*callee);
            push(Value{});
            break;
        }
        case Op::LoadOuterBinding:
        case Op::LoadOuterBindingForCall: {
            // Account for the skipped lexical environment before the remaining lookup.
            if (!context.try_charge_fused_steps(1)) [[unlikely]]
                rstd_try(context.charge_lookup(span, 1));
            auto &destination = value_slot(stack_top_);
            auto *receiver = instruction.op == Op::LoadOuterBindingForCall
                                 ? &value_slot(stack_top_ + usize(1))
                                 : nullptr;
            if (context.try_load_binding(*code_, argument, destination, receiver, nullptr) ==
                    BindingLoad::Miss &&
                rstd_try(
                    context.load_binding(*code_, argument, span, destination, receiver, false)))
                return Ok(Some(Completion::throw_(rstd::move(destination))));
            stack_top_ += receiver ? usize(2) : usize(1);
            break;
        }
        case Op::ResetScopeSlots:
            for (unsigned i{}; i < instruction.flags; ++i) {
                const auto slot = argument + usize(i);
                value_slot(slot) = Value{};
                initialized_[slot] = false;
            }
            break;
        case Op::InitBindingSlot: {
            const auto slot = usize(instruction.flags);
            rstd_try(context.charge_local_binding(code_->script(), PatternId{argument}));
            pop_into(value_slot(slot));
            initialized_[slot] = true;
            break;
        }
        case Op::BindPattern:
            if (instruction.flags && context.try_initialize_identifier(
                                         code_->script(), PatternId{argument}, operand(usize(1)))) {
                drop();
                break;
            }
            continuation().binding =
                Some(BindingRequest{code_->script(), PatternId{argument}, context.snapshot(), pop(),
                                    instruction.flags != 0});
            return Ok(Some(Completion::normal()));
        case Op::CreateClosure:
        case Op::CreatePropertyClosure: {
            Option<JsString> name;
            if (instruction.op == Op::CreatePropertyClosure)
                name = Some(context.property_name(operand(usize(1))));
            else if (instruction.flags != 0)
                name = Some(
                    JsString(code_->constants()[usize(instruction.flags - 1)].as_String().value));
            context.create_closure(value_slot(stack_top_), *code_, ExpressionId{argument}, name);
            ++stack_top_;
            break;
        }
        case Op::LoadImportMeta: {
            auto result = rstd_try(context.import_meta(span));
            push(rstd::move(result).take_value());
            break;
        }
        case Op::DynamicImport: {
            auto result =
                rstd_try(context.dynamic_import(operand(usize(2)), operand(usize(1)), span,
                                                static_cast<ImportPhase>(instruction.flags)));
            if (result.abrupt())
                return Ok(Some(rstd::move(result)));
            replace_operands(usize(2), rstd::move(result).take_value());
            break;
        }
        case Op::CopyBlockFunction: {
            const auto &name = code_->constants()[argument].as_String().value;
            auto result = rstd_try(context.copy_block_function(name, instruction.flags != 0, span));
            if (result.abrupt())
                return Ok(Some(rstd::move(result)));
            break;
        }
        case Op::InitializeName:
            context.initialize_name(code_->constants()[argument].as_String().value, pop());
            break;
        case Op::CreateClass:
        case Op::CreateClassWithKey: {
            Option<JsString> name;
            if (instruction.op == Op::CreateClassWithKey)
                name = Some(context.property_name(operand(usize(1))));
            else if (instruction.flags != 0)
                name = Some(
                    JsString(code_->constants()[usize(instruction.flags - 1)].as_String().value));
            continuation().class_request = Some(ClassRequest{code_->script(), ClassId{argument},
                                                             context.snapshot(), rstd::move(name)});
            return Ok(Some(Completion::normal()));
        }
        case Op::PrepareSuperCall:
            push(context.prepare_super_call());
            break;
        case Op::SuperCall: {
            const auto consumed = argument + usize(1);
            auto result =
                rstd_try(context.super_call(operand(consumed), call_arguments(instruction), span));
            if (result.abrupt())
                return Ok(Some(rstd::move(result)));
            consume_argument_list(instruction);
            replace_operands(consumed, rstd::move(result).take_value());
            break;
        }
        case Op::ThrowInvalidAssignment:
            return Ok(Some(context.invalid_assignment()));
        case Op::Throw:
            return Ok(Some(Completion::throw_(pop())));
        case Op::Await:
        case Op::Yield: {
            const auto kind =
                instruction.op == Op::Await ? SuspensionKind::Await : SuspensionKind::Yield;
            continuation().suspension = Some(ExecutionSuspension{pop(), false, kind});
            return Ok(Some(Completion::normal()));
        }
        case Op::YieldStar: {
            const bool async = code_->suspension_mode() == SuspensionMode::AsyncGenerator;
            auto iterator = rstd_try(context.get_iterator(operand(usize(1)), async, span));
            if (iterator.is_Abrupt())
                return Ok(Some(rstd::move(iterator.as_Abrupt().completion)));
            auto record = rstd::move(iterator.as_Iterator().record);
            continuation().delegation =
                Some(async ? Delegation::Async(AsyncIteratorDelegationData{rstd::move(record)})
                           : Delegation::Sync(rstd::move(record)));
            drop();
            auto completion =
                rstd_try(advance_delegation(context, Completion::normal(Value{}), span));
            if (completion.abrupt() || suspended())
                return Ok(Some(rstd::move(completion)));
            break;
        }
        default:
            rstd::unreachable();
        }
        return Ok(None());
    }

    inline auto slot_input(usize index, const bool *initialized, const Value *locals) const
        -> const Value * {
        if (initialized && !initialized[index.to_primitive()])
            return nullptr;
        return index < borrowed_parameters_.len() ? &borrowed_parameters_[index]
                                                  : &locals[index.to_primitive()];
    }

    template <class Context>
    auto advance_loop(Context &context, usize header, double &counter, bool increment,
                      const Value &bound, Punctuator condition) -> bool {
        counter = operators::update_number(counter, increment);
        if (operators::compare_numbers(condition, counter, bound.as_Number().value))
            return true;
        jump(context, code_->operations()[header + usize(3)].operand);
        return false;
    }

    template <class Context>
    [[gnu::noinline]] void store_loop(Context &context, usize header, double &counter,
                                      bool increment, const Value &bound) {
        const auto *test = &code_->operations()[header];
        const auto &source = test[5];
        const auto *input =
            source.op == Op::Constant
                ? &code_->constants()[source.operand]
                : slot_input(source.operand,
                             initialized_.is_empty() ? nullptr : initialized_.data(),
                             values_.data());
        if (!input)
            return;
        const auto condition = static_cast<Punctuator>(test[2].operand.to_primitive());
        while (context.try_store_binding(*code_, test[4].operand, *input, 8, 3)) {
            if (!advance_loop(context, header, counter, increment, bound, condition))
                return;
        }
    }

    template <class Context>
    [[gnu::noinline]] void accumulate_loop(Context &context, usize header, double &counter,
                                           bool increment, const Value &bound) {
        const auto *test = &code_->operations()[header];
        const auto index = test[4].operand;
        auto &target = value_slot(index);
        if ((!initialized_.is_empty() && !initialized_[index]) || !target.is_Number())
            return;
        const auto &source = test[5];
        const auto op = operators::assignment_operation(
            static_cast<Punctuator>(test[6].operand.to_primitive()));
        const auto condition = static_cast<Punctuator>(test[2].operand.to_primitive());
        const bool folded = test[4].op == Op::AddSlotConstantDrop;
        const Value *operand = nullptr;
        if (source.op == Op::Constant)
            operand = &code_->constants()[source.operand];
        else if (source.op == Op::LoadSlot) {
            operand =
                slot_input(source.operand, initialized_.is_empty() ? nullptr : initialized_.data(),
                           values_.data());
            if (!operand)
                return;
        }
        rstd::uint64_t steps = folded ? 6 : 3;
        if (!operand) {
            const auto linked = context.borrow_binding(*code_, source.operand);
            operand = linked.value;
            steps += linked.steps;
        }
        if (!operand || !operand->is_Number())
            return;
        // A local input or the bound may alias either mutable slot.
        while (context.try_charge_instructions(folded ? 6 : 9, steps)) {
            operators::apply_number_binary(op, target, operand->as_Number().value);
            if (!advance_loop(context, header, counter, increment, bound, condition))
                return;
        }
    }

    static inline auto element_key(double index, const Operation *base, const Value *constants)
        -> double {
        if (base->flags == 2)
            return index;
        auto computed = Value::Number(index);
        Code::evaluate_number_constants(computed, base + 2, constants);
        return computed.as_Number().value;
    }

    template <class Context>
    [[gnu::noinline]] void element_loop(Context &context, usize header, double &counter,
                                        bool increment, const Value &bound, bool store) {
        const auto *test = &code_->operations()[header];
        const auto *base = test + (store ? 4 : 5);
        const auto *constants = code_->constants().as_raw_ptr();
        auto read = [&](const Operation &source) -> const Value * {
            return source.op == Op::Constant
                       ? constants + source.operand.to_primitive()
                       : slot_input(source.operand,
                                    initialized_.is_empty() ? nullptr : initialized_.data(),
                                    values_.data());
        };
        const auto *array = read(*base);
        const auto *key = read(base[1]);
        if (!array || !array->is_Object() || !key || !key->is_Number())
            return;
        const auto object = array->as_Object().id;
        const auto condition = static_cast<Punctuator>(test[2].operand.to_primitive());
        const auto &source = base[base->flags + 1];
        if (store) {
            const auto *value = read(source);
            if (!value)
                return;
            const auto *first = &source + 1;
            const auto extra = source.op == Op::LoadSlotNumber ? first->flags : 0;
            if (extra && !value->is_Number())
                return;
            context.with_array_writer(object, base->flags + 8 + extra, 3, [&](auto write) {
                do {
                    const auto index = element_key(key->as_Number().value, base, constants);
                    if (extra) {
                        auto computed = Value::Number(value->as_Number().value);
                        Code::evaluate_number_constants(computed, first, constants);
                        if (!write(index, computed))
                            return;
                    } else if (!write(index, *value)) {
                        return;
                    }
                } while (advance_loop(context, header, counter, increment, bound, condition));
            });
            return;
        }
        const auto slot = test[4].operand;
        auto &target = value_slot(slot);
        if ((!initialized_.is_empty() && !initialized_[slot]) || !target.is_Number())
            return;
        const auto op =
            operators::assignment_operation(static_cast<Punctuator>(source.operand.to_primitive()));
        for (;;) {
            const auto *value = context.borrow_array_element(
                object, element_key(key->as_Number().value, base, constants));
            if (!value || !value->is_Number() ||
                !context.try_charge_instructions(base->flags + 9, 4))
                return;
            operators::apply_number_binary(op, target, value->as_Number().value);
            if (!advance_loop(context, header, counter, increment, bound, condition))
                return;
        }
    }

    template <class Context>
    [[gnu::noinline]] void load_binding_arguments(Context &context, Value &callee,
                                                  const Value &receiver, unsigned count) {
        const auto instructions = code_->operations();
        stack_top_ += usize(2);
        const auto first = stack_top_;
        const auto end = pc_ + usize(count);
        auto read = [&]() -> const Value * {
            const auto next = context.borrow_binding(*code_, instructions[pc_].operand);
            if (!next.value || !context.try_charge_instructions(1, next.steps))
                return nullptr;
            ++pc_;
            return next.value;
        };
        if (count == 2) {
            const auto *left = read();
            if (!left)
                return;
            const auto *right = read();
            if (!right || !context.try_loaded_pair(callee, receiver, *left, *right)) {
                push(*left);
                if (right)
                    push(*right);
                return;
            }
        } else {
            while (pc_ < end) {
                const auto *value = read();
                if (!value)
                    return;
                push(*value);
            }
            if (!context.try_loaded_call(callee, receiver, call_arguments(instructions[pc_])))
                return;
        }
        ++pc_;
        truncate_stack(first - usize(1));
    }

    template <class Context> auto dispatch(Context &context) -> Result<Completion, Diagnostic> {
        const auto instructions = code_->operations();
        const auto slots = code_->slots();
        // Slot operands are verified and the local arrays do not resize during execution.
        auto *const initialized = initialized_.is_empty() ? nullptr : initialized_.data();
        auto *const locals = values_.data();
        // These windows are the inputs and outputs of verified operations. A fused
        // method load uses the two outputs of its adjacent property-for-call.
        auto input = [this, locals](usize depth) -> Value & {
            debug_assert(depth > usize() && depth <= stack_top_ - code_->slots().len());
            return locals[(stack_top_ - depth).to_primitive()];
        };
        auto output = [this, locals](usize offset = usize()) -> Value & {
            debug_assert(stack_top_ < value_limit_ && offset < value_limit_ - stack_top_);
            return locals[(stack_top_ + offset).to_primitive()];
        };
        // Code verifies constant indices before fusion and keeps the pool immutable.
        const auto *constants = code_->constants().as_raw_ptr();
        auto read_slot = [this, initialized, locals](usize index) -> const Value * {
            return slot_input(index, initialized, locals);
        };
        auto push_slot = [&](usize index) {
            const auto *value = read_slot(index);
            if (!value)
                return false;
            output() = *value;
            ++stack_top_;
            return true;
        };
        auto apply_number_constants = [&] [[gnu::always_inline]] (Value & left,
                                                                  const Operation *first) {
            const auto count = first->flags;
            if (!left.is_Number() || !context.try_charge_instructions(count))
                return;
            Code::evaluate_number_constants(left, first, constants);
            pc_ += usize(count);
        };
        auto read_input = [constants, read_slot](const Operation &source) -> const Value * {
            return source.op == Op::Constant ? &constants[source.operand.to_primitive()]
                                             : read_slot(source.operand);
        };
        auto call_pair = [&] [[gnu::always_inline]] (const Operation *cursor, const Value &callee) {
            const auto *first = cursor + 2;
            const auto left_count = first->op == Op::LoadSlotNumber ? first[1].flags : 0;
            const auto *second = first + 1 + left_count;
            const auto right_count = second->op == Op::LoadSlotNumber ? second[1].flags : 0;
            const auto *left = read_input(*first);
            const auto *right = read_input(*second);
            const auto count = rstd::uint64_t(3) + left_count + right_count;
            if (!left || !right || (left_count && !left->is_Number()) ||
                (right_count && !right->is_Number()) || !context.try_charge_instructions(count))
                return false;
            auto materialize = [&](const Value &value, const Operation *source, usize index) {
                auto &result = output(index);
                result = value;
                Code::evaluate_number_constants(result, source + 1, constants);
                return &result;
            };
            if (left_count)
                left = materialize(*left, first, usize(2));
            if (right_count)
                right = materialize(*right, second, usize(3));
            pc_ += usize(count);
            const auto &receiver = constants[cursor[1].operand.to_primitive()];
            if (context.try_binary_call(output(), callee, *left, *right, &receiver, 1)) {
                ++pc_;
                ++stack_top_;
            } else {
                output() = callee;
                output(usize(1)) = receiver;
                if (!left_count)
                    output(usize(2)) = *left;
                if (!right_count)
                    output(usize(3)) = *right;
                stack_top_ += usize(4);
            }
            return true;
        };
        auto try_unary_method = [&](const Operation *load, const Value *base, Value &result) {
            const auto kind = load[1].flags;
            if (kind != Operation::unary_call && kind != Operation::unary_call_add)
                return false;
            const auto &source = load[2];
            const Value *argument{};
            if (source.op != Op::LoadBinding) {
                argument = read_input(source);
                if (!argument)
                    return false;
            }
            const bool append = kind == Operation::unary_call_add && input(usize(1)).is_String();
            if (!context.try_unary_method(append ? input(usize(1)) : result, *code_,
                                          load[1].operand, {base, load->operand},
                                          {argument, source.operand}, append))
                return false;
            pc_ += usize(append ? 4 : 3);
            if (!append)
                ++stack_top_;
            return true;
        };
        auto try_direct_call = [this, &context, read_input] [[gnu::always_inline]] (
                                   const Operation *field, Value &callee, Value &receiver) {
            if (field->flags != Operation::repeated_binary_call)
                return false;
            const auto *first = read_input(field[1]);
            const auto *second = read_input(field[2]);
            constexpr unsigned count = 3;
            if (!first || !second ||
                !context.try_binary_call(callee, callee, *first, *second, &receiver, count))
                return false;
            receiver.release_owned_payload();
            pc_ += usize(count);
            return true;
        };
        auto compare_slot = [&](const Operation *test, double left, double right) {
            const auto operation = static_cast<Punctuator>(test[2].operand.to_primitive());
            pc_ += usize(3);
            if (!operators::compare_numbers(operation, left, right))
                jump(context, test[3].operand);
        };
        auto apply_constant = [&] [[gnu::always_inline]] (
                                  Punctuator op, Value & left, const Value &right,
                                  rstd::uint64_t counted, rstd::uint64_t folded) {
            const bool numbers = left.is_Number() && right.is_Number();
            const bool strings = op == Punctuator::Plus && left.is_String() && right.is_String();
            if ((!numbers && !strings && !operators::is_strict_comparison(op)) ||
                !context.try_charge_instructions(counted, folded))
                return false;
            if (numbers)
                operators::apply_number_binary(op, left, right.as_Number().value);
            else if (strings)
                operators::try_string_add(op, left, right);
            else
                left.replace_Boolean(operators::strict_comparison(op, left, right));
            return true;
        };
        while (pc_ < instructions.len()) {
            const auto *cursor = &instructions[pc_++];
            const auto &instruction = *cursor;
            if (!context.try_charge_instructions(1)) [[unlikely]]
                rstd_try(context.tick(instruction.span));
            const auto argument = instruction.operand;
            const auto &span = instruction.span;
            switch (instruction.op) {
            case Op::Constant:
                if (instruction.flags == Operation::store_local) {
                    const auto slot = cursor[1].operand.to_primitive();
                    if ((!initialized || initialized[slot]) &&
                        context.try_charge_instructions(1, 1)) {
                        locals[slot] = constants[argument.to_primitive()];
                        pc_ += usize(2);
                        break;
                    }
                }
                output() = constants[argument.to_primitive()];
                ++stack_top_;
                break;
            case Op::LoadParameterBinding:
                // Preserve the strict function's single declarative lookup at this span.
                if (!context.try_charge_fused_steps(1))
                    rstd_try(context.tick_fused_step(span));
                output() = *read_slot(argument);
                ++stack_top_;
                break;
            case Op::LocalIteration: {
                if (!instruction.flags || !context.can_repeat_locally())
                    break;
                const auto *test = &instructions[argument];
                const auto *left = read_slot(test->operand);
                const auto *right = read_input(test[1]);
                if (!left || !left->is_Number() || !right || !right->is_Number() ||
                    !context.try_charge_instructions(5, instruction.flags))
                    break;
                auto &slot = locals[test->operand.to_primitive()].as_Number().value;
                slot = operators::update_number(slot, (cursor[1].flags & 1u) != 0);
                jump(context, argument);
                ++pc_;
                compare_slot(test, slot, right->as_Number().value);
                break;
            }
            case Op::LoadBindingSlot:
                if (!context.try_charge_fused_steps(instruction.flags)) [[unlikely]]
                    rstd_try(context.charge_lookup(span, instruction.flags));
                if (!push_slot(argument)) [[unlikely]]
                    return Ok(context.uninitialized_local(slots[argument].name));
                break;
            case Op::LoadSlot:
                if (!push_slot(argument)) [[unlikely]]
                    return Ok(context.uninitialized_local(slots[argument].name));
                // Each verified load has a successor. Leave a TDZ or budget failure at its own PC.
                if (cursor[1].op == Op::LoadSlot && cursor[2].op == Op::Constant) {
                    const auto *value = read_slot(cursor[1].operand);
                    if (value && context.try_charge_instructions(2)) {
                        output() = *value;
                        output(usize(1)) = constants[cursor[2].operand.to_primitive()];
                        stack_top_ += usize(2);
                        pc_ += usize(2);
                    }
                }
                break;
            case Op::AddSlotConstantDrop: {
                if ((!initialized || initialized[argument.to_primitive()]) &&
                    slots[argument].kind != SlotKind::Const) {
                    auto &target = locals[argument.to_primitive()];
                    const auto &rhs = constants[instructions[pc_].operand.to_primitive()];
                    if (apply_constant(Punctuator::Plus, target, rhs, 0, 4)) {
                        pc_ += usize(4);
                        break;
                    }
                }
                if (!push_slot(argument)) [[unlikely]]
                    return Ok(context.uninitialized_local(slots[argument].name));
                break;
            }
            case Op::DiscardCompletion:
                locals[argument.to_primitive()].replace_Undefined();
                if (context.try_charge_fused_steps(1)) {
                    ++pc_;
                    drop();
                } else {
                    rstd_try(discard_fused_result(context));
                }
                break;
            case Op::StoreSlotDrop:
            case Op::StoreSlot:
                if (initialized && !initialized[argument.to_primitive()]) [[unlikely]]
                    return Ok(context.uninitialized_local(slots[argument].name));
                if (slots[argument].kind == SlotKind::Const) [[unlikely]]
                    return Ok(context.immutable_local(slots[argument].name));
                if (instruction.op == Op::StoreSlotDrop && context.try_charge_fused_steps(1)) {
                    pop_into(locals[argument.to_primitive()]);
                    ++pc_;
                    break;
                }
                locals[argument.to_primitive()] = operand(usize(1));
                if (instruction.op == Op::StoreSlotDrop)
                    rstd_try(discard_fused_result(context));
                break;
            case Op::InitSlot:
                if (initialized[argument.to_primitive()]) [[unlikely]]
                    return Err(Diagnostic{DiagnosticKind::HostError, span,
                                          "bytecode slot is already initialized"_str});
                pop_into(locals[argument.to_primitive()]);
                initialized[argument.to_primitive()] = true;
                break;
            case Op::ResetSlot:
                locals[argument.to_primitive()] = Value{};
                initialized[argument.to_primitive()] = false;
                break;
            case Op::ResolveBindingUpdateDiscard:
            case Op::ResolveBindingUpdate: {
                const bool discard = instruction.op == Op::ResolveBindingUpdateDiscard;
                const auto flags = instructions[pc_].flags;
                double result;
                auto update = [&](double &number, rstd::uint64_t lookup_steps) {
                    if (!context.try_charge_instructions(discard ? 2 : 1,
                                                         lookup_steps + (discard ? 1 : 0)))
                        return false;
                    result = Code::update_binding_number(number, flags);
                    return true;
                };
                if (context.try_update_number(*code_, argument, update)) {
                    if (discard) {
                        locals[cursor[2].operand.to_primitive()].replace_Undefined();
                        pc_ += usize(3);
                    } else {
                        push(Value::Number(result));
                        ++pc_;
                    }
                    break;
                }
                [[fallthrough]];
            }
            case Op::AdvanceIteration:
            case Op::ResolveBindingUpdateDrop: {
                const bool iteration = instruction.op == Op::AdvanceIteration;
                const bool loop = instruction.op == Op::ResolveBindingUpdateDrop &&
                                  instruction.flags == Operation::advance_binding;
                if ((iteration || loop) && context.can_repeat_locally()) {
                    const auto *binding = iteration ? cursor + 1 : cursor;
                    const bool increment = (binding[1].flags & 1u) != 0;
                    double next;
                    auto advance = [&](double &number, rstd::uint64_t lookup_steps) {
                        // Jump, both loads and comparison count. Update, drop and branch fold.
                        // A fused NextIteration also counts the binding resolution.
                        if (!context.try_charge_instructions(iteration ? 5 : 4, lookup_steps + 3))
                            return false;
                        number = next = operators::update_number(number, increment);
                        return true;
                    };
                    if (context.try_advance_binding(*code_, binding->operand, advance)) {
                        const auto header = binding[3].operand;
                        const auto *test = &instructions[header];
                        const auto &right = constants[test[1].operand.to_primitive()];
                        jump(context, header);
                        ++pc_;
                        compare_slot(test, next, right.as_Number().value);
                        break;
                    }
                }
                if (iteration)
                    break;
                [[fallthrough]];
            }
            case Op::LoadBindingReference:
            case Op::ResolveName:
            case Op::ResolveBinding: {
                if (instruction.op == Op::LoadBindingReference) {
                    auto target = context.try_prepare_and_load_binding(*code_, argument, output());
                    if (target.is_some()) {
                        references_.push(SavedReference::Binding(rstd::move(*target), argument));
                        ++stack_top_;
                        ++pc_;
                        break;
                    }
                }
                if (instruction.op == Op::ResolveBinding &&
                    instruction.flags == Operation::direct_binding_store) {
                    const auto *input = read_input(cursor[1]);
                    if (input && context.try_store_binding(*code_, argument, *input, 2, 1)) {
                        pc_ += usize(3);
                        break;
                    }
                }
                if (instruction.op == Op::ResolveBindingUpdateDrop) {
                    const bool increment = (instructions[pc_].flags & 1u) != 0;
                    auto update = [&context, increment](double &number,
                                                        rstd::uint64_t lookup_steps) {
                        if (!context.try_charge_fused_steps(lookup_steps + 2))
                            return false;
                        number = operators::update_number(number, increment);
                        return true;
                    };
                    if (context.try_update_number(*code_, argument, update)) {
                        pc_ += usize(2);
                        break;
                    }
                }
                auto target = instruction.op == Op::ResolveName
                                  ? None<BindingTarget>()
                                  : context.try_prepare_binding(*code_, argument);
                if (target.is_some()) {
                    // Reentry during the RHS can relink the same code for a different closure.
                    references_.push(SavedReference::Binding(rstd::move(*target), argument));
                } else {
                    auto result = rstd_try(
                        instruction.op == Op::ResolveName
                            ? context.resolve_name(
                                  constants[argument.to_primitive()].as_String().value, span)
                            : context.resolve_binding(*code_, argument, span));
                    if (result.is_Abrupt())
                        return Ok(rstd::move(result.as_Abrupt().completion));
                    push_reference(rstd::move(result.as_Reference().value));
                }
                if (instruction.op == Op::ResolveBindingUpdateDrop) {
                    const auto &update = instructions[pc_++];
                    rstd_try(context.tick_fused_step(update.span));
                    auto completion = rstd_try(update_reference(context, update));
                    if (completion.abrupt())
                        return Ok(rstd::move(completion));
                    rstd_try(discard_fused_result(context));
                }
                break;
            }
            case Op::StoreReferenceDrop:
            case Op::StoreReference: {
                const auto &value = input(usize(1));
                if (!try_store_reference(context, value)) {
                    auto result =
                        rstd_try(context.store_reference(full_reference(context), value, span));
                    if (result.abrupt())
                        return Ok(rstd::move(result));
                }
                drop_reference();
                if (instruction.flags == Operation::store_local) {
                    const auto slot = cursor[1].operand.to_primitive();
                    if ((!initialized || initialized[slot]) &&
                        context.try_charge_instructions(1, 1)) {
                        pop_into(locals[slot]);
                        pc_ += usize(2);
                    }
                } else if (instruction.op == Op::StoreReferenceDrop) {
                    if (context.try_charge_fused_steps(1)) {
                        ++pc_;
                        drop();
                    } else {
                        rstd_try(discard_fused_result(context));
                    }
                }
                break;
            }
            case Op::LoadBindingSlotNumber:
                if (!context.try_charge_fused_steps(instruction.flags)) [[unlikely]]
                    rstd_try(context.charge_lookup(span, instruction.flags));
                [[fallthrough]];
            case Op::LoadSlotNumber: {
                const auto *base = read_slot(argument);
                if (!base) [[unlikely]]
                    return Ok(context.uninitialized_local(slots[argument].name));
                auto &destination = output();
                destination = *base;
                ++stack_top_;
                apply_number_constants(destination, cursor + 1);
                break;
            }
            case Op::LoadSlotCall: {
                const auto *callee = read_slot(argument);
                if (!callee) [[unlikely]]
                    return Ok(context.uninitialized_local(slots[argument].name));
                if (instruction.flags == 2) {
                    if (!call_pair(cursor, *callee))
                        push(*callee);
                    break;
                }
                const auto *value = read_input(cursor[2]);
                const auto &receiver = constants[cursor[1].operand.to_primitive()];
                unsigned remaining = 3;
                if (cursor[2].op == Op::LoadSlotNumber) {
                    const auto count = rstd::uint64_t(cursor[3].flags) + 2;
                    if (!value || !value->is_Number() || !context.try_charge_instructions(count)) {
                        push(*callee);
                        break;
                    }
                    auto &computed = output(usize(2));
                    computed = *value;
                    Code::evaluate_number_constants(computed, cursor + 3, constants);
                    value = &computed;
                    pc_ += usize(count);
                    remaining = 1;
                }
                const auto call = value
                                      ? context.try_slot_call(output(), *callee, *value, remaining)
                                      : SlotCall::Miss;
                if (call == SlotCall::Miss) {
                    output() = *callee;
                    // A computed argument is already in its final slot. Resume at Call.
                    if (remaining == 1) {
                        output(usize(1)) = receiver;
                        stack_top_ += usize(3);
                        break;
                    }
                } else {
                    pc_ += usize(remaining);
                    if (call == SlotCall::Thrown) [[unlikely]]
                        return Ok(Completion::throw_(rstd::move(output())));
                    if (call == SlotCall::Linked) {
                        auto &target = output();
                        target = *callee;
                        output(usize(1)) = receiver;
                        auto &arg = output(usize(2));
                        if (remaining != 1)
                            arg = *value;
                        stack_top_ += usize(3);
                        const auto &site = instructions[pc_ - usize(1)];
                        if (rstd_try(context.call_linked(target, receiver, arg, site.span)))
                            return Ok(Completion::throw_(rstd::move(target)));
                        truncate_stack(stack_top_ - usize(2));
                        break;
                    }
                }
                ++stack_top_;
                break;
            }
            case Op::LoadSlotElement: {
                const auto *base = read_slot(argument);
                if (!base) [[unlikely]]
                    return Ok(context.uninitialized_local(slots[argument].name));
                const auto *key = read_input(cursor[1]);
                if (!base->is_Object() || !key || !key->is_Number()) {
                    push(*base);
                    break;
                }
                const auto object = base->as_Object().id;
                const auto index = element_key(key->as_Number().value, cursor, constants);
                const auto offset = instruction.flags;
                const auto &access = cursor[offset];
                if (access.op == Op::ResolveProperty) {
                    if (access.flags == Operation::direct_element_store) {
                        const auto *value = read_input(cursor[offset + 1]);
                        if (value &&
                            context.try_store_array_element(object, index, *value, offset + 2, 1)) {
                            pc_ += usize(offset + 3);
                            break;
                        }
                    }
                    if (context.try_charge_instructions(offset)) {
                        references_.push(SavedReference::Indexed(object, index));
                        pc_ += usize(offset);
                        break;
                    }
                } else if (context.try_load_array_element(object, index, offset, [&](auto &&value) {
                               output() = rstd::forward<decltype(value)>(value);
                           })) {
                    ++stack_top_;
                    if (access.op == Op::LoadPropertyForCall)
                        push(*base);
                    pc_ += usize(offset);
                    break;
                }
                push(*base);
                break;
            }
            case Op::LoadSlotProperty:
            case Op::LoadSlotMethod: {
                const auto *base = read_slot(argument);
                if (!base) [[unlikely]]
                    return Ok(context.uninitialized_local(slots[argument].name));
                const bool method = instruction.op == Op::LoadSlotMethod;
                auto &destination = output();
                if (method && try_unary_method(cursor, base, destination))
                    break;
                auto *receiver = method ? &output(usize(1)) : nullptr;
                if (context.try_load_slot_property(*base, *code_, cursor[1].operand, destination,
                                                   receiver)) {
                    ++pc_;
                    ++stack_top_;
                    if (method && !try_direct_call(cursor + 1, destination, *receiver))
                        ++stack_top_;
                } else {
                    push(*base);
                }
                break;
            }
            case Op::LoadBindingMethod:
                if (try_unary_method(cursor, nullptr, output()))
                    break;
                [[fallthrough]];
            case Op::LoadBindingProperty:
            case Op::LoadBindingNumber:
            case Op::LoadBinding:
            case Op::LoadBindingForCall: {
                const bool property = instruction.op == Op::LoadBindingProperty ||
                                      instruction.op == Op::LoadBindingMethod;
                const bool for_call = instruction.op == Op::LoadBindingForCall ||
                                      instruction.op == Op::LoadBindingMethod;
                auto &destination = output();
                auto *receiver = for_call ? &output(usize(1)) : nullptr;
                auto loaded = context.try_load_binding(*code_, argument, destination, receiver,
                                                       property ? &cursor[1].operand : nullptr);
                if (loaded == BindingLoad::Miss) [[unlikely]] {
                    const bool thrown = rstd_try(context.load_binding(
                        *code_, argument, span, destination, property ? nullptr : receiver,
                        instruction.flags == 1));
                    if (thrown) {
                        ++stack_top_;
                        return Ok(Completion::throw_(pop()));
                    }
                }
                if (loaded == BindingLoad::Property) {
                    ++pc_;
                    if (for_call && try_direct_call(cursor + 1, destination, *receiver)) {
                        ++stack_top_;
                        break;
                    }
                } else if (instruction.op == Op::LoadBindingForCall) {
                    if (instruction.flags == Operation::unary_call) {
                        const auto *input = read_input(cursor[1]);
                        if (input && context.try_unary_call(destination, destination, *receiver,
                                                            *input, 0, 2)) {
                            receiver->release_owned_payload();
                            pc_ += usize(2);
                            ++stack_top_;
                            break;
                        }
                    } else if (instruction.flags >= Operation::binding_arguments &&
                               context.can_repeat_locally()) {
                        load_binding_arguments(context, destination, *receiver,
                                               instruction.flags - Operation::binding_arguments);
                        break;
                    }
                } else if (instruction.op == Op::LoadBindingNumber)
                    apply_number_constants(destination, cursor + 1);
                stack_top_ += for_call && (!property || loaded == BindingLoad::Property) ? usize(2)
                                                                                         : usize(1);
                break;
            }
            case Op::ResolveProperty: {
                const auto &base = input(usize(2));
                const auto &key = input(usize(1));
                if (base.is_Object() && key.is_Number()) {
                    if (instruction.flags == Operation::direct_element_store) {
                        const auto *value = read_input(cursor[1]);
                        if (value &&
                            context.try_store_array_element(base.as_Object().id,
                                                            key.as_Number().value, *value, 2, 1)) {
                            truncate_stack(stack_top_ - usize(2));
                            pc_ += usize(3);
                            break;
                        }
                    }
                    references_.push(
                        SavedReference::Indexed(base.as_Object().id, key.as_Number().value));
                } else {
                    push_reference(context.property_reference(base, key));
                }
                truncate_stack(stack_top_ - usize(2));
                break;
            }
            case Op::LoadProperty:
            case Op::LoadPropertyForCall: {
                const bool for_call = instruction.op == Op::LoadPropertyForCall;
                const bool thrown = rstd_try(
                    context.load_property(value_slot(stack_top_ - usize(2)),
                                          value_slot(stack_top_ - usize(1)), span, for_call));
                if (!for_call || thrown)
                    drop();
                if (thrown)
                    return Ok(Completion::throw_(pop()));
                break;
            }
            case Op::LoadNamedProperty:
            case Op::LoadNamedPropertyForCall: {
                const auto for_call = instruction.op == Op::LoadNamedPropertyForCall;
                const bool thrown = rstd_try(
                    context.load_named_property(value_slot(stack_top_ - usize(1)), *code_, argument,
                                                for_call ? &value_slot(stack_top_) : nullptr));
                if (thrown)
                    return Ok(Completion::throw_(pop()));
                if (for_call)
                    ++stack_top_;
                break;
            }
            case Op::CallRepeated: {
                const auto start = stack_top_ - usize(4);
                if (context.try_binary_call(value_slot(start), value_slot(start), operand(usize(2)),
                                            operand(usize(1)))) {
                    truncate_stack(start + usize(1));
                    break;
                }
            }
                [[fallthrough]];
            case Op::Call:
            case Op::CallEval:
            case Op::TailCall: {
                const auto consumed = argument + usize(2);
                const auto start = stack_top_ - consumed;
                const auto arguments = call_arguments(instruction);
                auto &callee = input(consumed);
                const auto &receiver = input(consumed - usize(1));
                if (instruction.op == Op::TailCall)
                    return context.tail_call(callee, receiver, arguments, span);
                // Keep the entire window live until the callee slot holds the outcome.
                const bool thrown =
                    rstd_try(instruction.op == Op::CallEval
                                 ? context.call_eval(callee, receiver, arguments, span)
                                 : context.call(callee, receiver, arguments, span));
                if (thrown)
                    return Ok(Completion::throw_(rstd::move(callee)));
                consume_argument_list(instruction);
                truncate_stack(start + usize(1));
                break;
            }
            case Op::Drop:
                drop();
                break;
            case Op::Dup:
                push(operand(usize(1)));
                break;
            case Op::Swap: {
                rstd::swap(value_slot(stack_top_ - usize(1)), value_slot(stack_top_ - usize(2)));
                break;
            }
            case Op::BinaryConstant: {
                auto &left = input(usize(1));
                const auto &right = constants[argument.to_primitive()];
                const auto operation = static_cast<Punctuator>(cursor[1].operand.to_primitive());
                if (apply_constant(operation, left, right, 1, 0))
                    ++pc_;
                else
                    push(right);
                break;
            }
            case Op::CompareSlotJumpIfFalse: {
                const auto *left = read_slot(argument);
                if (!left) [[unlikely]]
                    return Ok(context.uninitialized_local(slots[argument].name));
                const auto *right = read_input(cursor[1]);
                // The second load and comparison are counted. The folded branch only costs a step.
                if (left->is_Number() && right && right->is_Number() &&
                    context.try_charge_instructions(2, 1)) {
                    compare_slot(cursor, left->as_Number().value, right->as_Number().value);
                } else {
                    push(*left);
                }
                break;
            }
            case Op::CompareJumpIfFalse: {
                const auto &left = input(usize(2));
                const auto &right = input(usize(1));
                if (left.is_Number() && right.is_Number() && context.try_charge_fused_steps(1)) {
                    const auto &branch = instructions[pc_++];
                    const auto operation = static_cast<Punctuator>(argument.to_primitive());
                    const bool condition = operators::compare_numbers(
                        operation, left.as_Number().value, right.as_Number().value);
                    stack_top_ = stack_top_ - usize(2);
                    if (!condition)
                        jump(context, branch.operand);
                    break;
                }
            }
                [[fallthrough]];
            case Op::BinaryInt32:
            case Op::Binary:
            case Op::Compound: {
                auto operation = static_cast<Punctuator>(argument.to_primitive());
                if (instruction.op == Op::Compound)
                    operation = operators::assignment_operation(operation);
                const auto right = stack_top_ - usize(1);
                auto &left = input(usize(2));
                const auto &rhs = input(usize(1));
                if (left.is_Number() && rhs.is_Number()) {
                    operators::apply_number_binary(operation, left, rhs.as_Number().value);
                    stack_top_ = right;
                    break;
                }
                if (operators::is_strict_comparison(operation)) {
                    left.replace_Boolean(operators::strict_comparison(operation, left, rhs));
                    drop();
                    break;
                }
                if (instruction.op == Op::Compound && instruction.flags == Operation::store_local &&
                    operation == Punctuator::Plus && left.is_String() && rhs.is_String()) {
                    const auto slot = cursor[1].operand.to_primitive();
                    auto &target = locals[slot];
                    if ((!initialized || initialized[slot]) &&
                        context.try_charge_instructions(1, 1)) {
                        // The right operand may already have changed the local.
                        target = rstd::move(left);
                        target.as_String().value.append(rhs.as_String().value);
                        left.release_owned_payload();
                        drop();
                        --stack_top_;
                        pc_ += usize(2);
                        break;
                    }
                }
                if (operators::try_string_add(operation, left, rhs)) {
                    drop();
                    break;
                }
                auto result = rstd_try(context.binary(operation, left, rhs, span));
                if (result.abrupt())
                    return Ok(rstd::move(result));
                replace_operands(usize(2), rstd::move(result).take_value());
                break;
            }
            case Op::UpdateBindingSlot:
                if (!context.try_charge_fused_steps(instruction.update_lookups() + 1))
                    [[unlikely]] {
                    rstd_try(context.charge_lookup(span, instruction.update_lookups()));
                    rstd_try(context.tick_fused_step(cursor[1].span));
                }
                ++pc_;
                [[fallthrough]];
            case Op::UpdateSlotLoop:
            case Op::UpdateSlotDrop:
            case Op::UpdateSlot: {
                if (initialized && !initialized[argument.to_primitive()]) [[unlikely]]
                    return Ok(context.uninitialized_local(slots[argument].name));
                const bool increment = (instruction.flags & 1u) != 0;
                const bool prefix = (instruction.flags & 2u) != 0;
                auto &target = locals[argument.to_primitive()];
                if (target.is_Number()) {
                    if (slots[argument].kind == SlotKind::Const) [[unlikely]]
                        return Ok(context.immutable_local(slots[argument].name));
                    auto &slot = target.as_Number().value;
                    auto previous = slot;
                    auto next = operators::update_number(previous, increment);
                    if (instruction.op == Op::UpdateSlotLoop) {
                        const auto header = cursor[2].operand;
                        const auto *test = &instructions[header];
                        const auto *right = read_input(test[1]);
                        // Count the jump, both loads and comparison. Drop and branch only cost
                        // steps.
                        if (right && right->is_Number() && context.try_charge_instructions(4, 2)) {
                            slot = next;
                            jump(context, header);
                            ++pc_;
                            compare_slot(test, next, right->as_Number().value);
                            // These bodies cannot collect or re-enter. The back edge just polled.
                            if ((instruction.flags &
                                 (Operation::binding_store_loop | Operation::accumulation_loop |
                                  Operation::element_store_loop |
                                  Operation::element_accumulation_loop)) &&
                                pc_ == header + usize(4) && scopes_.is_empty() &&
                                context.can_repeat_locally()) {
                                if (instruction.flags & Operation::accumulation_loop)
                                    accumulate_loop(context, header, slot, increment, *right);
                                else if (instruction.flags & Operation::binding_store_loop)
                                    store_loop(context, header, slot, increment, *right);
                                else
                                    element_loop(context, header, slot, increment, *right,
                                                 instruction.flags & Operation::element_store_loop);
                            }
                            break;
                        }
                    }
                    if (instruction.op != Op::UpdateSlot && context.try_charge_fused_steps(1)) {
                        slot = next;
                        ++pc_;
                        break;
                    }
                    slot = next;
                    push(Value::Number(prefix ? next : previous));
                } else {
                    auto result = rstd_try(context.to_numeric(
                        target, instruction.op == Op::UpdateBindingSlot ? cursor[1].span : span));
                    if (result.abrupt())
                        return Ok(rstd::move(result));
                    auto next = context.update_numeric(*result.value(), increment);
                    if (slots[argument].kind == SlotKind::Const) [[unlikely]]
                        return Ok(context.immutable_local(slots[argument].name));
                    target = next;
                    push(prefix ? rstd::move(next) : rstd::move(result).take_value());
                }
                if (instruction.op != Op::UpdateSlot)
                    rstd_try(discard_fused_result(context));
                break;
            }
            case Op::Jump:
                jump(context, argument);
                break;
            case Op::JumpIfFalse: {
                const bool condition = operand(usize(1)).to_boolean();
                drop();
                if (!condition)
                    jump(context, argument);
                break;
            }
            case Op::Return:
                if (context.return_slot) {
                    pop_into(*context.return_slot);
                    return Ok<Completion, Diagnostic>(Completion::normal());
                }
                return Ok(Completion::return_(pop()));
            case Op::Yield:
                if (code_->suspension_mode() == SuspensionMode::Yield) {
                    // The traced operand becomes the result of the yield expression on resume.
                    yielded_operand_ = true;
                    return Ok(Completion::normal());
                }
                [[fallthrough]];
            default: {
                auto exit = rstd_try(dispatch_extended(context, instruction));
                if (exit.is_some())
                    return Ok(rstd::move(*exit));
                break;
            }
            }
        }
        return Err(Diagnostic{DiagnosticKind::HostError,
                              {},
                              "bytecode execution ran past the final instruction"_str});
    }

    void initialize_lexicals(const Code &code) {
        for (const auto &slot : code.slots())
            initialized_.push(slot.kind == SlotKind::Parameter || slot.kind == SlotKind::Var);
    }
    void initialize(const Code &code) {
        code_ = &code;
        pc_ = usize();
        stack_top_ = code.slots().len();
        value_limit_ = stack_top_ + code.max_stack();
        const auto reused_locals = values_.len() < stack_top_ ? values_.len() : stack_top_;
        for (usize index{}; index < reused_locals; ++index)
            value_slot(index) = Value{};
        if (values_.len() < value_limit_) {
            values_.reserve(value_limit_ - values_.len());
            while (values_.len() < value_limit_)
                values_.emplace_back();
        }
        if (code.has_lexical_slots()) {
            initialized_.reserve(stack_top_);
            initialize_lexicals(code);
        }
        if (code.max_references() != usize())
            references_.reserve(code.max_references());
        if (code.iterator_slots() != usize()) {
            iterators_.reserve(code.iterator_slots());
            for (usize i{}; i < code.iterator_slots(); ++i)
                iterators_.push(None());
        }
    }
    auto can_reuse_storage() const -> bool {
        return values_.capacity() <= usize(256) && references_.capacity() <= usize(64) &&
               iterators_.capacity() <= usize(64) && scopes_.capacity() <= usize(64) &&
               argument_lists_.capacity() <= usize(64) && pending_exits_.capacity() <= usize(64);
    }
    void clear_for_reuse() {
        truncate_stack(usize());
        borrowed_parameters_ = {};
        initialized_.clear();
        references_.clear();
        argument_lists_.clear();
        pending_exits_.clear();
        iterators_.clear();
        scopes_.clear();
        outer_scope_ = None();
        continuation_ = None();
        yielded_operand_ = false;
        code_ = nullptr;
    }

    inline void copy_parameters(slice<Value> arguments, usize first) {
        const auto parameters = code_->parameter_count();
        const auto count = parameters < arguments.len() ? parameters : arguments.len();
        for (usize index = first; index < count; ++index)
            value_slot(index) = arguments[index];
    }

  public:
    class Buffer;

    explicit Frame(const Code &code) { initialize(code); }
    Frame(const Frame &) = delete;
    auto operator=(const Frame &) -> Frame & = delete;
    Frame(Frame &&) = default;
    auto operator=(Frame &&) -> Frame & = default;

    void bind_parameters(slice<Value> arguments) {
        borrowed_parameters_ = {};
        copy_parameters(arguments, usize());
    }
    // The caller keeps its arguments live and stationary until synchronous execution returns.
    inline void bind_call_parameters(slice<Value> arguments) {
        const auto prefix = code_->read_only_parameters();
        const auto count = prefix < arguments.len() ? prefix : arguments.len();
        borrowed_parameters_ =
            count == arguments.len() ? arguments : arguments.get(usize(), count).unwrap();
        copy_parameters(arguments, count);
    }
    void set_parameter(usize slot, Value value) {
        rstd_assert(code_->slots()[slot].kind == SlotKind::Parameter);
        if (slot < borrowed_parameters_.len())
            bind_parameters(borrowed_parameters_);
        value_slot(slot) = rstd::move(value);
    }

    auto span() const -> Span {
        return code_->operations()[pc_ == usize{} ? usize{} : pc_ - usize(1)].span;
    }
    auto suspended() const -> bool {
        return yielded_operand_ ||
               (continuation_.is_some() && (**continuation_).suspension.is_some());
    }
    auto suspension() const -> ExecutionSuspension {
        if (yielded_operand_)
            return {operand(usize(1)), false};
        return *(**continuation_).suspension;
    }
    void resume_next(Value value) {
        if (!yielded_operand_)
            return resume(Completion::normal(rstd::move(value)));
        yielded_operand_ = false;
        value_slot(stack_top_ - usize(1)) = rstd::move(value);
    }
    void resume(Completion completion) {
        if (yielded_operand_) {
            if (!completion.abrupt())
                return resume_next(
                    completion.value().is_some() ? rstd::move(completion).take_value() : Value{});
            yielded_operand_ = false;
            drop();
            continuation().received = Some(rstd::move(completion));
            return;
        }
        rstd_assert(suspended() && (**continuation_).received.is_none());
        auto &state = **continuation_;
        state.suspension = None();
        state.received = Some(rstd::move(completion));
    }
    auto has_binding() const -> bool {
        return continuation_.is_some() && (**continuation_).binding.is_some();
    }
    auto take_binding() -> BindingRequest { return (**continuation_).binding.take().unwrap(); }
    void resume_binding(Completion result) {
        (**continuation_).binding_result = Some(rstd::move(result));
    }
    auto has_class() const -> bool {
        return continuation_.is_some() && (**continuation_).class_request.is_some();
    }
    auto take_class() -> ClassRequest { return (**continuation_).class_request.take().unwrap(); }
    void resume_class(Completion result) {
        (**continuation_).class_result = Some(rstd::move(result));
    }

    template <class V, class E> void trace(V &value, E &environment) const {
        for (const auto &argument : borrowed_parameters_)
            value(argument);
        for (const auto &slot : active_values())
            value(slot);
        for (const auto &reference : references_)
            reference.trace(value, environment);
        for (const auto &arguments : argument_lists_)
            for (const auto &argument : arguments)
                value(argument);
        for (const auto &pending : pending_exits_)
            pending.completion.trace(value);
        for (const auto &iterator : iterators_) {
            if (iterator.is_none())
                continue;
            if (iterator->source.is_Iterator())
                iterator->source.as_Iterator().data.record.trace(value);
            else
                iterator->source.as_Enumeration().state.trace(value);
            if (iterator->current.is_some())
                value(*iterator->current);
        }
        if (continuation_.is_some())
            (**continuation_).trace(value, environment);
        if (outer_scope_.is_some())
            environment(*outer_scope_);
        for (auto scope : scopes_)
            environment(scope);
    }

  private:
    template <class Context> auto run_frame(Context &context) -> Result<Completion, Diagnostic> {
        rstd_assert(!suspended() && !has_binding() && !has_class());
        auto *state = continuation_.is_some() ? &**continuation_ : nullptr;
        if (state && state->binding_result.is_some()) {
            auto completion = state->binding_result.take().unwrap();
            if (completion.abrupt() && !transfer(context, completion))
                return Ok(rstd::move(completion));
        }
        if (state && state->class_result.is_some()) {
            auto completion = state->class_result.take().unwrap();
            if (!completion.abrupt())
                push(*completion.value());
            else if (!transfer(context, completion))
                return Ok(rstd::move(completion));
        }
        if (state && state->awaiting_disposal) {
            state->awaiting_disposal = false;
            --pc_;
        } else if (state && state->received.is_some()) {
            auto received = state->received.take().unwrap();
            if (state->iterator_await.is_some()) {
                rstd_try(context.tick(span()));
                auto completion = rstd_try(resume_iterator(context, rstd::move(received), span()));
                if (completion.abrupt() && !transfer(context, completion))
                    return Ok(rstd::move(completion));
            } else if (state->delegation.is_some()) {
                rstd_try(context.tick(span()));
                auto completion =
                    rstd_try(advance_delegation(context, rstd::move(received), span()));
                if ((completion.abrupt() && !transfer(context, completion)) || suspended())
                    return Ok(rstd::move(completion));
            } else {
                const bool awaited_return = state->awaiting_yield_return;
                state->awaiting_yield_return = false;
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
                           code_->operations()[pc_ - usize(1)].op == Op::Yield) {
                    state->suspension =
                        Some(ExecutionSuspension{*received.value(), false, SuspensionKind::Await});
                    state->awaiting_yield_return = true;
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
    auto active_lexical(EnvironmentId outer) const -> EnvironmentId {
        return scopes_.is_empty() ? outer : scopes_[scopes_.len() - usize(1)];
    }
    template <class Context> inline auto run(Context &context) -> Result<Completion, Diagnostic> {
        if (!scopes_.is_empty())
            restore_scope(context);
        auto result = continuation_.is_none() && code_->handlers().is_empty() ? dispatch(context)
                                                                              : run_frame(context);
        if (result.is_err()) {
            auto error = result.unwrap_err();
            error.set_source(code_->source());
            return Err(rstd::move(error));
        }
        return result;
    }
};

class Frame::Buffer {
    Option<Box<Frame>> frame_;
    rstd::uint64_t value_layout_{};

    auto prepare(const Code &code) -> Frame & {
        if (frame_.is_none())
            frame_ = Some(Box<Frame>::make(code));
        else {
            auto &frame = **frame_;
            rstd_assert(!frame.code_);
            frame.initialized_.clear();
            frame.initialize(code);
        }
        value_layout_ =
            code.has_reusable_slot_layout() && (**frame_).can_reuse_storage() ? code.identity() : 0;
        return **frame_;
    }
    void release_full(Frame &frame) {
        if (frame.can_reuse_storage())
            frame.clear_for_reuse();
        else
            frame_ = None();
    }

  public:
    template <class V, class E> void trace(V &value, E &environment) const {
        if (frame_.is_some() && (**frame_).code_)
            (**frame_).trace(value, environment);
    }

    [[gnu::always_inline]] auto acquire(const Code &code) -> Frame & {
        if (value_layout_ != code.identity()) [[unlikely]]
            return prepare(code);
        auto &frame = **frame_;
        rstd_assert(!frame.code_);
        frame.code_ = &code;
        return frame;
    }
    [[gnu::always_inline]] void release() {
        auto &frame = **frame_;
        if (!value_layout_) [[unlikely]]
            return release_full(frame);
        if (!frame.references_.is_empty()) [[unlikely]]
            frame.references_.clear();
        const auto slots = frame.code_->slots();
        frame.truncate_stack(slots.len());
        const auto first = frame.borrowed_parameters_.len();
        for (auto index = first; index < frame.stack_top_; ++index) {
            frame.values_.data()[index.to_primitive()].replace_Undefined();
            if (!frame.initialized_.is_empty())
                frame.initialized_[index] = !has_lexical_slot(slots[index].kind);
        }
        frame.borrowed_parameters_ = {};
        frame.pc_ = {};
        frame.code_ = nullptr;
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
    auto active_lexical() const -> EnvironmentId { return frame_.active_lexical(context_.lexical); }
    auto span() const -> Span { return frame_.span(); }
    auto source() const -> const Source & { return code_->source(); }
    auto script_body() const -> bool { return script_body_; }
    auto started() const -> bool { return started_; }
    auto resuming() const -> bool { return resuming_; }
    auto suspended() const -> bool { return frame_.suspended(); }
    auto suspension() const -> ExecutionSuspension { return frame_.suspension(); }
    void resume_next(Value value) {
        resuming_ = true;
        frame_.resume_next(rstd::move(value));
    }
    void resume(Completion completion) {
        resuming_ = true;
        frame_.resume(rstd::move(completion));
    }
    auto has_binding() const -> bool { return frame_.has_binding(); }
    auto take_binding() -> BindingRequest { return frame_.take_binding(); }
    void resume_binding(Completion completion) { frame_.resume_binding(rstd::move(completion)); }
    auto has_class() const -> bool { return frame_.has_class(); }
    auto take_class() -> ClassRequest { return frame_.take_class(); }
    void resume_class(Completion completion) { frame_.resume_class(rstd::move(completion)); }
    void bind_parameters(slice<Value> arguments) { frame_.bind_parameters(arguments); }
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
