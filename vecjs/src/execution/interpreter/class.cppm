module;
#include <rstd/enum.hpp>
#include <rstd/macro.hpp>
export module vecjs:execution.interpreter.class_;
export import :execution.interpreter.request;
export import :execution.interpreter.elements;
import rstd;
using namespace rstd::prelude;
using namespace rstd::literals;
export namespace vecjs {
class ClassStaticElement {
    RSTD_ENUM(ClassStaticElement, (Field, (ClassFieldDefinition field;)),
              (Block, (Value function;)))
  public:
    template <class V> void trace(V &value) const {
        if (is_Field())
            as_Field().field.trace(value);
        else
            value(as_Block().function);
    }
};
class ClassExecution {
    enum class Position {
        Enter,
        HeritageAfter,
        HeritageCheck,
        Prototype,
        Constructor,
        Element,
        KeyAfter,
        KeyConvert,
        Member,
        Install,
        StaticMethods,
        StaticElements
    };
    struct Frame {
        ClassRequest request;
        EnvironmentId outer;
        Position position{Position::Enter};
        Option<EnvironmentId> environment;
        Option<PrivateEnvironment> private_environment;
        Value prototype_parent;
        Value constructor_parent;
        Value prototype;
        Value constructor;
        Value heritage;
        Value key;
        Option<ClassFieldName> name;
        Vec<ClassFieldDefinition> fields;
        Vec<PrivateElement> instance_methods;
        Vec<PrivateElement> static_methods;
        Vec<ClassStaticElement> static_elements;
        usize index{};
        Option<ExpressionRequest> expression;
        OperandResult operand{OperandResult::Value(Value{})};
        bool waiting{};
    };
    Option<Frame> frame_;
    Completion result_{Completion::normal()};
    Option<Diagnostic> failure_;
    bool running_{};
    bool consumed_{};
    void finish(Completion result) {
        result_ = rstd::move(result);
        frame_ = None();
    }
    template <class Context>
    void evaluate(Context &context, ExpressionId expression, Position after,
                  ExpressionMode mode = ExpressionMode::Value) {
        frame_->position = after;
        frame_->expression =
            Some(ExpressionRequest{frame_->request.script, expression, context.snapshot(), mode});
        frame_->operand = OperandResult::Value(Value{});
        frame_->waiting = true;
    }
    auto span() const -> Span {
        const auto &info = frame_->request.script.class_info(frame_->request.definition);
        if (frame_->position == Position::KeyAfter || frame_->position == Position::KeyConvert ||
            frame_->position == Position::Member) {
            const auto &element = info.elements[frame_->index];
            const auto &key =
                element.is_Method() ? element.as_Method().key : element.as_Field().key;
            if (key.is_Public())
                return frame_->request.script.expression(key.as_Public().expression).span;
        }
        return info.span;
    }
    template <class Context> auto advance(Context &context) -> Result<rstd::empty, Diagnostic> {
        auto &frame = *frame_;
        const auto &script = frame.request.script;
        const auto &info = script.class_info(frame.request.definition);
        auto location = span();
        if (frame.operand.is_Abrupt()) {
            finish(rstd::move(frame.operand.as_Abrupt().completion));
            return Ok(rstd::empty{});
        }
        switch (frame.position) {
        case Position::Enter: {
            context.enter_class(info.name);
            frame.environment = Some(context.lexical());
            frame.private_environment = Some(
                frame.request.context.private_environment.extend(info.private_names.as_slice()));
            frame.prototype_parent = context.class_object_prototype();
            frame.constructor_parent = context.class_function_prototype();
            auto roots = context.retain(*this);
            if (info.heritage.is_some())
                evaluate(context, *info.heritage, Position::HeritageAfter, ExpressionMode::Operand);
            else {
                context.set_lexical(frame.outer);
                frame.position = Position::Prototype;
            }
            break;
        }
        case Position::HeritageAfter: {
            context.set_lexical(frame.outer);
            auto result =
                rstd_try(context.get(frame.operand, script.expression(*info.heritage).span));
            if (result.abrupt())
                finish(rstd::move(result));
            else {
                frame.heritage = *result.value();
                frame.operand = OperandResult::Value(Value{});
                frame.position = Position::HeritageCheck;
            }
            break;
        }
        case Position::HeritageCheck:
            if (frame.heritage.is_Null()) {
                frame.prototype_parent = Value::Null();
                frame.position = Position::Prototype;
            } else {
                auto result = rstd_try(context.class_parent(frame.heritage, location));
                if (result.abrupt())
                    finish(rstd::move(result));
                else {
                    frame.prototype_parent = *result.value();
                    frame.constructor_parent = frame.heritage;
                    frame.position = Position::Prototype;
                }
            }
            break;
        case Position::Prototype:
            frame.prototype = context.make_class_prototype(frame.prototype_parent);
            frame.position = Position::Constructor;
            break;
        case Position::Constructor:
            context.set_lexical(*frame.environment);
            context.set_private_environment(*frame.private_environment);
            frame.constructor =
                context.make_class_constructor(script, frame.request.definition, frame.prototype,
                                               frame.constructor_parent, frame.request.name);
            frame.position = Position::Element;
            break;
        case Position::Element:
            if (frame.index == info.elements.len()) {
                frame.index = usize();
                frame.position = Position::Install;
            } else {
                const auto &element = info.elements[frame.index];
                if (element.is_StaticBlock()) {
                    auto block = context.make_class_initializer(
                        script, element.as_StaticBlock().function, frame.constructor, None());
                    frame.static_elements.push(ClassStaticElement::Block(block));
                    ++frame.index;
                } else {
                    const auto &key =
                        element.is_Method() ? element.as_Method().key : element.as_Field().key;
                    if (key.is_Private()) {
                        frame.name = Some(ClassFieldName::Private(
                            frame.private_environment->resolve(key.as_Private().name).unwrap()));
                        frame.position = Position::Member;
                    } else
                        evaluate(context, key.as_Public().expression, Position::KeyAfter);
                }
            }
            break;
        case Position::KeyAfter:
            frame.key = frame.operand.as_Value().value;
            frame.operand = OperandResult::Value(Value{});
            frame.position = Position::KeyConvert;
            break;
        case Position::KeyConvert: {
            auto key = rstd_try(context.to_key(frame.key, location));
            if (key.abrupt())
                finish(rstd::move(key));
            else {
                frame.name = Some(ClassFieldName::Public(PropertyKey::from_value(*key.value())));
                frame.position = Position::Member;
            }
            break;
        }
        case Position::Member: {
            const auto &element = info.elements[frame.index];
            bool is_static =
                element.is_Method() ? element.as_Method().static_ : element.as_Field().static_;
            auto home = is_static ? frame.constructor : frame.prototype;
            auto function_name = frame.name->is_Private()
                                     ? frame.name->as_Private().name.description()
                                     : frame.name->as_Public().key.function_name();
            if (element.is_Method()) {
                auto function = element.as_Method().function;
                if (frame.name->is_Public()) {
                    auto defined = context.define_class_method(script, function, home,
                                                               frame.name->as_Public().key);
                    if (defined.abrupt()) {
                        finish(rstd::move(defined));
                        break;
                    }
                } else {
                    auto method = context.make_class_method(script, function, home,
                                                            rstd::move(function_name));
                    auto kind = script.function(function).kind;
                    auto data = kind == FunctionKind::Getter
                                    ? PrivateElementData::Accessor(method, Value{})
                                : kind == FunctionKind::Setter
                                    ? PrivateElementData::Accessor(Value{}, method)
                                    : PrivateElementData::Method(method);
                    auto &methods = is_static ? frame.static_methods : frame.instance_methods;
                    bool paired = false;
                    for (auto &previous : methods)
                        if (previous.name == frame.name->as_Private().name) {
                            rstd_assert(data.is_Accessor() && previous.data.is_Accessor());
                            if (kind == FunctionKind::Getter)
                                previous.data.as_Accessor().getter = method;
                            else
                                previous.data.as_Accessor().setter = method;
                            paired = true;
                            break;
                        }
                    if (!paired)
                        methods.push(
                            PrivateElement{frame.name->as_Private().name, rstd::move(data)});
                }
            } else {
                Option<Value> initializer;
                if (element.as_Field().initializer.is_some())
                    initializer =
                        Some(context.make_class_initializer(script, *element.as_Field().initializer,
                                                            home, Some(rstd::move(function_name))));
                auto field = ClassFieldDefinition{rstd::move(*frame.name), rstd::move(initializer)};
                if (is_static)
                    frame.static_elements.push(ClassStaticElement::Field(rstd::move(field)));
                else
                    frame.fields.push(rstd::move(field));
            }
            frame.name = None();
            frame.key = Value{};
            ++frame.index;
            frame.position = Position::Element;
            break;
        }
        case Position::Install:
            context.set_lexical(frame.outer);
            if (info.name.is_some())
                context.initialize_class_binding(*frame.environment, *info.name, frame.constructor);
            context.install_class_elements(frame.constructor, rstd::move(frame.fields),
                                           rstd::move(frame.instance_methods));
            frame.position = Position::StaticMethods;
            break;
        case Position::StaticMethods:
            if (frame.index == frame.static_methods.len()) {
                frame.index = usize();
                frame.position = Position::StaticElements;
            } else {
                auto result = context.install_class_private(frame.constructor,
                                                            frame.static_methods[frame.index++]);
                if (result.abrupt())
                    finish(rstd::move(result));
            }
            break;
        case Position::StaticElements:
            if (frame.index == frame.static_elements.len())
                finish(Completion::normal(frame.constructor));
            else {
                auto result = rstd_try(context.initialize_class_static(
                    frame.constructor, frame.static_elements[frame.index++], location));
                if (result.abrupt())
                    finish(rstd::move(result));
            }
            break;
        }
        return Ok(rstd::empty{});
    }

