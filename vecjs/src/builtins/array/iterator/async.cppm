module;
#include <rstd/macro.hpp>
export module vecjs:builtins.array.iterator.async;
export import :builtins.common;
import :builtins.promise;
import :core.array.iterator.core;
import rstd;
using namespace rstd::prelude;
using namespace rstd::literals;

export namespace vecjs::builtins::async_iterator {
inline auto handles(NativeFunction function) -> bool {
    return function == NativeFunction::AsyncFromSyncNext ||
           function == NativeFunction::AsyncFromSyncReturn ||
           function == NativeFunction::AsyncFromSyncThrow;
}
template <class Context>
auto continuation(Context &context, Value result, const PromiseCapability &cap,
                  iteration::Record &record, bool close_on_rejection, Span span)
    -> Result<Completion, Diagnostic> {
    auto root = context.heap().root(result).unwrap();
    auto done = rstd_try(context.get(result, text("done"_str), span));
    if (done.abrupt())
        return Ok(rstd::move(done));
    bool complete = done.value()->to_boolean();
    auto value = rstd_try(context.get(result, text("value"_str), span));
    if (value.abrupt())
        return Ok(rstd::move(value));
    auto retained = context.heap().root(*value.value()).unwrap();
    auto wrapped = rstd_try(promise::resolve(
        context, Value::Object(context.intrinsics().promise_constructor), *value.value(), span));
    if (wrapped.abrupt()) {
        if (!complete && close_on_rejection)
            return iteration::close(context, record, rstd::move(wrapped), span);
        return Ok(rstd::move(wrapped));
    }
    auto awaited = context.heap().root(*wrapped.value()).unwrap();
    auto fulfilled = context.make_closure(NativeClosure::AsyncFromSyncUnwrap(complete), 1);
    Option<Root> rejected;
    if (!complete && close_on_rejection)
        rejected = Some(
            context.make_closure(NativeClosure::AsyncFromSyncClose(iteration::store(record)), 1));
    (void)promise::perform_then(context, awaited.value(), fulfilled.value(),
                                rejected.is_some() ? rejected->value() : Value{},
                                Some(PromiseCapability(cap)));
    return normal(cap.promise);
}
template <class Context>
auto invoke(Context &context, NativeFunction function, Value receiver, slice<Value> arguments,
            Span span) -> Result<Completion, Diagnostic> {
    auto receiver_root = context.heap().root(receiver).unwrap();
    auto created = rstd_try(promise::capability(
        context, Value::Object(context.intrinsics().promise_constructor), span));
    rstd_assert(created.is_Capability());
    auto cap = rstd::move(created.as_Capability().value);
    auto roots = promise::retain(context, cap);
    auto operation = [&]() -> Result<Completion, Diagnostic> {
        if (!receiver.is_Object())
            return Ok(context.type_error("receiver is not an async-from-sync iterator"_str));
        auto stored = context.heap().async_from_sync_record(receiver.as_Object().id);
        if (stored.is_err())
            return Ok(context.type_error("receiver is not an async-from-sync iterator"_str));
        auto record = iteration::retain(context.heap(), stored.unwrap()).unwrap();
        auto result = Completion::normal();
        if (function == NativeFunction::AsyncFromSyncNext)
            result = rstd_try(iteration::next(
                context, record, span,
                arguments.is_empty() ? None<Value>() : Some(Value(arguments[usize()]))));
        else {
            bool returning = function == NativeFunction::AsyncFromSyncReturn;
            auto method =
                rstd_try(iteration::method(context, record.iterator.value(),
                                           text(returning ? "return"_str : "throw"_str), span));
            if (method.abrupt())
                return Ok(rstd::move(method));
            if (method.value()->is_Undefined()) {
                if (returning) {
                    auto finished =
                        iteration::result(context.heap(), context.intrinsics().object_prototype,
                                          argument(arguments, 0), true);
                    auto result_root = context.heap().root(*finished.value()).unwrap();
                    rstd_try(promise::call_one(context, cap.resolve, *finished.value(), span));
                    return normal(cap.promise);
                }
                auto closed =
                    rstd_try(iteration::close(context, record, Completion::normal(), span));
                if (closed.abrupt())
                    return Ok(rstd::move(closed));
                return Ok(context.type_error("synchronous iterator has no throw method"_str));
            }
            Vec<Value> forwarded;
            if (!arguments.is_empty())
                forwarded.push(Value(arguments[usize()]));
            result = rstd_try(promise::call(context, *method.value(), record.iterator.value(),
                                            forwarded.as_slice(), span));
        }
        if (result.abrupt())
            return Ok(rstd::move(result));
        if (!result.value()->is_Object())
            return Ok(context.type_error("iterator result is not an object"_str));
        return continuation(context, *result.value(), cap, record,
                            function != NativeFunction::AsyncFromSyncReturn, span);
    }();
    auto completed = rstd_try(rstd::move(operation));
    if (completed.abrupt())
        rstd_try(promise::call_one(context, cap.reject, *completed.value(), span));
    return normal(cap.promise);
}
template <class Context>
auto resume(Context &context, const NativeClosure &closure, Value value, Span span)
    -> Result<Completion, Diagnostic> {
    auto root = context.heap().root(value).unwrap();
    if (closure.is_AsyncFromSyncUnwrap())
        return Ok(iteration::result(context.heap(), context.intrinsics().object_prototype, value,
                                    closure.as_AsyncFromSyncUnwrap().done));
    auto record =
        iteration::retain(context.heap(), closure.as_AsyncFromSyncClose().record).unwrap();
    return iteration::close(context, record, Completion::throw_(value), span);
}
template <class Context>
auto from_sync(Context &context, const iteration::Record &record, Span span)
    -> Result<iteration::Acquisition, Diagnostic> {
    auto wrapper = context.heap()
                       .make_async_from_sync(iteration::store(record),
                                             context.intrinsics().async_from_sync_prototype)
                       .unwrap();
    return iteration::direct(context, wrapper.value(), span);
}
template <class Context>
auto get(Context &context, Value object, Span span) -> Result<iteration::Acquisition, Diagnostic> {
    auto root = context.heap().root(object).unwrap();
    auto method = rstd_try(iteration::method(
        context, object, JsSymbol::well_known(WellKnownSymbol::AsyncIterator), span));
    if (method.abrupt())
        return Ok(iteration::Acquisition::Abrupt(rstd::move(method)));
    if (!method.value()->is_Undefined())
        return iteration::from_method(context, object, *method.value(), span);
    auto sync = rstd_try(iteration::get(context, object, span));
    if (sync.is_Abrupt())
        return Ok(rstd::move(sync));
    return from_sync(context, sync.as_Iterator().record, span);
}
template <class Context>
auto next(Context &context, const IteratorRecordData &data, Span span)
    -> Result<Completion, Diagnostic> {
    auto record = iteration::retain(context.heap(), data).unwrap();
    return promise::call(context, record.next_method.value(), record.iterator.value(), {}, span);
}
template <class Context>
auto step_value(Context &context, Value result, Span span) -> Result<Completion, Diagnostic> {
    auto root = context.heap().root(result).unwrap();
    if (!result.is_Object())
        return Ok(context.type_error("async iterator result is not an object"_str));
    auto done = rstd_try(context.get(result, text("done"_str), span));
    if (done.abrupt())
        return Ok(rstd::move(done));
    if (done.value()->to_boolean())
        return Ok(Completion::normal());
    return context.get(result, text("value"_str), span);
}
template <class Context>
auto close(Context &context, const IteratorRecordData &data, Span span)
    -> Result<Completion, Diagnostic> {
    auto record = iteration::retain(context.heap(), data).unwrap();
    auto method =
        rstd_try(iteration::method(context, record.iterator.value(), text("return"_str), span));
    if (method.abrupt())
        return Ok(rstd::move(method));
    if (method.value()->is_Undefined())
        return Ok(Completion::normal());
    return promise::call(context, *method.value(), record.iterator.value(), {}, span);
}
template <class Context>
auto finish_close(Context &context, Completion result, Completion pending) -> Completion {
    if (pending.kind() == CompletionKind::Throw)
        return rstd::move(pending);
    if (result.abrupt())
        return rstd::move(result);
    if (result.value().is_some() && !result.value()->is_Object())
        return context.type_error("async iterator return result is not an object"_str);
    return rstd::move(pending);
}
template <class Context>
auto delegate(Context &context, AsyncIteratorDelegationData &state, Completion received, Span span)
    -> Result<IteratorDelegationResult, Diagnostic> {
    auto record = iteration::retain(context.heap(), state.iterator).unwrap();
    auto root = context.heap().root(*received.value()).unwrap();
    if (state.position == AsyncDelegationPosition::MissingReturn)
        return Ok(IteratorDelegationResult::Complete(
            received.abrupt() ? rstd::move(received) : Completion::return_(*received.value())));
    if (state.position == AsyncDelegationPosition::Result ||
        state.position == AsyncDelegationPosition::Close) {
        if (received.abrupt())
            return Ok(IteratorDelegationResult::Complete(rstd::move(received)));
        if (!received.value()->is_Object())
            return Ok(IteratorDelegationResult::Complete(
                context.type_error("async iterator result is not an object"_str)));
        if (state.position == AsyncDelegationPosition::Close)
            return Ok(IteratorDelegationResult::Complete(
                context.type_error("delegated async iterator has no throw method"_str)));
        auto done = rstd_try(context.get(*received.value(), text("done"_str), span));
        if (done.abrupt())
            return Ok(IteratorDelegationResult::Complete(rstd::move(done)));
        bool complete = done.value()->to_boolean();
        auto value = rstd_try(context.get(*received.value(), text("value"_str), span));
        if (value.abrupt())
            return Ok(IteratorDelegationResult::Complete(rstd::move(value)));
        if (complete)
            return Ok(IteratorDelegationResult::Complete(state.returning
                                                             ? Completion::return_(*value.value())
                                                             : Completion::normal(*value.value())));
        state.position = AsyncDelegationPosition::Request;
        return Ok(IteratorDelegationResult::Yield(*value.value()));
    }
    if (state.position == AsyncDelegationPosition::UnwrapReturn) {
        if (!received.abrupt())
            received = Completion::return_(*received.value());
    } else if (received.kind() == CompletionKind::Return) {
        state.position = AsyncDelegationPosition::UnwrapReturn;
        return Ok(IteratorDelegationResult::Await(*received.value()));
    }
    state.returning = received.kind() == CompletionKind::Return;
    Value callable = record.next_method.value();
    if (received.abrupt()) {
        auto method =
            rstd_try(iteration::method(context, record.iterator.value(),
                                       text(state.returning ? "return"_str : "throw"_str), span));
        if (method.abrupt())
            return Ok(IteratorDelegationResult::Complete(rstd::move(method)));
        callable = *method.value();
        if (callable.is_Undefined()) {
            if (state.returning) {
                state.position = AsyncDelegationPosition::MissingReturn;
                return Ok(IteratorDelegationResult::Await(*received.value()));
            }
            auto closing = rstd_try(close(context, state.iterator, span));
            if (closing.abrupt())
                return Ok(IteratorDelegationResult::Complete(rstd::move(closing)));
            if (closing.value().is_none())
                return Ok(IteratorDelegationResult::Complete(
                    context.type_error("delegated async iterator has no throw method"_str)));
            state.position = AsyncDelegationPosition::Close;
            return Ok(IteratorDelegationResult::Await(*closing.value()));
        }
    }
    Vec<Value> arguments;
    arguments.push(Value(*received.value()));
    auto result = rstd_try(
        promise::call(context, callable, record.iterator.value(), arguments.as_slice(), span));
    if (result.abrupt())
        return Ok(IteratorDelegationResult::Complete(rstd::move(result)));
    state.position = AsyncDelegationPosition::Result;
    return Ok(IteratorDelegationResult::Await(*result.value()));
}
template <class Context> void initialize(Context &context) {
    auto prototype = context.intrinsics().async_from_sync_prototype;
    method(context, prototype, NativeFunction::AsyncFromSyncNext, "next"_str, 1);
    method(context, prototype, NativeFunction::AsyncFromSyncReturn, "return"_str, 1);
    method(context, prototype, NativeFunction::AsyncFromSyncThrow, "throw"_str, 1);
}
} // namespace vecjs::builtins::async_iterator
