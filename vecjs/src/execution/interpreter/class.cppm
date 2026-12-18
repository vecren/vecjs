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
        Start,
        ClassDecorator,
        MemberDecorator,
        Enter,
        HeritageAfter,
        HeritageCheck,
        Prototype,
        Constructor,
        Element,
        KeyAfter,
        KeyConvert,
        Member,
        Fields,
        Install,
        Decorate,
        StaticEarly,
        ClassInitializers,
        StaticMethods,
        StaticElements
    };
    struct MemberPlan {
        Option<ClassFieldName> name;
        Option<PrivateName> backing;
        Vec<Decorator> decorators;
        Decoration target;
    };
    struct Frame {
        ClassRequest request;
        EnvironmentId outer;
        Position position{Position::Start};
        Option<EnvironmentId> environment;
        Option<PrivateEnvironment> private_environment;
        Value prototype_parent;
        Value constructor_parent;
        Value prototype;
        Value constructor;
        Value heritage;
        Value key;
        Vec<Decorator> decorators;
        Decoration decorated;
        Vec<MemberPlan> members;
        Vec<Value> instance_early, static_early;
        unsigned group{};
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
            (frame_->position == Position::Member && frame_->index < info.elements.len() &&
             !info.elements[frame_->index].is_StaticBlock())) {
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
        case Position::Start:
            if (frame.decorators.len() < info.decorators.len())
                evaluate(context, info.decorators[frame.decorators.len()], Position::ClassDecorator,
                         ExpressionMode::Operand);
            else
                frame.position = Position::Enter;
            break;
        case Position::ClassDecorator:
        case Position::MemberDecorator: {
            bool on_class = frame.position == Position::ClassDecorator;
            auto receiver = context.decorator_receiver(frame.operand);
            auto result = rstd_try(context.get(frame.operand, location));
            if (result.abrupt()) {
                finish(rstd::move(result));
                break;
            }
            auto &list = on_class ? frame.decorators : frame.members[frame.index].decorators;
            list.push(Decorator{*result.value(), rstd::move(receiver)});
            frame.operand = OperandResult::Value(Value{});
            frame.position = on_class ? Position::Start : Position::Element;
            break;
        }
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
        case Position::Element: {
            if (frame.index == info.elements.len()) {
                frame.index = usize();
                frame.position = Position::Member;
                break;
            }
            const auto &element = info.elements[frame.index];
            if (frame.members.len() == frame.index)
                frame.members.push(MemberPlan{});
            auto &plan = frame.members[frame.index];
            auto list = element.decorators();
            if (plan.decorators.len() < list.len()) {
                evaluate(context, list[plan.decorators.len()], Position::MemberDecorator,
                         ExpressionMode::Operand);
                break;
            }
            if (element.is_StaticBlock()) {
                ++frame.index;
                break;
            }
            const auto &key =
                element.is_Method() ? element.as_Method().key : element.as_Field().key;
            if (key.is_Private()) {
                plan.name = Some(ClassFieldName::Private(
                    frame.private_environment->resolve(key.as_Private().name).unwrap()));
                ++frame.index;
            } else
                evaluate(context, key.as_Public().expression, Position::KeyAfter);
            break;
        }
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
                frame.members[frame.index++].name =
                    Some(ClassFieldName::Public(PropertyKey::from_value(*key.value())));
                frame.key = Value{};
                frame.position = Position::Element;
            }
            break;
        }
        case Position::Member: {
            if (frame.index == info.elements.len()) {
                frame.index = usize();
                if (++frame.group == 4)
                    frame.position = Position::Fields;
                break;
            }
            auto index = frame.index++;
            const auto &element = info.elements[index];
            const bool is_static =
                element.is_StaticBlock() ||
                (element.is_Method() ? element.as_Method().static_ : element.as_Field().static_);
            const bool is_accessor = element.is_Field() && element.as_Field().accessor;
            // Evaluate keys once in source order, then apply method decorators before fields.
            if (frame.group != (element.is_Method() || is_accessor ? 0u : 2u) + !is_static)
                break;
            if (element.is_StaticBlock())
                break;
            auto &plan = frame.members[index];
            auto &name = *plan.name;
            const auto home = is_static ? frame.constructor : frame.prototype;
            auto function_name = name.is_Private() ? name.as_Private().name.description()
                                                   : name.as_Public().key.function_name();
            auto &target = plan.target;
            auto kind = "field"_str;
            if (element.is_Method()) {
                auto function = element.as_Method().function;
                auto method = script.function(function).kind;
                kind = method == FunctionKind::Getter   ? "getter"_str
                       : method == FunctionKind::Setter ? "setter"_str
                                                        : "method"_str;
                target.value =
                    context.make_class_method(script, function, home, JsString(function_name));
            } else if (is_accessor) {
                kind = "accessor"_str;
                plan.backing = Some(PrivateName::create(JsString(function_name)));
                target.value = context.make_class_accessor(*plan.backing, function_name, false);
                target.setter = context.make_class_accessor(*plan.backing, function_name, true);
            }
            if (!plan.decorators.is_empty()) {
                auto key =
                    name.is_Private() ? Value::String(function_name) : name.as_Public().key.value();
                auto result = rstd_try(context.decorate(plan.decorators.as_slice(), kind, key,
                                                        is_static, plan.name, target, location));
                if (result.abrupt()) {
                    finish(rstd::move(result));
                    break;
                }
            }
            if (element.is_Method() || is_accessor) {
                auto data = kind == "method"_str ? PrivateElementData::Method(target.value)
                            : kind == "setter"_str
                                ? PrivateElementData::Accessor(Value{}, target.value)
                                : PrivateElementData::Accessor(target.value, target.setter);
                if (name.is_Public()) {
                    auto result = context.define_class_member(home, name.as_Public().key, data);
                    if (result.abrupt()) {
                        finish(rstd::move(result));
                        break;
                    }
                } else {
                    auto &methods = is_static ? frame.static_methods : frame.instance_methods;
                    bool paired = false;
                    for (auto &previous : methods) {
                        if (previous.name != name.as_Private().name)
                            continue;
                        rstd_assert(data.is_Accessor() && previous.data.is_Accessor());
                        if (kind == "getter"_str)
                            previous.data.as_Accessor().getter = target.value;
                        else
                            previous.data.as_Accessor().setter = target.value;
                        paired = true;
                        break;
                    }
                    if (!paired)
                        methods.push(PrivateElement{name.as_Private().name, rstd::move(data)});
                }
            }
            if (element.is_Method()) {
                auto &initializers = is_static ? frame.static_early : frame.instance_early;
                for (auto &fn : target.extra)
                    initializers.push(rstd::move(fn));
            }
            break;
        }
        case Position::Fields: {
            if (frame.index == info.elements.len()) {
                frame.index = usize();
                frame.position = Position::Install;
                break;
            }
            auto index = frame.index++;
            const auto &element = info.elements[index];
            if (element.is_StaticBlock()) {
                auto block = context.make_class_initializer(
                    script, element.as_StaticBlock().function, frame.constructor, None());
                frame.static_elements.push(ClassStaticElement::Block(block));
            } else if (element.is_Field()) {
                auto &plan = frame.members[index];
                const auto &field = element.as_Field();
                Option<Value> initializer;
                if (field.initializer) {
                    auto function_name = plan.name->is_Private()
                                             ? plan.name->as_Private().name.description()
                                             : plan.name->as_Public().key.function_name();
                    initializer = Some(context.make_class_initializer(
                        script, *field.initializer,
                        field.static_ ? frame.constructor : frame.prototype,
                        Some(rstd::move(function_name))));
                }
                auto storage = plan.backing ? ClassFieldName::Private(*plan.backing)
                                            : ClassFieldName(*plan.name);
                ClassFieldDefinition item{rstd::move(storage), rstd::move(initializer),
                                          rstd::move(plan.target.initializers),
                                          rstd::move(plan.target.extra)};
                if (field.static_)
                    frame.static_elements.push(ClassStaticElement::Field(rstd::move(item)));
                else
                    frame.fields.push(rstd::move(item));
            }
            break;
        }
        case Position::Install:
            context.set_lexical(frame.outer);
            if (info.name.is_some())
                context.initialize_class_binding(*frame.environment, *info.name, frame.constructor);
            context.install_class_elements(frame.constructor, rstd::move(frame.fields),
                                           rstd::move(frame.instance_methods),
                                           rstd::move(frame.instance_early));
            frame.position = Position::StaticMethods;
            break;
        case Position::StaticMethods:
            if (frame.index == frame.static_methods.len()) {
                frame.index = usize();
                frame.position = Position::Decorate;
            } else {
                auto result = context.install_class_private(frame.constructor,
                                                            frame.static_methods[frame.index++]);
                if (result.abrupt())
                    finish(rstd::move(result));
            }
            break;
        case Position::Decorate: {
            frame.decorated.value = frame.constructor;
            if (!frame.decorators.is_empty()) {
                auto name = info.name            ? Value::String(*info.name)
                            : frame.request.name ? Value::String(*frame.request.name)
                                                 : Value{};
                auto result =
                    rstd_try(context.decorate(frame.decorators.as_slice(), "class"_str, name, false,
                                              None<ClassFieldName>(), frame.decorated, location));
                if (result.abrupt()) {
                    finish(rstd::move(result));
                    break;
                }
            }
            frame.position = Position::StaticEarly;
            break;
        }
        case Position::StaticEarly: {
            auto result = rstd_try(context.class_initializers(frame.static_early.as_slice(),
                                                              frame.constructor, location));
            if (result.abrupt())
                finish(rstd::move(result));
            else
                frame.position = Position::StaticElements;
            break;
        }
        case Position::ClassInitializers: {
            auto result = rstd_try(context.class_initializers(frame.decorated.extra.as_slice(),
                                                              frame.decorated.value, location));
            if (result.abrupt())
                finish(rstd::move(result));
            else
                finish(Completion::normal(frame.decorated.value));
            break;
        }
        case Position::StaticElements:
            if (frame.index == frame.static_elements.len())
                frame.position = Position::ClassInitializers;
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
        auto decorators = [&](const auto &items) {
            for (const auto &item : items) {
                value(item.function);
                value(item.receiver);
            }
        };
        decorators(frame.decorators);
        frame.decorated.trace(value);
        for (const auto &member : frame.members) {
            if (member.name && member.name->is_Public())
                value(member.name->as_Public().key.value());
            decorators(member.decorators);
            member.target.trace(value);
        }
        for (const auto &fn : frame.static_early)
            value(fn);
        for (const auto &fn : frame.instance_early)
            value(fn);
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
            // The frame stays in place through callbacks. Trace its growing member list only at GC.
            auto roots = [&] {
                if constexpr (requires { context.retain_frames(*this); })
                    return context.retain_frames(*this);
                else
                    return context.retain(*this);
            }();
            if (outer_depth == 0xffffffffu)
                return Err(Diagnostic{DiagnosticKind::ResourceLimit, span(),
                                      "execution depth exceeded"_str});
            auto active =
                rstd_try(context.activate(frame_->request.context, outer_depth + 1, span()));
            rstd_try(context.tick(span()));
            rstd_try(advance(context));
            if (frame_.is_some())
                frame_->request.context = context.snapshot();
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
