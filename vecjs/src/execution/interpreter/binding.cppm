module;
#include <rstd/macro.hpp>
export module vecjs:execution.interpreter.binding;
export import :execution.interpreter.request;
export import :core.array.iterator.record;
export import :core.object;
import rstd;
using namespace rstd::prelude;
using namespace rstd::literals;

export namespace vecjs {
class BindingExecution {
    enum class Read { Input, Expression, Iterator, IteratorRest, Property, ObjectRest };
    enum class Position {
        Enter,
        ReferenceAfter,
        Read,
        SourceAfter,
        DefaultAfter,
        ValueReady,
        Apply,
        ArrayNext,
        ArrayChildAfter,
        ArrayRestAfter,
        ArrayClose,
        ObjectNext,
        ObjectKeyAfter,
        ObjectKeyConvert,
        ObjectBind,
        ObjectChildAfter,
        ObjectRestAfter,
        RestArrayNext,
        RestObjectCopy
    };
    struct Frame {
        PatternId pattern;
        PatternId target;
        Read read{Read::Input};
        Position position{Position::Enter};
        usize owner{};
        Option<ExpressionId> source;
        Option<ExpressionId> initializer;
        Option<Reference> reference;
        Value input;
        Value value;
        Value key;
        usize index{};
        rstd::uint64_t length{};
        Vec<PropertyKey> excluded;
        Option<IteratorRecordData> iterator;
        Completion pending{Completion::normal()};
    };
    Script script_;
    ExecutionContext context_;
    bool initialize_{};
    Vec<Frame> frames_;
    Option<ExpressionRequest> request_;
    OperandResult operand_{OperandResult::Value(Value{})};
    Completion result_{Completion::normal()};
    Option<Diagnostic> failure_;
    bool waiting_{};
    bool running_{};
    bool consumed_{};
    auto span() const -> Span {
        return script_.pattern(frames_[frames_.len() - usize(1)].pattern).span;
    }
    auto inferred_name(PatternId target) const -> Option<JsString> {
        const auto *name = script_.binding_identifier(target);
        return name ? Some(JsString(*name)) : None<JsString>();
    }
    template <class Context>
    void evaluate(Context &context, ExpressionId expression, Position after,
                  ExpressionMode mode = ExpressionMode::Value, Option<JsString> name = None()) {
        frames_[frames_.len() - usize(1)].position = after;
        request_ = Some(
            ExpressionRequest{script_, expression, context.snapshot(), mode, rstd::move(name)});
        waiting_ = true;
        result_ = Completion::normal();
        operand_ = OperandResult::Value(Value{});
    }
    void push(PatternId pattern, Read read) {
        auto owner = frames_.len() - usize(1);
        frames_.push(Frame{.pattern = pattern, .target = pattern, .read = read, .owner = owner});
    }
    void finish(Completion result) {
        result_ = rstd::move(result);
        (void)frames_.pop().unwrap();
    }
    void complete(Completion result) {
        auto &frame = frames_[frames_.len() - usize(1)];
        if (frame.iterator.is_some() && !frame.iterator->done) {
            frame.pending = rstd::move(result);
            result_ = Completion::normal();
            frame.position = Position::ArrayClose;
        } else
            finish(rstd::move(result));
    }
    template <class Context> auto advance(Context &context) -> Result<rstd::empty, Diagnostic> {
        auto &frame = frames_[frames_.len() - usize(1)];
        auto location = span();
        if (result_.abrupt()) {
            complete(rstd::move(result_));
            return Ok(rstd::empty{});
        }
        const auto &data = script_.pattern(frame.target).data;
        switch (frame.position) {
        case Position::Enter: {
            const auto &original = script_.pattern(frame.pattern).data;
            if (original.is_Default()) {
                frame.target = original.as_Default().target;
                frame.initializer = Some(ExpressionId(original.as_Default().initializer));
            }
            const auto &target = script_.pattern(frame.target).data;
            if (target.is_Target())
                evaluate(context, target.as_Target().expression, Position::ReferenceAfter,
                         ExpressionMode::Operand);
            else
                frame.position = Position::Read;
            break;
        }
        case Position::ReferenceAfter:
            frame.reference = Some(rstd::move(operand_.as_Reference().value));
            operand_ = OperandResult::Value(Value{});
            frame.position = Position::Read;
            break;
        case Position::Read:
            switch (frame.read) {
            case Read::Input:
                frame.value = frame.input;
                frame.position = Position::ValueReady;
                break;
            case Read::Expression:
                evaluate(context, *frame.source, Position::SourceAfter, ExpressionMode::Value,
                         inferred_name(frame.target));
                break;
            case Read::Iterator: {
                auto &record = *frames_[frame.owner].iterator;
                auto read = record.done ? Completion::normal(Value{})
                                        : rstd_try(context.iterator_step(record, location));
                if (read.abrupt())
                    finish(rstd::move(read));
                else {
                    frame.value = read.value().is_some() ? *read.value() : Value{};
                    frame.position = Position::ValueReady;
                }
                break;
            }
            case Read::IteratorRest:
                frame.value = context.make_array();
                frame.position = Position::RestArrayNext;
                break;
            case Read::Property: {
                const auto &owner = frames_[frame.owner];
                auto read = rstd_try(context.pattern_property(owner.value, owner.key, location));
                if (read.abrupt())
                    finish(rstd::move(read));
                else {
                    frame.value = *read.value();
                    frame.position = Position::ValueReady;
                }
                break;
            }
            case Read::ObjectRest:
                frame.value = context.make_object();
                frame.position = Position::RestObjectCopy;
                break;
            }
            break;
        case Position::SourceAfter:
            frame.value = *result_.value();
            frame.position = Position::ValueReady;
            break;
        case Position::ValueReady:
            if (frame.value.is_Undefined() && frame.initializer.is_some())
                evaluate(context, *frame.initializer, Position::DefaultAfter, ExpressionMode::Value,
                         inferred_name(frame.target));
            else
                frame.position = Position::Apply;
            break;
        case Position::DefaultAfter:
            frame.value = *result_.value();
            frame.position = Position::Apply;
            break;
        case Position::Apply:
            if (frame.reference.is_some()) {
                auto result = initialize_
                                  ? context.initialize_reference(*frame.reference, frame.value)
                                  : rstd_try(context.put(*frame.reference, frame.value, location));
                finish(rstd::move(result));
            } else if (data.is_Array()) {
                auto acquired = rstd_try(context.get_iterator(frame.value, location));
                if (acquired.is_Abrupt())
                    finish(rstd::move(acquired.as_Abrupt().completion));
                else {
                    frame.iterator = Some(rstd::move(acquired.as_Iterator().record));
                    frame.position = Position::ArrayNext;
                }
            } else {
                auto checked = context.require_pattern_object(frame.value);
                if (checked.abrupt())
                    finish(rstd::move(checked));
                else
                    frame.position = Position::ObjectNext;
            }
            break;
        case Position::ArrayNext: {
            const auto &array = data.as_Array();
            if (frame.index < array.elements.len()) {
                const auto &element = array.elements[frame.index];
                if (element.is_none()) {
                    auto skipped = frame.iterator->done
                                       ? Completion::normal()
                                       : rstd_try(context.iterator_skip(*frame.iterator, location));
                    ++frame.index;
                    if (skipped.abrupt())
                        complete(rstd::move(skipped));
                } else {
                    frame.position = Position::ArrayChildAfter;
                    push(*element, Read::Iterator);
                }
            } else if (array.rest.is_some()) {
                frame.position = Position::ArrayRestAfter;
                push(*array.rest, Read::IteratorRest);
            } else
                complete(Completion::normal());
            break;
        }
        case Position::ArrayChildAfter:
            ++frame.index;
            frame.position = Position::ArrayNext;
            break;
        case Position::ArrayRestAfter:
        case Position::ObjectRestAfter:
            complete(Completion::normal());
            break;
        case Position::ArrayClose: {
            auto result = rstd_try(
                context.close_iterator(*frame.iterator, rstd::move(frame.pending), location));
            finish(rstd::move(result));
            break;
        }
        case Position::RestArrayNext: {
            auto &record = *frames_[frame.owner].iterator;
            if (record.done) {
                frame.position = Position::ValueReady;
                break;
            }
            auto next = rstd_try(context.iterator_step(record, location));
            if (next.abrupt())
                finish(rstd::move(next));
            else if (next.value().is_none())
                frame.position = Position::ValueReady;
            else {
                result_ = rstd::move(next);
                auto roots = context.retain(*this);
                auto added = rstd_try(
                    context.array_append(frame.value, frame.length++, *result_.value(), location));
                if (added.abrupt())
                    finish(rstd::move(added));
            }
            break;
        }
        case Position::ObjectNext: {
            const auto &object = data.as_Object();
            if (frame.index < object.properties.len())
                evaluate(context, object.properties[frame.index].key, Position::ObjectKeyAfter);
            else if (object.rest.is_some()) {
                frame.position = Position::ObjectRestAfter;
                push(*object.rest, Read::ObjectRest);
            } else
                complete(Completion::normal());
            break;
        }
        case Position::ObjectKeyAfter:
            frame.key = *result_.value();
            frame.position = Position::ObjectKeyConvert;
            break;
        case Position::ObjectKeyConvert: {
            auto converted = rstd_try(context.to_key(frame.key, location));
            if (converted.abrupt())
                complete(rstd::move(converted));
            else {
                frame.key = *converted.value();
                frame.position = Position::ObjectBind;
            }
            break;
        }
        case Position::ObjectBind:
            frame.position = Position::ObjectChildAfter;
            push(data.as_Object().properties[frame.index].value, Read::Property);
            break;
        case Position::ObjectChildAfter:
            frame.excluded.push(PropertyKey::from_value(frame.key));
            ++frame.index;
            frame.position = Position::ObjectNext;
            break;
        case Position::RestObjectCopy: {
            const auto &owner = frames_[frame.owner];
            auto copied = rstd_try(context.pattern_rest(frame.value, owner.value,
                                                        owner.excluded.as_slice(), location));
            if (copied.abrupt())
                finish(rstd::move(copied));
            else
                frame.position = Position::ValueReady;
            break;
        }
        }
        return Ok(rstd::empty{});
    }
    void clear() {
        frames_ = Vec<Frame>{};
        request_ = None();
        operand_ = OperandResult::Value(Value{});
        result_ = Completion::normal();
        waiting_ = false;
    }

