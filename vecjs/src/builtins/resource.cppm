module;
#include <rstd/macro.hpp>
export module vecjs:builtins.resource;
import :builtins.common;
import :builtins.promise;
import :core.array.iterator.core;
import rstd;
using namespace rstd::prelude;
using namespace rstd::literals;

export namespace vecjs::builtins::resource {
using Fn = NativeFunction;
inline auto handles(Fn fn) -> bool {
    return fn >= Fn::DisposableStack && fn <= Fn::AsyncIteratorDispose;
}
template <class Context> auto make(Context &context, bool async) -> Root {
    auto intr = context.intrinsics();
    return context.heap()
        .make_disposable(async ? intr.async_disposable_prototype : intr.disposable_prototype, async)
        .unwrap();
}
template <class Context>
auto add(Context &context, Value stack, Value input, bool async, Span span)
    -> Result<Completion, Diagnostic> {
    auto &heap = context.heap();
    auto resource = heap.root(input).unwrap();
    // The interpreter snapshot predates the first resource. Getters can trigger collection.
    auto owner = heap.root(stack).unwrap();
    auto &state = *heap.disposable_state(owner.value());
    if (input.is_Null() || input.is_Undefined()) {
        if (async)
            state.entries.push(DisposableResource{{}, {}, DisposeCall::Method, true});
        return normal(input);
    }
    if (!input.is_Object())
        return Ok(context.type_error("resource must be an object"_str));
    auto get = [&](WellKnownSymbol symbol) {
        return iteration::method(context, input, JsSymbol::well_known(symbol), span);
    };
    auto method = rstd_try(get(async ? WellKnownSymbol::AsyncDispose : WellKnownSymbol::Dispose));
    if (method.abrupt())
        return Ok(rstd::move(method));
    bool fallback = async && method.value()->is_Undefined();
    if (fallback) {
        method = rstd_try(get(WellKnownSymbol::Dispose));
        if (method.abrupt())
            return Ok(rstd::move(method));
    }
    if (method.value()->is_Undefined())
        return Ok(context.type_error("resource has no dispose method"_str));
    state.entries.push(
        DisposableResource{input, *method.value(), DisposeCall::Method, async, fallback});
    return normal(input);
}
template <class Context> void fail(Context &context, DisposableState &state, Value error) {
    if (state.failure) {
        auto &heap = context.heap();
        auto current = heap.root(error).unwrap();
        auto combined = heap.make_error(context.intrinsics().error_prototypes[8]).unwrap();
        auto id = combined.value().as_Object().id;
        data(heap, id, "error"_str, error);
        data(heap, id, "suppressed"_str, *state.failure);
        error = combined.value();
    }
    state.failure = Some(rstd::move(error));
}

template <class Context>
auto capability(Context &context, Span span) -> Result<PromiseCapability, Diagnostic> {
    auto result = rstd_try(promise::capability(
        context, Value::Object(context.intrinsics().promise_constructor), span));
    return Ok(rstd::move(result.as_Capability().value));
}

template <class Context>
auto advance(Context &context, DisposableState &state, Span span)
    -> Result<Option<Value>, Diagnostic> {
    for (;;) {
        bool empty = state.entries.is_empty();
        bool sync = !empty && !state.entries[state.entries.len() - usize(1)].async;
        if ((empty || sync) && state.needs_await && !state.awaited) {
            state.needs_await = false;
            return Ok(Some(Value{}));
        }
        if (empty)
            return Ok(None<Value>());
        auto entry = rstd::move(state.entries.pop().unwrap());
        if (entry.method.is_Undefined()) {
            state.needs_await = true;
            continue;
        }
        auto result = entry.call == DisposeCall::Adopt
                          ? rstd_try(promise::call_one(context, entry.method, entry.input, span))
                          : rstd_try(promise::call(context, entry.method, entry.input, {}, span));
        if (result.abrupt()) {
            if (entry.sync_fallback) {
                auto reason = context.heap().root(*result.value()).unwrap();
                auto cap = rstd_try(capability(context, span));
                auto roots = promise::retain(context, cap);
                rstd_try(promise::call_one(context, cap.reject, reason.value(), span));
                state.awaited = true;
                return Ok(Some(Value(cap.promise)));
            }
            fail(context, state, *result.value());
        } else if (entry.async) {
            state.awaited = true;
            return Ok(Some(entry.sync_fallback ? Value{} : Value(*result.value())));
        }
    }
}

template <class Context>
auto drain(Context &context, Value stack, DisposableState &state, const PromiseCapability &cap,
           Span span) -> Result<Completion, Diagnostic> {
    for (;;) {
        auto next = rstd_try(advance(context, state, span));
        if (!next) {
            auto failure = rstd::move(state.failure);
            state.failure = None();
            rstd_try(promise::call_one(context, failure ? cap.reject : cap.resolve,
                                       failure ? *failure : Value{}, span));
            return normal(cap.promise);
        }
        auto wrapped = rstd_try(promise::resolve(
            context, Value::Object(context.intrinsics().promise_constructor), *next, span));
        if (wrapped.abrupt()) {
            fail(context, state, *wrapped.value());
            continue;
        }
        auto awaited = context.heap().root(*wrapped.value()).unwrap();
        auto ok = context.make_closure(NativeClosure::DisposeResume(stack, cap, false), 1);
        auto bad = context.make_closure(NativeClosure::DisposeResume(stack, cap, true), 1);
        (void)promise::perform_then(context, awaited.value(), ok.value(), bad.value());
        return normal(cap.promise);
    }
}
template <class Context>
auto resume(Context &context, const NativeClosure &closure, Value value, Span span)
    -> Result<Completion, Diagnostic> {
    const auto &record = closure.as_DisposeResume();
    auto &state = *context.heap().disposable_state(record.stack);
    if (record.reject)
        fail(context, state, value);
    return drain(context, record.stack, state, record.cap, span);
}
template <class Context>
auto dispose_resources(Context &context, Value stack, const Completion &feedback, Span span)
    -> Result<Completion, Diagnostic> {
    auto root = context.heap().root(stack).unwrap();
    auto *state = context.heap().disposable_state(stack);
    if (!state)
        return Err(Diagnostic{DiagnosticKind::HostError, span, "invalid resource stack"_str});
    state->disposed = true;
    if (feedback.kind() == CompletionKind::Throw)
        fail(context, *state, *feedback.value());
    auto next = rstd_try(advance(context, *state, span));
    if (next)
        return normal(rstd::move(*next));
    if (state->failure)
        return Ok(Completion::throw_(state->failure.take().unwrap()));
    return Ok(Completion::normal());
}
template <class Context>
auto close_iterator(Context &context, Value receiver, const PromiseCapability &cap, Span span)
    -> Result<Completion, Diagnostic> {
    auto method = rstd_try(iteration::method(context, receiver, text("return"_str), span));
    if (method.abrupt())
        return promise::reject_abrupt(context, cap, rstd::move(method), span);
    if (method.value()->is_Undefined()) {
        rstd_try(promise::call_one(context, cap.resolve, Value{}, span));
        return normal(cap.promise);
    }
    auto result = rstd_try(promise::call(context, *method.value(), receiver, {}, span));
    if (result.abrupt())
        return promise::reject_abrupt(context, cap, rstd::move(result), span);
    auto wrapped = rstd_try(promise::resolve(
        context, Value::Object(context.intrinsics().promise_constructor), *result.value(), span));
    if (wrapped.abrupt())
        return promise::reject_abrupt(context, cap, rstd::move(wrapped), span);
    auto awaited = context.heap().root(*wrapped.value()).unwrap();
    auto ignore = context.make_closure(NativeClosure::DisposeIgnore(), 1);
    return normal(promise::perform_then(context, awaited.value(), ignore.value(), Value{},
                                        Some(PromiseCapability(cap))));
}
template <class Context>
auto invoke(Context &context, Fn fn, Value receiver, slice<Value> args, Value target, Span span)
    -> Result<Completion, Diagnostic> {
    bool async = fn >= Fn::AsyncDisposableStack;
    auto &heap = context.heap();
    if (fn == Fn::DisposableStack || fn == Fn::AsyncDisposableStack) {
        if (target.is_Undefined())
            return Ok(context.type_error("disposable stack requires new"_str));
        auto parent = rstd_try(prototype_from_constructor(
            context, target,
            async ? PrototypeIntrinsic::AsyncDisposableStack : PrototypeIntrinsic::DisposableStack,
            span));
        if (parent.abrupt())
            return Ok(rstd::move(parent));
        return normal(heap.make_disposable(parent.value()->as_Object().id, async).unwrap().value());
    }
    auto root = heap.root(receiver).unwrap();
    auto *state = heap.disposable_state(receiver);
    bool invalid = !state || state->async != async;
    if (fn == Fn::AsyncStackDispose || fn == Fn::AsyncIteratorDispose) {
        auto cap = rstd_try(capability(context, span));
        auto roots = promise::retain(context, cap);
        if (fn == Fn::AsyncIteratorDispose)
            return close_iterator(context, receiver, cap, span);
        if (invalid)
            return promise::reject_abrupt(
                context, cap, context.type_error("invalid async disposable stack"_str), span);
        if (state->disposed) {
            rstd_try(promise::call_one(context, cap.resolve, Value{}, span));
            return normal(cap.promise);
        }
        state->disposed = true;
        return drain(context, receiver, *state, cap, span);
    }
    if (invalid)
        return Ok(context.type_error("invalid disposable stack"_str));
    if (fn == Fn::StackDisposed || fn == Fn::AsyncStackDisposed)
        return normal(Value::Boolean(state->disposed));
    if (fn == Fn::StackDispose) {
        if (state->disposed)
            return normal(Value{});
        auto closed = rstd_try(dispose_resources(context, receiver, Completion::normal(), span));
        return Ok(rstd::move(closed).update_empty(Value{}));
    }
    if (state->disposed) {
        auto error = heap.make_error(context.intrinsics().error_prototypes[3]).unwrap();
        return Ok(Completion::throw_(error.value()));
    }
    if (fn == Fn::StackMove || fn == Fn::AsyncStackMove) {
        auto other = make(context, async);
        heap.disposable_state(other.value())->entries = rstd::move(state->entries);
        state->disposed = true;
        return normal(other.value());
    }
    auto input = argument(args, 0);
    if (fn == Fn::StackUse || fn == Fn::AsyncStackUse)
        return add(context, receiver, input, async, span);
    bool adopt = fn == Fn::StackAdopt || fn == Fn::AsyncStackAdopt;
    auto method = argument(args, adopt ? 1 : 0);
    if (!context.is_callable(method))
        return Ok(context.type_error("invalid dispose callback"_str));
    if (!adopt)
        input = Value{};
    state->entries.push(
        DisposableResource{input, method, adopt ? DisposeCall::Adopt : DisposeCall::Defer, async});
    return normal(input);
}
template <class Context> void initialize(Context &context, ObjectId global) {
    auto &heap = context.heap();
    auto intr = context.intrinsics();
    auto install = [&](bool async) {
        auto name = async ? "AsyncDisposableStack"_str : "DisposableStack"_str;
        auto prototype = async ? intr.async_disposable_prototype : intr.disposable_prototype;
        auto constructor =
            context.make_function(async ? Fn::AsyncDisposableStack : Fn::DisposableStack, name, 0);
        auto id = constructor.value().as_Object().id;
        data(heap, global, name, constructor.value());
        (void)heap
            .define_data_property(
                id, {text("prototype"_str), Value::Object(prototype), false, false, false})
            .unwrap();
        data(heap, prototype, "constructor"_str, constructor.value());
        auto get = context.make_function(async ? Fn::AsyncStackDisposed : Fn::StackDisposed,
                                         "get disposed"_str, 0);
        (void)heap
            .define_accessor_property(prototype,
                                      {text("disposed"_str), get.value(), Value{}, false, true})
            .unwrap();
        method(context, prototype, async ? Fn::AsyncStackUse : Fn::StackUse, "use"_str, 1);
        method(context, prototype, async ? Fn::AsyncStackAdopt : Fn::StackAdopt, "adopt"_str, 2);
        method(context, prototype, async ? Fn::AsyncStackDefer : Fn::StackDefer, "defer"_str, 1);
        method(context, prototype, async ? Fn::AsyncStackMove : Fn::StackMove, "move"_str, 0);
        auto dispose_name = async ? "disposeAsync"_str : "dispose"_str;
        auto dispose = context.make_function(async ? Fn::AsyncStackDispose : Fn::StackDispose,
                                             dispose_name, 0);
        data(heap, prototype, dispose_name, dispose.value());
        auto symbol =
            JsSymbol::well_known(async ? WellKnownSymbol::AsyncDispose : WellKnownSymbol::Dispose);
        (void)heap.define_data_property(prototype, {symbol, dispose.value(), true, false, true})
            .unwrap();
        (void)heap
            .define_data_property(prototype, {JsSymbol::well_known(WellKnownSymbol::ToStringTag),
                                              Value::String(text(name)), false, false, true})
            .unwrap();
    };
    install(false);
    install(true);
    auto close = context.make_function(Fn::AsyncIteratorDispose, "[Symbol.asyncDispose]"_str, 0);
    (void)heap
        .define_data_property(
            intr.async_iterator_prototype,
            {JsSymbol::well_known(WellKnownSymbol::AsyncDispose), close.value(), true, false, true})
        .unwrap();
}
} // namespace vecjs::builtins::resource