  public:
    explicit ClassExecution(ClassRequest request) {
        auto outer = request.context.lexical;
        frame_ = Some(Frame{.request = rstd::move(request), .outer = outer});
    }
    ClassExecution(ClassExecution &&other)
        : frame_(rstd::move(other.frame_)), result_(rstd::move(other.result_)),
          failure_(rstd::move(other.failure_)), consumed_(other.consumed_) {
        rstd_assert(!other.running_);
        other.frame_ = None();
        other.result_ = Completion::normal();
        other.failure_ = None();
        other.consumed_ = true;
    }
    auto operator=(ClassExecution &&other) -> ClassExecution & {
        rstd_assert(!running_ && !other.running_);
        if (this != &other) {
            frame_ = rstd::move(other.frame_);
            result_ = rstd::move(other.result_);
            failure_ = rstd::move(other.failure_);
            consumed_ = other.consumed_;
            other.frame_ = None();
            other.result_ = Completion::normal();
            other.failure_ = None();
            other.consumed_ = true;
        }
        return *this;
    }
    auto logical_depth() const -> unsigned { return frame_.is_some() ? 1u : 0u; }
    auto has_expression() const -> bool { return frame_.is_some() && frame_->expression.is_some(); }
    auto waiting() const -> bool { return frame_.is_some() && frame_->waiting; }
    auto take_expression() -> ExpressionRequest {
        rstd_assert(has_expression() && waiting() && !running_);
        auto request = rstd::move(*frame_->expression);
        frame_->expression = None();
        return request;
    }
    void resume_expression(OperandResult result) {
        rstd_assert(waiting() && !has_expression() && !running_);
        frame_->waiting = false;
        frame_->operand = rstd::move(result);
    }
    auto completed() const -> bool { return frame_.is_none() && failure_.is_none(); }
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
        result_.trace(value);
        if (frame_.is_none())
            return;
        const auto &frame = *frame_;
        frame.request.trace(value, environment);
        environment(frame.outer);
        if (frame.environment.is_some())
            environment(*frame.environment);
        value(frame.prototype_parent);
        value(frame.constructor_parent);
        value(frame.prototype);
        value(frame.constructor);
        value(frame.heritage);
        value(frame.key);
        if (frame.name.is_some() && frame.name->is_Public())
            value(frame.name->as_Public().key.value());
        frame.operand.trace(value, environment);
        if (frame.expression.is_some())
            frame.expression->trace(value, environment);
        for (const auto &field : frame.fields)
            field.trace(value);
        for (const auto &method : frame.instance_methods)
            method.trace(value);
        for (const auto &method : frame.static_methods)
            method.trace(value);
        for (const auto &element : frame.static_elements)
            element.trace(value);
    }
    template <class Context>
    auto step(Context &context, unsigned outer_depth = 0) -> Result<bool, Diagnostic> {
        if (failure_.is_some())
            return Err(Diagnostic(*failure_));
        if (frame_.is_none())
            return Ok(true);
        if (running_)
            return Err(Diagnostic{DiagnosticKind::ResourceLimit, span(),
                                  "class execution is already running"_str});
        if (waiting())
            return Ok(false);
        running_ = true;
        auto source = frame_->request.script.source().clone();
        auto work = [&]() -> Result<rstd::empty, Diagnostic> {
            auto roots = context.retain(*this);
            if (outer_depth == 0xffffffffu)
                return Err(Diagnostic{DiagnosticKind::ResourceLimit, span(),
                                      "execution depth exceeded"_str});
            auto active =
                rstd_try(context.activate(frame_->request.context, outer_depth + 1, span()));
            rstd_try(context.tick(span()));
            rstd_try(advance(context));
            if (frame_.is_some())
                frame_->request.context = context.snapshot();
            roots = context.retain(*this);
            return Ok(rstd::empty{});
        }();
        running_ = false;
        if (work.is_err()) {
            auto error = work.unwrap_err();
            error.set_source(source);
            failure_ = Some(Diagnostic(error));
            frame_ = None();
            result_ = Completion::normal();
            return Err(rstd::move(error));
        }
        return Ok(frame_.is_none());
    }
};
} // namespace vecjs