  public:
    // A simple parameter visits Enter, ReferenceAfter, Read, ValueReady and Apply.
    // Evaluating its identifier performs one expression step and one local lookup.
    static constexpr unsigned simple_parameter_steps = 5 + 1 + 1;
    static constexpr unsigned simple_parameter_depth = 2;

    // A frame slot needs the same interruption points as a declarative identifier.
    template <class Enter, class Tick>
    static auto charge_local_identifier(const Script &script, PatternId pattern, Enter enter,
                                        Tick tick) -> Result<rstd::empty, Diagnostic> {
        const auto &target = script.pattern(pattern);
        auto binding = enter();
        rstd_try(tick(target.span));
        {
            auto expression = enter();
            const auto span = script.expression(target.data.as_Target().expression).span;
            rstd_try(tick(span));
            rstd_try(tick(span));
        }
        for (unsigned i = 3; i < simple_parameter_steps; ++i)
            rstd_try(tick(target.span));
        return Ok(rstd::empty{});
    }

    explicit BindingExecution(BindingRequest request)
        : script_(rstd::move(request.script)), context_(rstd::move(request.context)),
          initialize_(request.initialize) {
        frames_.push(Frame{.pattern = request.pattern,
                           .target = request.pattern,
                           .read = request.source.is_some() ? Read::Expression : Read::Input,
                           .source = rstd::move(request.source),
                           .initializer = rstd::move(request.initializer),
                           .input = rstd::move(request.value)});
    }
    BindingExecution(BindingExecution &&other)
        : script_(rstd::move(other.script_)), context_(rstd::move(other.context_)),
          initialize_(other.initialize_), frames_(rstd::move(other.frames_)),
          request_(rstd::move(other.request_)), operand_(rstd::move(other.operand_)),
          result_(rstd::move(other.result_)), failure_(rstd::move(other.failure_)),
          waiting_(other.waiting_), consumed_(other.consumed_) {
        rstd_assert(!other.running_);
        other.clear();
        other.failure_ = None();
        other.consumed_ = true;
    }
    auto operator=(BindingExecution &&other) -> BindingExecution & {
        rstd_assert(!running_ && !other.running_);
        if (this != &other) {
            script_ = rstd::move(other.script_);
            context_ = rstd::move(other.context_);
            initialize_ = other.initialize_;
            frames_ = rstd::move(other.frames_);
            request_ = rstd::move(other.request_);
            operand_ = rstd::move(other.operand_);
            result_ = rstd::move(other.result_);
            failure_ = rstd::move(other.failure_);
            waiting_ = other.waiting_;
            consumed_ = other.consumed_;
            other.clear();
            other.failure_ = None();
            other.consumed_ = true;
        }
        return *this;
    }
    auto logical_depth() const -> unsigned {
        return static_cast<unsigned>(frames_.len().to_primitive());
    }
    auto waiting() const -> bool { return waiting_; }
    auto has_expression() const -> bool { return request_.is_some(); }
    auto take_expression() -> ExpressionRequest {
        rstd_assert(waiting_ && request_.is_some() && !running_);
        auto request = rstd::move(*request_);
        request_ = None();
        return request;
    }
    void resume_expression(OperandResult result) {
        rstd_assert(waiting_ && request_.is_none() && !running_);
        waiting_ = false;
        if (result.is_Reference())
            operand_ = rstd::move(result);
        else
            result_ = result.is_Abrupt() ? rstd::move(result.as_Abrupt().completion)
                                         : Completion::normal(result.as_Value().value);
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
    template <class V, class E> void trace(V &value, E &environment) const {
        if (!frames_.is_empty())
            context_.trace(environment);
        if (request_.is_some())
            request_->trace(value, environment);
        result_.trace(value);
        operand_.trace(value, environment);
        for (const auto &frame : frames_) {
            value(frame.input);
            value(frame.value);
            value(frame.key);
            if (frame.reference.is_some())
                frame.reference->trace(value, environment);
            if (frame.iterator.is_some())
                frame.iterator->trace(value);
            for (const auto &key : frame.excluded)
                value(key.value());
            frame.pending.trace(value);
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
                                  "binding execution is already running"_str});
        if (waiting_)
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
            return Ok(rstd::empty{});
        }();
        running_ = false;
        if (work.is_err()) {
            auto error = work.unwrap_err();
            error.set_source(script_.source());
            failure_ = Some(Diagnostic(error));
            clear();
            return Err(rstd::move(error));
        }
        return Ok(frames_.is_empty());
    }
};
} // namespace vecjs
