module;
#include <rstd/macro.hpp>

export module vecjs:execution.interpreter.expression;
export import :execution.interpreter.request;

export import :execution.environment.reference;
export import :execution.context.data;
export import :core.array.iterator.record;
export import :execution.interpreter.suspension;

import rstd;

using namespace rstd::prelude;
using namespace rstd::literals;

export namespace vecjs {
struct SuperCallState {
    EnvironmentId environment;
    Value constructor;
    Value callee;
    Value new_target;
    template <class V, class E> void trace(V &value, E &env) const {
        env(environment);
        value(constructor);
        value(callee);
        value(new_target);
    }
};
class ExpressionExecution {
    enum class Position {
        Enter,
        Pass,
        YieldOperand,
        YieldReady,
        YieldResume,
        YieldReturn,
        AwaitOperand,
        ImportSpecifier,
        ImportOptions,
        DelegateResume,
        AsyncDelegateResume,
        MemberBase,
        MemberKey,
        PrivateBase,
        SuperKey,
        PrivateIn,
        Unary,
        UnaryValue,
        Left,
        Right,
        Condition,
        AssignReference,
        AssignRight,
        AssignPut,
        UpdateReference,
        UpdateNumber,
        UpdatePut,
        Destructure,
        DestructureAfter,
        Callee,
        CallStart,
        Arguments,
        ArgumentAfter,
        SpreadNext,
        Invoke,
        ChainBase,
        ChainNext,
        ChainKey,
        ArrayNext,
        ArrayAfter,
        ObjectNext,
        ObjectKey,
        ObjectProperty,
        ObjectValue,
        ObjectSpread,
        TemplateNext,
        TemplateAfter
    };
    struct Frame {
        ExpressionId expression;
        ExpressionMode mode;
        Position position{Position::Enter};
        Option<JsString> name;
        OperandResult operand{OperandResult::Value(Value{})};
        Value value;
        Value key;
        Value receiver;
        Vec<Value> arguments;
        Option<IteratorRecordData> iterator;
        Option<AsyncIteratorDelegationData> async_delegate;
        Option<SuperCallState> super_call;
        usize index{};
        usize argument{};
        rstd::uint64_t length{};
        bool direct_eval{};
    };
    Script script_;
    Option<FunctionId> function_;
    Option<CallRequest> tail_call_;
    ExecutionContext context_;
    Vec<Frame> frames_;
    OperandResult result_{OperandResult::Value(Value{})};
    Option<Diagnostic> failure_;
    Option<ExecutionSuspension> suspension_;
    Option<BindingRequest> binding_request_;
    Option<ClassRequest> class_request_;
    bool waiting_{};
    bool running_{};
    bool consumed_{};

