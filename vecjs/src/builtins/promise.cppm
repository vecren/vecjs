module;
#include <rstd/macro.hpp>
export module vecjs:builtins.promise;
export import :builtins.common;
import :builtins.error;
import :execution.object.list;
import :core.array.iterator.core;
import rstd;
using rstd::rc::make_rc;
using namespace rstd::prelude;
using namespace rstd::literals;

export namespace vecjs::builtins::promise {
template <class Context, class State>
auto retain(Context &context, const State &state) -> Vec<Root> {
    Vec<Root> roots;
    auto visit = [&](Value value) { roots.push(context.heap().root(value).unwrap()); };
    state.trace(visit);
    return roots;
}
template <class Context>
auto call(Context &context, Value function, Value receiver, slice<Value> arguments, Span span)
    -> Result<Completion, Diagnostic> {
    auto function_root = context.heap().root(function).unwrap();
    auto receiver_root = context.heap().root(receiver).unwrap();
    Vec<Root> roots;
    for (const auto &value : arguments)
        roots.push(context.heap().root(value).unwrap());
    return context.call(function, receiver, arguments, span);
}
template <class Context>
auto call_one(Context &context, Value function, Value value, Span span)
    -> Result<Completion, Diagnostic> {
    Vec<Value> arguments;
    arguments.push(rstd::move(value));
    return call(context, function, Value{}, arguments.as_slice(), span);
}
template <class Context>
auto perform_then(Context &context, Value promise, Value fulfilled, Value rejected,
                  Option<PromiseCapability> capability = None()) -> Value {
    auto job = context.heap()
                   .add_promise_reactions(
                       promise.as_Object().id,
                       {capability.is_some() ? Some(PromiseCapability(*capability)) : None(),
                        context.is_callable(fulfilled) ? fulfilled : Value{}, false},
                       {capability.is_some() ? Some(PromiseCapability(*capability)) : None(),
                        context.is_callable(rejected) ? rejected : Value{}, true})
                   .unwrap();
    if (job.is_some())
        context.enqueue_job(rstd::move(*job));
    return capability.is_some() ? capability->promise : Value{};
}
template <class Context>
auto invoke_then(Context &context, Value object, slice<Value> arguments, Span span)
    -> Result<Completion, Diagnostic> {
    auto root = context.heap().root(object).unwrap();
    Vec<Root> roots;
    for (const auto &value : arguments)
        roots.push(context.heap().root(value).unwrap());
    auto method = rstd_try(context.get(object, text("then"_str), span));
    if (method.abrupt())
        return Ok(rstd::move(method));
    return call(context, *method.value(), object, arguments, span);
}
template <class Context>
auto capability(Context &context, Value constructor, Span span)
    -> Result<PromiseCapabilityResult, Diagnostic> {
    if (!context.is_constructor(constructor))
        return Ok(PromiseCapabilityResult::Abrupt(
            context.type_error("promise constructor is not constructible"_str)));
    auto constructor_root = context.heap().root(constructor).unwrap();
    auto captured = make_rc<PromiseCapability>();
    auto executor = context.make_closure(NativeClosure::PromiseExecutor(captured), 2);
    Vec<Value> arguments;
    arguments.push(executor.value());
    auto object = rstd_try(context.construct(constructor, arguments.as_slice(), constructor, span));
    if (object.abrupt())
        return Ok(PromiseCapabilityResult::Abrupt(rstd::move(object)));
    auto object_root = context.heap().root(*object.value()).unwrap();
    if (!context.is_callable(captured->resolve) || !context.is_callable(captured->reject))
        return Ok(PromiseCapabilityResult::Abrupt(
            context.type_error("promise capability functions are not callable"_str)));
    return Ok(PromiseCapabilityResult::Capability(
        PromiseCapability{*object.value(), captured->resolve, captured->reject}));
}
template <class Context> void settle(Context &context, Value promise, Value value, bool reject) {
    auto reactions = context.heap().settle_promise(promise.as_Object().id, value, reject).unwrap();
    Vec<Root> roots;
    auto visit = [&](Value value) { roots.push(context.heap().root(value).unwrap()); };
    for (const auto &reaction : reactions)
        reaction.trace(visit);
    for (auto &reaction : reactions)
        context.enqueue_job(PromiseJob::Reaction(rstd::move(reaction), value));
}
struct ResolvingFunctions {
    Root resolve;
    Root reject;
};
template <class Context>
auto resolving_functions(Context &context, Value promise) -> ResolvingFunctions {
    auto cell = make_rc<PromiseResolution>();
    auto resolve = context.make_closure(NativeClosure::PromiseResolve(promise, cell, false), 1);
    auto reject = context.make_closure(NativeClosure::PromiseResolve(promise, cell, true), 1);
    return {rstd::move(resolve), rstd::move(reject)};
}
template <class Context>
auto resolve(Context &context, Value constructor, Value value, Span span)
    -> Result<Completion, Diagnostic> {
    auto constructor_root = context.heap().root(constructor).unwrap();
    auto value_root = context.heap().root(value).unwrap();
    if (context.heap().is_promise(value).unwrap()) {
        auto existing = rstd_try(context.get(value, text("constructor"_str), span));
        if (existing.abrupt())
            return Ok(rstd::move(existing));
        if (same_value(*existing.value(), constructor))
            return normal(value);
    }
    auto created = rstd_try(capability(context, constructor, span));
    if (created.is_Abrupt())
        return Ok(rstd::move(created.as_Abrupt().completion));
    auto cap = created.as_Capability().value;
    auto roots = retain(context, cap);
    auto result = rstd_try(call_one(context, cap.resolve, value, span));
    if (result.abrupt())
        return Ok(rstd::move(result));
    return normal(cap.promise);
}
template <class Context>
auto group_result(Context &context, const PromiseGroup &group, Span span)
    -> Result<Root, Diagnostic> {
    if (group.kind == PromiseGroupKind::Any)
        return error::aggregate(context, group.values.as_slice(), span);
    if (group.keys) {
        auto object = context.heap().make_object(None()).unwrap();
        for (usize i{}; i < group.values.len(); ++i) {
            auto key = PropertyKey::from_value((*group.keys)[i]);
            (void)context.heap()
                .define_data_property(object.value().as_Object().id, {key, group.values[i]})
                .unwrap();
        }
        return Ok(rstd::move(object));
    }
    return array_from_list(context, group.values.as_slice(), span);
}
template <class Context>
auto add_element(Context &context, rstd::rc::Rc<PromiseGroup> &group, Value constructor,
                 Value resolve, Value value, Span span) -> Result<Completion, Diagnostic> {
    auto kind = group->kind;
    const auto &cap = group->capability;
    if (group->values.len() >= usize(~rstd::size_t(0) - 1))
        return Err(
            Diagnostic{DiagnosticKind::ResourceLimit, span, "promise input list is too large"_str});
    auto index = group->values.len();
    group.get()->values.push(Value{});
    Vec<Value> arguments;
    arguments.push(rstd::move(value));
    auto promise = rstd_try(call(context, resolve, constructor, arguments.as_slice(), span));
    if (promise.abrupt())
        return Ok(rstd::move(promise));
    auto promise_root = context.heap().root(*promise.value()).unwrap();
    auto called = make_rc<PromiseResolution>();
    auto element = context.make_closure(
        NativeClosure::PromiseElement(group, index, called, kind == PromiseGroupKind::Any), 1);
    Option<Root> rejected;
    if (kind == PromiseGroupKind::AllSettled)
        rejected = Some(
            context.make_closure(NativeClosure::PromiseElement(group, index, called, true), 1));
    Vec<Value> handlers;
    handlers.push(kind == PromiseGroupKind::Any ? Value(cap.resolve) : element.value());
    handlers.push(kind == PromiseGroupKind::Any ? element.value()
                  : rejected.is_some()          ? rejected->value()
                                                : Value(cap.reject));
    ++group.get()->remaining;
    return invoke_then(context, promise_root.value(), handlers.as_slice(), span);
}
template <class Context>
auto finish_group(Context &context, PromiseGroup &group, Span span)
    -> Result<Completion, Diagnostic> {
    --group.remaining;
    if (group.remaining == usize(0)) {
        auto result = rstd_try(group_result(context, group, span));
        if (group.kind == PromiseGroupKind::Any)
            return Ok(Completion::throw_(result.value()));
        auto applied = rstd_try(call_one(context, group.capability.resolve, result.value(), span));
        if (applied.abrupt())
            return Ok(rstd::move(applied));
    }
    return normal(group.capability.promise);
}
template <class Context>
auto perform_keyed(Context &context, NativeFunction function, Value constructor,
                   const PromiseCapability &cap, Value resolve, Value source, Span span)
    -> Result<Completion, Diagnostic> {
    if (!source.is_Object())
        return Ok(context.type_error("expected a promise dictionary"_str));
    auto keys = rstd_try(context.own_keys(source, span));
    if (keys.is_Abrupt())
        return Ok(rstd::move(keys.as_Abrupt().value));
    auto kind = function == NativeFunction::PromiseAllKeyed ? PromiseGroupKind::All
                                                            : PromiseGroupKind::AllSettled;
    auto group = make_rc<PromiseGroup>(PromiseGroup{kind, cap, {}});
    group.get()->keys = Some(Vec<Value>{});
    auto active = context.heap().root(group).unwrap();
    for (const auto &key : keys.as_Keys().values) {
        rstd_try(context.tick(span));
        auto property = rstd_try(context.own_property(source, key, span));
        if (property.is_Abrupt())
            return Ok(rstd::move(property.as_Abrupt().value));
        const auto &desc = property.as_Property().value;
        if (!desc || !desc->enumerable)
            continue;
        auto item = rstd_try(context.get(source, key, span));
        if (item.abrupt())
            return Ok(rstd::move(item));
        group.get()->keys->push(key.value());
        auto invoked =
            rstd_try(add_element(context, group, constructor, resolve, *item.value(), span));
        if (invoked.abrupt())
            return Ok(rstd::move(invoked));
    }
    return finish_group(context, *group.get(), span);
}
template <class Context>
auto perform_group(Context &context, NativeFunction function, Value constructor,
                   const PromiseCapability &cap, Value resolve, iteration::Record &record,
                   Span span) -> Result<Completion, Diagnostic> {
    auto kind = function == NativeFunction::PromiseAll          ? PromiseGroupKind::All
                : function == NativeFunction::PromiseAllSettled ? PromiseGroupKind::AllSettled
                                                                : PromiseGroupKind::Any;
    auto group = make_rc<PromiseGroup>(PromiseGroup{kind, cap, {}});
    auto active = context.heap().root(group).unwrap();
    while (true) {
        rstd_try(context.tick(span));
        auto next = rstd_try(iteration::step_value(context, record, span));
        if (next.abrupt())
            return Ok(rstd::move(next));
        if (next.value().is_none())
            return finish_group(context, *group.get(), span);
        auto invoked =
            rstd_try(add_element(context, group, constructor, resolve, *next.value(), span));
        if (invoked.abrupt())
            return Ok(rstd::move(invoked));
    }
}
template <class Context>
auto perform_race(Context &context, Value constructor, const PromiseCapability &cap, Value resolve,
                  iteration::Record &record, Span span) -> Result<Completion, Diagnostic> {
    while (true) {
        rstd_try(context.tick(span));
        auto next = rstd_try(iteration::step_value(context, record, span));
        if (next.abrupt())
            return Ok(rstd::move(next));
        if (next.value().is_none())
            return normal(cap.promise);
        Vec<Value> arguments;
        arguments.push(Value(*next.value()));
        auto promise = rstd_try(call(context, resolve, constructor, arguments.as_slice(), span));
        if (promise.abrupt())
            return Ok(rstd::move(promise));
        Vec<Value> handlers;
        handlers.push(Value(cap.resolve));
        handlers.push(Value(cap.reject));
        auto invoked = rstd_try(invoke_then(context, *promise.value(), handlers.as_slice(), span));
        if (invoked.abrupt())
            return Ok(rstd::move(invoked));
    }
}
template <class Context>
auto reject_abrupt(Context &context, const PromiseCapability &cap, Completion result, Span span)
    -> Result<Completion, Diagnostic> {
    if (result.abrupt()) {
        auto applied = rstd_try(call_one(context, cap.reject, *result.value(), span));
        if (applied.abrupt())
            return Ok(rstd::move(applied));
    }
    return normal(cap.promise);
}
template <class Context>
auto combinator(Context &context, NativeFunction function, Value constructor, Value source,
                Span span) -> Result<Completion, Diagnostic> {
    auto constructor_root = context.heap().root(constructor).unwrap();
    auto source_root = context.heap().root(source).unwrap();
    auto created = rstd_try(capability(context, constructor, span));
    if (created.is_Abrupt())
        return Ok(rstd::move(created.as_Abrupt().completion));
    auto cap = created.as_Capability().value;
    auto roots = retain(context, cap);
    auto resolve = rstd_try(context.get(constructor, text("resolve"_str), span));
    if (resolve.abrupt())
        return reject_abrupt(context, cap, rstd::move(resolve), span);
    if (!context.is_callable(*resolve.value()))
        return reject_abrupt(context, cap,
                             context.type_error("promise resolve is not callable"_str), span);
    auto resolve_root = context.heap().root(*resolve.value()).unwrap();
    if (function == NativeFunction::PromiseAllKeyed ||
        function == NativeFunction::PromiseAllSettledKeyed) {
        auto result = rstd_try(
            perform_keyed(context, function, constructor, cap, resolve_root.value(), source, span));
        return reject_abrupt(context, cap, rstd::move(result), span);
    }
    auto acquired = rstd_try(iteration::get(context, source, span));
    if (acquired.is_Abrupt())
        return reject_abrupt(context, cap, rstd::move(acquired.as_Abrupt().completion), span);
    auto record = rstd::move(acquired.as_Iterator().record);
    auto result =
        function == NativeFunction::PromiseRace
            ? rstd_try(perform_race(context, constructor, cap, resolve_root.value(), record, span))
            : rstd_try(perform_group(context, function, constructor, cap, resolve_root.value(),
                                     record, span));
    if (result.abrupt() && !record.done)
        result = rstd_try(iteration::close(context, record, rstd::move(result), span));
    return reject_abrupt(context, cap, rstd::move(result), span);
}
template <class Context>
auto invoke_closure(Context &context, const NativeClosure &closure, slice<Value> arguments,
                    Span span) -> Result<Completion, Diagnostic> {
    auto roots = retain(context, closure);
    auto value = argument(arguments, 0);
    auto value_root = context.heap().root(value).unwrap();
    if (closure.is_PromiseElement()) {
        const auto &element = closure.as_PromiseElement();
        auto called = element.called;
        if (called->called)
            return normal(Value{});
        called.get()->called = true;
        auto group = element.group;
        auto active = context.heap().root(group).unwrap();
        if (group->kind == PromiseGroupKind::AllSettled) {
            auto object =
                context.heap().make_object(Some(context.intrinsics().object_prototype)).unwrap();
            data(context.heap(), object.value().as_Object().id, "status"_str,
                 Value::String(text(element.reject ? "rejected"_str : "fulfilled"_str)), true);
            data(context.heap(), object.value().as_Object().id,
                 element.reject ? "reason"_str : "value"_str, value, true);
            group.get()->values[element.index] = object.value();
        } else
            group.get()->values[element.index] = value;
        --group.get()->remaining;
        if (group->remaining != usize(0))
            return normal(Value{});
        auto result = rstd_try(group_result(context, *group, span));
        return call_one(context,
                        group->kind == PromiseGroupKind::Any ? group->capability.reject
                                                             : group->capability.resolve,
                        result.value(), span);
    }
    if (closure.is_PromiseExecutor()) {
        auto cell = closure.as_PromiseExecutor().capability;
        if (!cell->resolve.is_Undefined() || !cell->reject.is_Undefined())
            return Ok(
                context.type_error("promise capability executor was called more than once"_str));
        cell.get()->resolve = value;
        cell.get()->reject = argument(arguments, 1);
        return normal(Value{});
    }
    if (closure.is_PromiseResolve()) {
        const auto &capture = closure.as_PromiseResolve();
        if (capture.resolution->called)
            return normal(Value{});
        auto resolution = capture.resolution;
        resolution.get()->called = true;
        if (capture.reject) {
            settle(context, capture.promise, value, true);
            return normal(Value{});
        }
        if (same_value(capture.promise, value)) {
            auto error = context.type_error("promise cannot resolve to itself"_str);
            settle(context, capture.promise, *error.value(), true);
            return normal(Value{});
        }
        if (!value.is_Object()) {
            settle(context, capture.promise, value, false);
            return normal(Value{});
        }
        auto then = rstd_try(context.get(value, text("then"_str), span));
        if (then.abrupt()) {
            settle(context, capture.promise, *then.value(), true);
            return normal(Value{});
        }
        if (!context.is_callable(*then.value())) {
            settle(context, capture.promise, value, false);
            return normal(Value{});
        }
        context.enqueue_job(PromiseJob::Thenable(capture.promise, value, *then.value()));
        return normal(Value{});
    }
    if (closure.is_PromiseFinallyValue())
        return closure.as_PromiseFinallyValue().reject
                   ? Ok(Completion::throw_(closure.as_PromiseFinallyValue().value))
                   : normal(closure.as_PromiseFinallyValue().value);
    rstd_assert(closure.is_PromiseFinally());
    const auto &capture = closure.as_PromiseFinally();
    auto result = rstd_try(call(context, capture.handler, Value{}, {}, span));
    if (result.abrupt())
        return Ok(rstd::move(result));
    auto promise = rstd_try(resolve(context, capture.constructor, *result.value(), span));
    if (promise.abrupt())
        return Ok(rstd::move(promise));
    auto promise_root = context.heap().root(*promise.value()).unwrap();
    auto thunk = context.make_closure(NativeClosure::PromiseFinallyValue(value, capture.reject), 0);
    Vec<Value> args;
    args.push(thunk.value());
    return invoke_then(context, promise_root.value(), args.as_slice(), span);
}
template <class Context>
auto run_job(Context &context, const PromiseJob &job, Span span) -> Result<Completion, Diagnostic> {
    auto roots = retain(context, job);
    if (job.is_Thenable()) {
        const auto &data = job.as_Thenable();
        auto functions = resolving_functions(context, data.promise);
        Vec<Value> arguments;
        arguments.push(functions.resolve.value());
        arguments.push(functions.reject.value());
        auto result =
            rstd_try(call(context, data.method, data.thenable, arguments.as_slice(), span));
        if (result.abrupt())
            return call_one(context, functions.reject.value(), *result.value(), span);
        return normal(Value{});
    }
    const auto &data = job.as_Reaction();
    const auto &reaction = data.reaction;
    auto result = reaction.handler.is_Undefined()
                      ? (reaction.reject ? Completion::throw_(data.argument)
                                         : Completion::normal(data.argument))
                      : rstd_try(call_one(context, reaction.handler, data.argument, span));
    if (reaction.capability.is_none())
        return Ok(rstd::move(result));
    return call_one(context,
                    result.abrupt() ? reaction.capability->reject : reaction.capability->resolve,
                    *result.value(), span);
}
inline auto handles(NativeFunction function) -> bool {
    return function >= NativeFunction::Promise && function <= NativeFunction::PromiseSpecies;
}
template <class Context>
auto invoke(Context &context, NativeFunction function, Value receiver, slice<Value> args,
            Value new_target, Span span) -> Result<Completion, Diagnostic> {
    auto intrinsics = context.intrinsics();
    auto intrinsic = Value::Object(intrinsics.promise_constructor);
    auto &heap = context.heap();
    if (function >= NativeFunction::PromiseAll && function <= NativeFunction::PromiseRace)
        return combinator(context, function, receiver, argument(args, 0), span);
    if (function == NativeFunction::PromiseSpecies)
        return normal(receiver);
    if (function == NativeFunction::Promise) {
        if (new_target.is_Undefined())
            return Ok(context.type_error("Promise requires new"_str));
        auto executor = argument(args, 0);
        if (!context.is_callable(executor))
            return Ok(context.type_error("promise executor is not callable"_str));
        auto executor_root = heap.root(executor).unwrap();
        auto prototype = rstd_try(
            prototype_from_constructor(context, new_target, PrototypeIntrinsic::Promise, span));
        if (prototype.abrupt())
            return Ok(rstd::move(prototype));
        auto promise = heap.make_promise(prototype.value()->as_Object().id).unwrap();
        auto functions = resolving_functions(context, promise.value());
        Vec<Value> arguments;
        arguments.push(functions.resolve.value());
        arguments.push(functions.reject.value());
        auto result = rstd_try(call(context, executor, Value{}, arguments.as_slice(), span));
        if (result.abrupt()) {
            auto rejected =
                rstd_try(call_one(context, functions.reject.value(), *result.value(), span));
            if (rejected.abrupt())
                return Ok(rstd::move(rejected));
        }
        return normal(promise.value());
    }
    if (function == NativeFunction::PromiseCatch) {
        Vec<Value> arguments;
        arguments.push(Value{});
        arguments.push(argument(args, 0));
        return invoke_then(context, receiver, arguments.as_slice(), span);
    }
    if (function == NativeFunction::PromiseFinally || function == NativeFunction::PromiseThen) {
        if (function == NativeFunction::PromiseThen ? !heap.is_promise(receiver).unwrap()
                                                    : !receiver.is_Object())
            return Ok(context.type_error("incompatible promise receiver"_str));
        auto receiver_root = heap.root(receiver).unwrap();
        auto constructor = rstd_try(species_constructor(context, receiver, intrinsic, span));
        if (constructor.abrupt())
            return Ok(rstd::move(constructor));
        auto constructor_root = heap.root(*constructor.value()).unwrap();
        if (function == NativeFunction::PromiseFinally) {
            auto callback = argument(args, 0);
            Vec<Value> arguments;
            Vec<Root> functions;
            if (context.is_callable(callback)) {
                functions.push(context.make_closure(
                    NativeClosure::PromiseFinally(constructor_root.value(), callback, false), 1));
                functions.push(context.make_closure(
                    NativeClosure::PromiseFinally(constructor_root.value(), callback, true), 1));
                arguments.push(functions[usize()].value());
                arguments.push(functions[usize(1)].value());
            } else {
                arguments.push(Value(callback));
                arguments.push(Value(callback));
            }
            return invoke_then(context, receiver, arguments.as_slice(), span);
        }
        auto created = rstd_try(capability(context, constructor_root.value(), span));
        if (created.is_Abrupt())
            return Ok(rstd::move(created.as_Abrupt().completion));
        auto cap = created.as_Capability().value;
        auto roots = retain(context, cap);
        return normal(perform_then(context, receiver, argument(args, 0), argument(args, 1),
                                   Some(PromiseCapability(cap))));
    }
    if ((function == NativeFunction::PromiseResolve || function == NativeFunction::PromiseTry) &&
        !receiver.is_Object())
        return Ok(context.type_error("promise constructor is not an object"_str));
    if (function == NativeFunction::PromiseResolve)
        return resolve(context, receiver, argument(args, 0), span);
    auto reason = argument(args, 0);
    if (function == NativeFunction::PromiseTry) {
        auto constructor = heap.root(receiver).unwrap();
        Vec<Value> arguments;
        for (usize i(1); i < args.len(); ++i)
            arguments.push(Value(args[i]));
        auto result = rstd_try(call(context, reason, Value{}, arguments.as_slice(), span));
        if (!result.abrupt())
            return resolve(context, receiver, *result.value(), span);
        reason = *result.value();
    }
    auto retained = heap.root(reason).unwrap();
    auto created = rstd_try(capability(context, receiver, span));
    if (created.is_Abrupt())
        return Ok(rstd::move(created.as_Abrupt().completion));
    auto cap = created.as_Capability().value;
    auto roots = retain(context, cap);
    if (function == NativeFunction::PromiseWithResolvers) {
        auto result = heap.make_object(Some(intrinsics.object_prototype)).unwrap();
        data(heap, result.value().as_Object().id, "promise"_str, cap.promise, true);
        data(heap, result.value().as_Object().id, "resolve"_str, cap.resolve, true);
        data(heap, result.value().as_Object().id, "reject"_str, cap.reject, true);
        return normal(result.value());
    }
    auto applied = rstd_try(call_one(context, cap.reject, reason, span));
    if (applied.abrupt())
        return Ok(rstd::move(applied));
    return normal(cap.promise);
}
template <class Context> void initialize(Context &context, ObjectId global) {
    auto intrinsics = context.intrinsics();
    auto &heap = context.heap();
    auto constructor = intrinsics.promise_constructor;
    auto prototype = intrinsics.promise_prototype;
    data(heap, global, "Promise"_str, Value::Object(constructor));
    (void)heap
        .define_data_property(
            constructor, {text("prototype"_str), Value::Object(prototype), false, false, false})
        .unwrap();
    data(heap, prototype, "constructor"_str, Value::Object(constructor));
    method(context, constructor, NativeFunction::PromiseAll, "all"_str, 1);
    method(context, constructor, NativeFunction::PromiseAllSettled, "allSettled"_str, 1);
    method(context, constructor, NativeFunction::PromiseAllKeyed, "allKeyed"_str, 1);
    method(context, constructor, NativeFunction::PromiseAllSettledKeyed, "allSettledKeyed"_str, 1);
    method(context, constructor, NativeFunction::PromiseAny, "any"_str, 1);
    method(context, constructor, NativeFunction::PromiseRace, "race"_str, 1);
    method(context, constructor, NativeFunction::PromiseResolve, "resolve"_str, 1);
    method(context, constructor, NativeFunction::PromiseReject, "reject"_str, 1);
    method(context, constructor, NativeFunction::PromiseWithResolvers, "withResolvers"_str, 0);
    method(context, constructor, NativeFunction::PromiseTry, "try"_str, 1);
    method(context, prototype, NativeFunction::PromiseThen, "then"_str, 2);
    method(context, prototype, NativeFunction::PromiseCatch, "catch"_str, 1);
    method(context, prototype, NativeFunction::PromiseFinally, "finally"_str, 1);
    auto species =
        context.make_function(NativeFunction::PromiseSpecies, "get [Symbol.species]"_str, 0);
    (void)heap
        .define_accessor_property(constructor, {JsSymbol::well_known(WellKnownSymbol::Species),
                                                species.value(), Value{}, false, true})
        .unwrap();
    (void)heap
        .define_data_property(prototype, {JsSymbol::well_known(WellKnownSymbol::ToStringTag),
                                          Value::String(text("Promise"_str)), false, false, true})
        .unwrap();
}
} // namespace vecjs::builtins::promise