    void push(ExpressionId expression, ExpressionMode mode = ExpressionMode::Value,
              Option<JsString> name = None()) {
        frames_.push(Frame{.expression = expression, .mode = mode, .name = rstd::move(name)});
    }
    auto span() const -> Span {
        const auto &frame = frames_[frames_.len() - usize(1)];
        const auto &expression = script_.expression(frame.expression);
        if (frame.position == Position::SpreadNext || frame.position == Position::ArrayAfter ||
            frame.position == Position::ArgumentAfter) {
            if (expression.data.is_Array())
                return expression.data.as_Array().elements[frame.index]->span;
            if (!expression.data.is_TaggedTemplate())
                return call_arguments(frame)[frame.argument].span;
        }
        return expression.span;
    }
    auto value() const -> Value { return result_.as_Value().value; }
    static auto logical(Punctuator op) -> bool {
        return op == Punctuator::And || op == Punctuator::Or || op == Punctuator::Nullish ||
               op == Punctuator::AndAssign || op == Punctuator::OrAssign ||
               op == Punctuator::NullishAssign;
    }
    static auto short_circuit(Punctuator op, const Value &value) -> bool {
        return ((op == Punctuator::And || op == Punctuator::AndAssign) && !value.to_boolean()) ||
               ((op == Punctuator::Or || op == Punctuator::OrAssign) && value.to_boolean()) ||
               ((op == Punctuator::Nullish || op == Punctuator::NullishAssign) &&
                !value.is_Null() && !value.is_Undefined());
    }
    template <class Context>
    auto finish(Context &context, OperandResult result) -> Result<rstd::empty, Diagnostic> {
        result_ = rstd::move(result);
        auto roots = context.retain(*this);
        if (frames_[frames_.len() - usize(1)].mode == ExpressionMode::Value &&
            result_.is_Reference())
            result_ = OperandResult::from_completion(rstd_try(context.get(result_, span())));
        (void)frames_.pop().unwrap();
        return Ok(rstd::empty{});
    }
    template <class Context>
    auto finish(Context &context, Completion result) -> Result<rstd::empty, Diagnostic> {
        return finish(context, OperandResult::from_completion(rstd::move(result)));
    }
    template <class Context>
    auto finish(Context &context, Value result) -> Result<rstd::empty, Diagnostic> {
        return finish(context, OperandResult::Value(rstd::move(result)));
    }
    auto call_arguments(const Frame &frame) const -> slice<ExpressionElement> {
        const auto &data = script_.expression(frame.expression).data;
        if (data.is_Call())
            return data.as_Call().arguments.as_slice();
        if (data.is_New())
            return data.as_New().arguments.as_slice();
        if (data.is_SuperCall())
            return data.as_SuperCall().arguments.as_slice();
        return data.as_OptionalChain().links[frame.index].data.as_Call().arguments.as_slice();
    }
    template <class Context>
    auto append(Context &context, Frame &frame, Value value, Span span)
        -> Result<Completion, Diagnostic> {
        if (script_.expression(frame.expression).data.is_Array())
            return context.array_append(frame.value, frame.length++, rstd::move(value), span);
        frame.arguments.push(rstd::move(value));
        return Ok(Completion::normal());
    }
    void after_element(Frame &frame) {
        if (script_.expression(frame.expression).data.is_Array()) {
            ++frame.index;
            frame.position = Position::ArrayNext;
        } else {
            ++frame.argument;
            frame.position = Position::Arguments;
        }
    }
    template <class Context>
    auto start_spread(Context &context, Frame &frame, Span span)
        -> Result<rstd::empty, Diagnostic> {
        auto acquired = rstd_try(context.get_iterator(value(), span));
        if (acquired.is_Abrupt())
            return finish(context, rstd::move(acquired.as_Abrupt().completion));
        frame.iterator = Some(rstd::move(acquired.as_Iterator().record));
        frame.position = Position::SpreadNext;
        return Ok(rstd::empty{});
    }
    template <class Context> auto advance(Context &context) -> Result<rstd::empty, Diagnostic> {
        auto &frame = frames_[frames_.len() - usize(1)];
        auto location = span();
        const auto &data = script_.expression(frame.expression).data;
        if (result_.is_Abrupt() && frame.position != Position::DelegateResume &&
            frame.position != Position::YieldResume &&
            frame.position != Position::AsyncDelegateResume)
            return finish(context, rstd::move(result_));
        switch (frame.position) {
        case Position::AwaitOperand:
            suspension_ = Some(ExecutionSuspension{value(), false, SuspensionKind::Await});
            frame.position = Position::Pass;
            break;
        case Position::ImportSpecifier:
            frame.value = value();
            if (data.as_ImportCall().options.is_some()) {
                frame.position = Position::ImportOptions;
                push(*data.as_ImportCall().options);
            } else {
                return finish(context,
                              rstd_try(context.dynamic_import(frame.value, Value{}, location)));
            }
            break;
        case Position::ImportOptions:
            return finish(context,
                          rstd_try(context.dynamic_import(frame.value, value(), location)));
        case Position::YieldOperand:
            if (data.as_Yield().delegate) {
                if (context_.generator_kind == GeneratorKind::Async) {
                    auto acquired = rstd_try(context.get_async_iterator(value(), location));
                    if (acquired.is_Abrupt())
                        return finish(context, rstd::move(acquired.as_Abrupt().completion));
                    frame.async_delegate = Some(
                        AsyncIteratorDelegationData{rstd::move(acquired.as_Iterator().record)});
                    result_ = OperandResult::Value(Value{});
                    frame.position = Position::AsyncDelegateResume;
                    break;
                }
                auto acquired = rstd_try(context.get_iterator(value(), location));
                if (acquired.is_Abrupt())
                    return finish(context, rstd::move(acquired.as_Abrupt().completion));
                frame.iterator = Some(rstd::move(acquired.as_Iterator().record));
                result_ = OperandResult::Value(Value{});
                frame.position = Position::DelegateResume;
            } else if (context_.generator_kind == GeneratorKind::Async) {
                suspension_ = Some(ExecutionSuspension{value(), false, SuspensionKind::Await});
                frame.position = Position::YieldReady;
            } else {
                suspension_ = Some(ExecutionSuspension{value()});
                frame.position = Position::Pass;
            }
            break;
        case Position::YieldReady:
            suspension_ = Some(ExecutionSuspension{value()});
            frame.position = Position::YieldResume;
            break;
        case Position::YieldResume:
            if (result_.is_Abrupt() &&
                result_.as_Abrupt().completion.kind() == CompletionKind::Return) {
                suspension_ = Some(ExecutionSuspension{*result_.as_Abrupt().completion.value(),
                                                       false, SuspensionKind::Await});
                result_ = OperandResult::Value(Value{});
                frame.position = Position::YieldReturn;
            } else
                return finish(context, rstd::move(result_));
            break;
        case Position::YieldReturn:
            return finish(context, Completion::return_(value()));
        case Position::AsyncDelegateResume: {
            auto received = result_.is_Abrupt() ? rstd::move(result_.as_Abrupt().completion)
                                                : Completion::normal(value());
            auto result = rstd_try(
                context.delegate_async(*frame.async_delegate, rstd::move(received), location));
            result_ = OperandResult::Value(Value{});
            if (result.is_Complete())
                return finish(context, rstd::move(result.as_Complete().completion));
            suspension_ = result.is_Await()
                              ? Some(ExecutionSuspension{result.as_Await().value, false,
                                                         SuspensionKind::Await})
                              : Some(ExecutionSuspension{result.as_Yield().result});
            break;
        }
        case Position::DelegateResume: {
            auto received = result_.is_Abrupt() ? rstd::move(result_.as_Abrupt().completion)
                                                : Completion::normal(value());
            auto result =
                rstd_try(context.delegate(*frame.iterator, rstd::move(received), location));
            result_ = OperandResult::Value(Value{});
            if (result.is_Complete())
                return finish(context, rstd::move(result.as_Complete().completion));
            suspension_ = Some(ExecutionSuspension{result.as_Yield().result, true});
            break;
        }
        case Position::Pass:
            return finish(context, rstd::move(result_));
        case Position::MemberBase:
            frame.value = value();
            frame.position = Position::MemberKey;
            push(data.as_Member().key);
            break;
        case Position::MemberKey:
            return finish(context, OperandResult::Reference(
                                       Reference::property(frame.value, value(), context_.strict)));
        case Position::PrivateBase:
            return finish(context, OperandResult::Reference(context.private_reference(
                                       value(), data.as_PrivateMember().name)));
        case Position::SuperKey:
            return finish(context, OperandResult::Reference(context.super_reference(
                                       frame.value, frame.receiver, value())));
        case Position::PrivateIn:
            return finish(
                context, rstd_try(context.private_in(data.as_PrivateIn().name, value(), location)));
        case Position::Unary: {
            auto op = data.as_Unary().op;
            if (op == UnaryOperator::Delete)
                return finish(context,
                              result_.is_Reference()
                                  ? rstd_try(context.remove(result_.as_Reference().value, location))
                                  : Completion::normal(Value::Boolean(true)));
            if (op == UnaryOperator::TypeOf && result_.is_Reference() &&
                result_.as_Reference().value.base.is_Unresolvable())
                return finish(context, Value::String(JsString::from_utf8("undefined"_str)));
            result_ = OperandResult::from_completion(rstd_try(context.get(result_, location)));
            frame.position = Position::UnaryValue;
            break;
        }
        case Position::UnaryValue:
            return finish(context, rstd_try(context.unary(data.as_Unary().op, value(), location)));
        case Position::Left: {
            frame.value = value();
            if (data.is_Binary() && short_circuit(data.as_Binary().op, frame.value))
                return finish(context, frame.value);
            frame.position = Position::Right;
            push(data.is_Binary() ? data.as_Binary().right : data.as_Relation().right);
            break;
        }
        case Position::Right:
            if (data.is_Relation())
                return finish(context, rstd_try(context.relation(data.as_Relation().op, frame.value,
                                                                 value(), location)));
            if (logical(data.as_Binary().op) || data.as_Binary().op == Punctuator::Comma)
                return finish(context, value());
            return finish(context, rstd_try(context.binary(data.as_Binary().op, frame.value,
                                                           value(), location)));
        case Position::Condition:
            frame.position = Position::Pass;
            push(value().to_boolean() ? data.as_Conditional().consequent
                                      : data.as_Conditional().alternate);
            break;
        case Position::AssignReference: {
            frame.operand = rstd::move(result_);
            const auto &assignment = data.as_Assignment();
            auto op = assignment.op;
            if (op != Punctuator::Assign) {
                auto previous = rstd_try(context.get(frame.operand, location));
                if (previous.abrupt())
                    return finish(context, rstd::move(previous));
                frame.value = *previous.value();
                if (short_circuit(op, frame.value))
                    return finish(context, frame.value);
            }
            Option<JsString> name;
            const auto &target = script_.expression(assignment.target).data;
            if ((op == Punctuator::Assign || logical(op)) && target.is_Identifier())
                name = Some(JsString(target.as_Identifier().name));
            frame.position = Position::AssignRight;
            push(assignment.value, ExpressionMode::Value, rstd::move(name));
            break;
        }
        case Position::AssignRight: {
            auto op = data.as_Assignment().op;
            if (op != Punctuator::Assign && !logical(op))
                result_ = OperandResult::from_completion(
                    rstd_try(context.compound(op, frame.value, value(), location)));
            frame.position = Position::AssignPut;
            break;
        }
        case Position::AssignPut:
            return finish(context, rstd_try(context.put(frame.operand.as_Reference().value, value(),
                                                        location)));
        case Position::UpdateReference:
            frame.operand = rstd::move(result_);
            result_ =
                OperandResult::from_completion(rstd_try(context.get(frame.operand, location)));
            frame.position = Position::UpdateNumber;
            break;
        case Position::UpdateNumber:
            result_ =
                OperandResult::from_completion(rstd_try(context.to_numeric(value(), location)));
            frame.position = Position::UpdatePut;
            break;
        case Position::UpdatePut: {
            auto previous = value();
            const auto &update = data.as_Update();
            auto next =
                previous.is_BigInt()
                    ? Value::BigInt(
                          update.increment
                              ? previous.as_BigInt().value.add(JsBigInt::from_u64(1))
                              : previous.as_BigInt().value.subtract(JsBigInt::from_u64(1)))
                    : Value::Number(previous.as_Number().value + (update.increment ? 1 : -1));
            auto result = rstd_try(
                context.put(frame.operand.as_Reference().value, rstd::move(next), location));
            return finish(context, result.abrupt() || update.prefix ? rstd::move(result)
                                                                    : Completion::normal(previous));
        }
        case Position::Destructure:
            frame.value = value();
            frame.position = Position::DestructureAfter;
            binding_request_ = Some(BindingRequest{script_, data.as_Destructure().pattern,
                                                   context.snapshot(), frame.value, false});
            waiting_ = true;
            break;
        case Position::DestructureAfter:
            return finish(context, Completion::normal(frame.value));
        case Position::Callee: {
            frame.operand = rstd::move(result_);
            auto result = rstd_try(context.get(frame.operand, location));
            if (result.abrupt())
                return finish(context, rstd::move(result));
            frame.value = *result.value();
            if (frame.operand.is_Reference()) {
                const auto &ref = frame.operand.as_Reference().value;
                frame.receiver = context.call_receiver(ref);
                frame.direct_eval = data.is_Call() && context.direct_eval(ref, frame.value);
            }
            frame.position = Position::CallStart;
            break;
        }
        case Position::CallStart:
            frame.arguments = Vec<Value>{};
            frame.argument = usize();
            frame.position = Position::Arguments;
            if (data.is_TaggedTemplate())
                frame.arguments.push(
                    rstd_try(context.template_object(script_, data.as_TaggedTemplate().literal)));
            break;
        case Position::Arguments: {
            if (data.is_TaggedTemplate()) {
                const auto &substitutions = script_.expression(data.as_TaggedTemplate().literal)
                                                .data.as_Template()
                                                .substitutions;
                if (frame.argument == substitutions.len())
                    frame.position = Position::Invoke;
                else {
                    frame.position = Position::ArgumentAfter;
                    push(substitutions[frame.argument]);
                }
            } else {
                auto arguments = call_arguments(frame);
                if (frame.argument == arguments.len())
                    frame.position = Position::Invoke;
                else {
                    frame.position = Position::ArgumentAfter;
                    push(arguments[frame.argument].expression);
                }
            }
            break;
        }
        case Position::ArgumentAfter:
            if (!data.is_TaggedTemplate() && call_arguments(frame)[frame.argument].spread)
                return start_spread(context, frame, location);
            frame.arguments.push(value());
            after_element(frame);
            break;
        case Position::SpreadNext: {
            auto next = rstd_try(context.iterator_step(*frame.iterator, location));
            if (next.abrupt())
                return finish(context, rstd::move(next));
            if (next.value().is_none()) {
                frame.iterator = None();
                after_element(frame);
            } else {
                result_ = OperandResult::Value(*next.value());
                auto roots = context.retain(*this);
                auto added = rstd_try(append(context, frame, value(), location));
                if (added.abrupt())
                    return finish(context, rstd::move(added));
            }
            break;
        }
        case Position::Invoke: {
            auto chain_link = data.is_OptionalChain() ? Some(frame.index) : None<usize>();
            if (function_.is_some() && !frame.direct_eval &&
                script_.is_tail_call(*function_, frame.expression, chain_link)) {
                auto checked = rstd_try(context.prepare_tail_call(frame.value, location));
                if (checked.abrupt())
                    return finish(context, rstd::move(checked));
                tail_call_ =
                    Some(CallRequest{frame.value, frame.receiver, rstd::move(frame.arguments),
                                     location, context_.realm});
                frames_ = Vec<Frame>{};
                result_ = OperandResult::Value(Value{});
                return Ok(rstd::empty{});
            }
            auto result = data.is_SuperCall()
                              ? rstd_try(context.super_call(*frame.super_call,
                                                            frame.arguments.as_slice(), location))
                              : rstd_try(context.invoke(
                                    frame.value, frame.receiver, frame.arguments.as_slice(),
                                    frame.direct_eval, data.is_New(), location));
            if (!data.is_OptionalChain() || result.abrupt())
                return finish(context, rstd::move(result));
            frame.operand = OperandResult::from_completion(rstd::move(result));
            ++frame.index;
            frame.position = Position::ChainNext;
            break;
        }
        case Position::ChainBase:
            frame.operand = rstd::move(result_);
            frame.position = Position::ChainNext;
            break;
        case Position::ChainNext: {
            const auto &links = data.as_OptionalChain().links;
            if (frame.index == links.len())
                return finish(context, rstd::move(frame.operand));
            const auto &link = links[frame.index];
            auto result = rstd_try(context.get(frame.operand, link.span));
            if (result.abrupt())
                return finish(context, rstd::move(result));
            frame.value = *result.value();
            if (link.optional && (frame.value.is_Null() || frame.value.is_Undefined()))
                return finish(context, Value{});
            if (link.data.is_Member()) {
                frame.position = Position::ChainKey;
                push(link.data.as_Member().key);
            } else if (link.data.is_Private()) {
                frame.operand = OperandResult::Reference(
                    context.private_reference(frame.value, link.data.as_Private().name));
                ++frame.index;
            } else {
                frame.receiver = frame.operand.is_Reference()
                                     ? context.call_receiver(frame.operand.as_Reference().value)
                                     : Value{};
                frame.position = Position::CallStart;
            }
            break;
        }
        case Position::ChainKey:
            frame.operand = OperandResult::Reference(
                Reference::property(frame.value, value(), context_.strict));
            ++frame.index;
            frame.position = Position::ChainNext;
            break;
        case Position::ArrayNext: {
            const auto &elements = data.as_Array().elements;
            if (frame.index == elements.len())
                return finish(context, frame.value);
            if (elements[frame.index].is_none()) {
                auto result = rstd_try(context.array_hole(frame.value, ++frame.length, location));
                if (result.abrupt())
                    return finish(context, rstd::move(result));
                ++frame.index;
            } else {
                frame.position = Position::ArrayAfter;
                push(elements[frame.index]->expression);
            }
            break;
        }
        case Position::ArrayAfter: {
            if (data.as_Array().elements[frame.index]->spread)
                return start_spread(context, frame, location);
            auto added = rstd_try(append(context, frame, value(), location));
            if (added.abrupt())
                return finish(context, rstd::move(added));
            after_element(frame);
            break;
        }
        case Position::ObjectNext: {
            const auto &entries = data.as_Object().entries;
            if (frame.index == entries.len())
                return finish(context, frame.value);
            const auto &entry = entries[frame.index];
            frame.position = entry.is_Spread() ? Position::ObjectSpread : Position::ObjectKey;
            push(entry.is_Spread() ? entry.as_Spread().expression : entry.as_Property().key);
            break;
        }
        case Position::ObjectSpread: {
            auto result = rstd_try(context.copy_properties(
                frame.value, value(), data.as_Object().entries[frame.index].as_Spread().span));
            if (result.abrupt())
                return finish(context, rstd::move(result));
            ++frame.index;
            frame.position = Position::ObjectNext;
            break;
        }
        case Position::ObjectKey: {
            auto result = rstd_try(context.to_key(value(), location));
            if (result.abrupt())
                return finish(context, rstd::move(result));
            frame.key = *result.value();
            frame.position = Position::ObjectProperty;
            break;
        }
        case Position::ObjectProperty: {
            const auto &entry = data.as_Object().entries[frame.index].as_Property();
            if (entry.kind == ObjectEntryKind::Method) {
                auto result = context.define_method(
                    script_, script_.expression(entry.value).data.as_Function().function,
                    frame.value, frame.key);
                if (result.abrupt())
                    return finish(context, rstd::move(result));
                ++frame.index;
                frame.position = Position::ObjectNext;
            } else {
                frame.position = Position::ObjectValue;
                auto name = entry.kind == ObjectEntryKind::Prototype
                                ? None<JsString>()
                                : Some(context.key_name(frame.key));
                push(entry.value, ExpressionMode::Value, rstd::move(name));
            }
            break;
        }
        case Position::ObjectValue: {
            auto kind = data.as_Object().entries[frame.index].as_Property().kind;
            context.define_property(frame.value, frame.key, value(), kind);
            ++frame.index;
            frame.position = Position::ObjectNext;
            break;
        }
        case Position::TemplateNext: {
            const auto &literal = data.as_Template();
            if (frame.index == literal.substitutions.len())
                return finish(context, frame.value);
            frame.position = Position::TemplateAfter;
            push(literal.substitutions[frame.index]);
            break;
        }
        case Position::TemplateAfter: {
            auto converted = rstd_try(context.to_string(value(), location));
            if (converted.abrupt())
                return finish(context, rstd::move(converted));
            frame.value =
                Value::String(frame.value.as_String()
                                  .value.concat(converted.value()->as_String().value)
                                  .concat(*data.as_Template().parts[++frame.index].cooked));
            frame.position = Position::TemplateNext;
            break;
        }
        case Position::Enter:
            switch (data.tag()) {
            case ExpressionData::Tag::Await:
                frame.position = Position::AwaitOperand;
                push(data.as_Await().operand);
                break;
            case ExpressionData::Tag::ImportCall:
                frame.position = Position::ImportSpecifier;
                push(data.as_ImportCall().specifier);
                break;
            case ExpressionData::Tag::Yield:
                frame.position = Position::YieldOperand;
                if (data.as_Yield().operand.is_some())
                    push(*data.as_Yield().operand);
                else
                    result_ = OperandResult::Value(Value{});
                break;

            case ExpressionData::Tag::Class:
                frame.position = Position::Pass;
                class_request_ = Some(ClassRequest{script_, data.as_Class().definition,
                                                   context.snapshot(), rstd::move(frame.name)});
                waiting_ = true;
                break;
            case ExpressionData::Tag::Identifier: {
                auto result = rstd_try(context.resolve(data.as_Identifier().name, location));
                return finish(
                    context,
                    result.is_Abrupt()
                        ? OperandResult::Abrupt(rstd::move(result.as_Abrupt().completion))
                        : OperandResult::Reference(rstd::move(result.as_Reference().value)));
            }
            case ExpressionData::Tag::Member:
                frame.position = Position::MemberBase;
                push(data.as_Member().base);
                break;
            case ExpressionData::Tag::PrivateMember:
                frame.position = Position::PrivateBase;
                push(data.as_PrivateMember().base);
                break;
            case ExpressionData::Tag::SuperProperty: {
                auto receiver = context.super_receiver();
                if (receiver.abrupt())
                    return finish(context, rstd::move(receiver));
                frame.receiver = *receiver.value();
                frame.value = context.home_object();
                frame.position = Position::SuperKey;
                push(data.as_SuperProperty().key);
                break;
            }
            case ExpressionData::Tag::PrivateIn:
                frame.position = Position::PrivateIn;
                push(data.as_PrivateIn().object);
                break;
            case ExpressionData::Tag::Parenthesized: {
                auto mode = frame.mode;
                auto name = rstd::move(frame.name);
                frame.position = Position::Pass;
                push(data.as_Parenthesized().inner, mode, rstd::move(name));
                break;
            }
            case ExpressionData::Tag::Conditional:
                frame.position = Position::Condition;
                push(data.as_Conditional().condition);
                break;
            case ExpressionData::Tag::Unary:
                frame.position = Position::Unary;
                push(data.as_Unary().operand, (data.as_Unary().op == UnaryOperator::Delete ||
                                               data.as_Unary().op == UnaryOperator::TypeOf)
                                                  ? ExpressionMode::Operand
                                                  : ExpressionMode::Value);
                break;
            case ExpressionData::Tag::Binary:
            case ExpressionData::Tag::Relation:
                frame.position = Position::Left;
                push(data.is_Binary() ? data.as_Binary().left : data.as_Relation().left);
                break;
            case ExpressionData::Tag::Assignment:
                frame.position = Position::AssignReference;
                push(data.as_Assignment().target, ExpressionMode::Operand);
                break;
            case ExpressionData::Tag::Update:
                frame.position = Position::UpdateReference;
                push(data.as_Update().target, ExpressionMode::Operand);
                break;
            case ExpressionData::Tag::Destructure:
                frame.position = Position::Destructure;
                push(data.as_Destructure().value);
                break;
            case ExpressionData::Tag::OptionalChain:
                frame.position = Position::ChainBase;
                push(data.as_OptionalChain().base, ExpressionMode::Operand);
                break;
            case ExpressionData::Tag::Call:
            case ExpressionData::Tag::New:
            case ExpressionData::Tag::TaggedTemplate:
                frame.position = Position::Callee;
                push(data.is_New()    ? data.as_New().callee
                     : data.is_Call() ? data.as_Call().callee
                                      : data.as_TaggedTemplate().callee,
                     data.is_New() ? ExpressionMode::Value : ExpressionMode::Operand);
                break;
            case ExpressionData::Tag::SuperCall:
                frame.super_call = Some(context.prepare_super_call());
                frame.position = Position::CallStart;
                break;
            case ExpressionData::Tag::Array:
                frame.value = context.make_array();
                frame.position = Position::ArrayNext;
                break;
            case ExpressionData::Tag::Object:
                frame.value = context.make_object();
                frame.position = Position::ObjectNext;
                break;
            case ExpressionData::Tag::Template:
                frame.value = Value::String(*data.as_Template().parts[usize()].cooked);
                frame.position = Position::TemplateNext;
                break;
            default:
                return finish(context,
                              rstd_try(context.leaf(script_, frame.expression, frame.name)));
            }
            break;
        }
        return Ok(rstd::empty{});
    }

  public:
    ExpressionExecution(Script script, ExpressionId expression, ExecutionContext context,
                        ExpressionMode mode = ExpressionMode::Value, Option<JsString> name = None(),
                        Option<FunctionId> function = None())
        : script_(rstd::move(script)), function_(function), context_(rstd::move(context)) {
        push(expression, mode, rstd::move(name));
    }
    ExpressionExecution(ExpressionExecution &&other)
        : script_(rstd::move(other.script_)), function_(other.function_),
          tail_call_(rstd::move(other.tail_call_)), context_(rstd::move(other.context_)),
          frames_(rstd::move(other.frames_)), result_(rstd::move(other.result_)),
          failure_(rstd::move(other.failure_)), suspension_(rstd::move(other.suspension_)),
          binding_request_(rstd::move(other.binding_request_)),
          class_request_(rstd::move(other.class_request_)), waiting_(other.waiting_),
          consumed_(other.consumed_) {
        rstd_assert(!other.running_);
        other.tail_call_ = None();
        other.suspension_ = None();
        other.class_request_ = None();
        other.binding_request_ = None();
        other.waiting_ = false;
        other.result_ = OperandResult::Value(Value{});
        other.failure_ = None();
        other.consumed_ = true;
    }
    auto operator=(ExpressionExecution &&other) -> ExpressionExecution & {
        rstd_assert(!running_ && !other.running_);
        if (this != &other) {
            script_ = rstd::move(other.script_);
            function_ = other.function_;
            tail_call_ = rstd::move(other.tail_call_);
            other.tail_call_ = None();
            context_ = rstd::move(other.context_);
            frames_ = rstd::move(other.frames_);
            result_ = rstd::move(other.result_);
            failure_ = rstd::move(other.failure_);
            suspension_ = rstd::move(other.suspension_);
            other.suspension_ = None();
            binding_request_ = rstd::move(other.binding_request_);
            class_request_ = rstd::move(other.class_request_);
            waiting_ = other.waiting_;
            consumed_ = other.consumed_;
            other.class_request_ = None();
            other.binding_request_ = None();
            other.waiting_ = false;
            other.result_ = OperandResult::Value(Value{});
            other.failure_ = None();
            other.consumed_ = true;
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
                    received.kind() == CompletionKind::Return ||
                    received.kind() == CompletionKind::Throw);
        suspension_ = None();
        result_ = OperandResult::from_completion(rstd::move(received));
    }
    auto logical_depth() const -> unsigned {

        return static_cast<unsigned>(frames_.len().to_primitive());
    }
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
        result_ = OperandResult::from_completion(rstd::move(result));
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
        result_ = result.abrupt() ? OperandResult::Abrupt(rstd::move(result))
                                  : OperandResult::Value(Value{});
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
    auto result() const -> const OperandResult & {
        rstd_assert(completed() && !consumed_);
        return result_;
    }
    auto take_result() && -> OperandResult {
        rstd_assert(completed() && !consumed_);
        consumed_ = true;
        auto result = rstd::move(result_);
        result_ = OperandResult::Value(Value{});
        return result;
    }
    template <class V, class E> void trace(V &value, E &environment) const {
        if (tail_call_.is_some())
            tail_call_->trace(value);
        if (!frames_.is_empty())
            context_.trace(environment);
        if (binding_request_.is_some())
            binding_request_->trace(value, environment);
        if (class_request_.is_some())
            class_request_->trace(value, environment);
        if (suspension_.is_some())
            value(suspension_->value);
        result_.trace(value, environment);
        for (const auto &frame : frames_) {
            frame.operand.trace(value, environment);
            value(frame.value);
            value(frame.key);
            value(frame.receiver);
            for (const auto &argument : frame.arguments)
                value(argument);
            if (frame.iterator.is_some())
                frame.iterator->trace(value);
            if (frame.async_delegate.is_some())
                frame.async_delegate->trace(value);
            if (frame.super_call.is_some())
                frame.super_call->trace(value, environment);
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
                                  "expression execution is already running"_str});
        if (waiting_ || suspended())
            return Ok(false);
        running_ = true;
        auto work = [&]() -> Result<rstd::empty, Diagnostic> {
            auto roots = context.retain(*this);
            auto count = frames_.len().to_primitive();
            if (count > 0xffffffffu - outer_depth)
                return Err(Diagnostic{DiagnosticKind::ResourceLimit, span(),
                                      "execution depth exceeded"_str});
            auto active = rstd_try(
                context.activate(context_, outer_depth + static_cast<unsigned>(count), span()));
            rstd_try(context.tick(span()));
            rstd_try(advance(context));
            context_ = context.snapshot();
            roots = context.retain(*this);
            return Ok(rstd::empty{});
        }();
        running_ = false;
        if (work.is_err()) {
            auto error = work.unwrap_err();
            error.set_source(script_.source());
            failure_ = Some(Diagnostic(error));
            suspension_ = None();
            binding_request_ = None();
            class_request_ = None();
            waiting_ = false;
            frames_ = Vec<Frame>{};
            result_ = OperandResult::Value(Value{});
            return Err(rstd::move(error));
        }
        return Ok(frames_.is_empty());
    }
};
} // namespace vecjs
