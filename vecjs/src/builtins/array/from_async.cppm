module;
#include <rstd/macro.hpp>
export module vecjs:builtins.array.from_async;
import :builtins.common;
import :builtins.array.core;
import :builtins.array.iterator.async;
import :builtins.promise;
import :core.array.iterator.core;
import :core.value.number;
import rstd;
using namespace rstd::prelude;
using namespace rstd::literals;

export namespace vecjs::builtins::array_from_async {
using State = rstd::rc::Rc<ArrayFromAsyncState>;
using Step = ArrayFromAsyncStep;
using Outcome = Result<Completion, Diagnostic>;

template <class Context>
auto suspend(Context &context, State &state, Step step, Value value, Span span) -> Outcome {
    auto wrapped = rstd_try(promise::resolve(
        context, Value::Object(context.intrinsics().promise_constructor), value, span));
    if (wrapped.abrupt())
        return Ok(rstd::move(wrapped));
    auto awaited = context.heap().root(*wrapped.value()).unwrap();
    state.get()->step = step;
    auto fulfilled = context.make_closure(NativeClosure::ArrayFromAsync(state, false), 1);
    auto rejected = context.make_closure(NativeClosure::ArrayFromAsync(state, true), 1);
    (void)promise::perform_then(context, awaited.value(), fulfilled.value(), rejected.value());
    return Ok(Completion::normal());
}

template <class Context>
auto fail(Context &context, State &state, Completion result, Span span) -> Outcome {
    if (!state->iterator)
        return Ok(rstd::move(result));
    auto pending = context.heap().root(*result.value()).unwrap();
    auto closed = rstd_try(async_iterator::close(context, *state->iterator, span));
    if (!closed.abrupt() && closed.value().is_some()) {
        state.get()->error = pending.value();
        auto waiting = rstd_try(suspend(context, state, Step::Close, *closed.value(), span));
        if (!waiting.abrupt())
            return Ok(rstd::move(waiting));
    }
    return Ok(rstd::move(result));
}

template <class Context> auto request(Context &context, State &state, Span span) -> Outcome {
    rstd_try(context.tick(span));
    if (!state->iterator && state->index == state->length)
        return array_factory::finish(context, state->target, state->index, span);
    if (state->index >= 9007199254740991.0)
        return fail(context, state, context.type_error("too many Array.fromAsync items"_str), span);
    auto input =
        state->iterator
            ? rstd_try(async_iterator::next(context, *state->iterator, span))
            : rstd_try(context.get(state->array_like, number::to_string(state->index), span));
    if (input.abrupt())
        return Ok(rstd::move(input));
    return suspend(context, state, Step::Input, *input.value(), span);
}

template <class Context>
auto advance(Context &context, State &state, Value value, bool reject, Span span) -> Outcome {
    if (state->step == Step::Close)
        return Ok(Completion::throw_(state->error));
    if (reject) {
        if (state->step == Step::Mapped)
            return fail(context, state, Completion::throw_(value), span);
        return Ok(Completion::throw_(value));
    }
    if (state->step == Step::Input) {
        if (state->iterator) {
            auto next = rstd_try(async_iterator::step_value(context, value, span));
            if (next.abrupt())
                return Ok(rstd::move(next));
            if (next.value().is_none())
                return array_factory::finish(context, state->target, state->index, span);
            value = *next.value();
        }
        if (!state->mapper.is_Undefined()) {
            auto mapped = rstd_try(array_factory::map(context, state->mapper, state->receiver,
                                                      value, state->index, span));
            if (!mapped.abrupt())
                mapped = rstd_try(suspend(context, state, Step::Mapped, *mapped.value(), span));
            if (mapped.abrupt())
                return fail(context, state, rstd::move(mapped), span);
            return Ok(rstd::move(mapped));
        }
    }
    auto defined =
        rstd_try(array_factory::element(context, state->target, state->index, value, span));
    if (defined.abrupt())
        return fail(context, state, rstd::move(defined), span);
    ++state.get()->index;
    return request(context, state, span);
}

template <class Context>
auto start(Context &context, State &state, Value constructor, Value source, Span span) -> Outcome {
    if (!state->mapper.is_Undefined() && !context.is_callable(state->mapper))
        return Ok(context.type_error("Array.fromAsync mapper is not callable"_str));
    auto method = rstd_try(iteration::method(
        context, source, JsSymbol::well_known(WellKnownSymbol::AsyncIterator), span));
    if (method.abrupt())
        return Ok(rstd::move(method));
    bool sync = method.value()->is_Undefined();
    if (sync) {
        method = rstd_try(iteration::method(context, source,
                                            JsSymbol::well_known(WellKnownSymbol::Iterator), span));
        if (method.abrupt())
            return Ok(rstd::move(method));
    }
    Option<double> length;
    if (!method.value()->is_Undefined()) {
        auto acquired = rstd_try(iteration::from_method(context, source, *method.value(), span));
        if (sync && acquired.is_Iterator())
            acquired =
                rstd_try(async_iterator::from_sync(context, acquired.as_Iterator().record, span));
        if (acquired.is_Abrupt())
            return Ok(rstd::move(acquired.as_Abrupt().completion));
        state.get()->iterator = Some(iteration::store(acquired.as_Iterator().record));
    } else {
        auto boxed = rstd_try(context.to_object(source, span));
        if (boxed.abrupt())
            return Ok(rstd::move(boxed));
        state.get()->array_like = *boxed.value();
        auto count = rstd_try(coercion::length_of_array_like(context, state->array_like, span));
        if (count.abrupt())
            return Ok(rstd::move(count));
        state.get()->length = count.value()->as_Number().value;
        length = Some(double(state->length));
    }
    auto made = rstd_try(array_factory::create(context, constructor, length, span));
    if (made.abrupt())
        return Ok(rstd::move(made));
    state.get()->target = *made.value();
    return request(context, state, span);
}

template <class Context>
auto complete(Context &context, const PromiseCapability &cap, Completion result, Span span)
    -> Outcome {
    if (result.value().is_none())
        return normal(Value{});
    return promise::call_one(context, result.abrupt() ? cap.reject : cap.resolve, *result.value(),
                             span);
}

template <class Context>
auto resume(Context &context, const NativeClosure &closure, Value value, Span span) -> Outcome {
    auto state = closure.as_ArrayFromAsync().state;
    auto roots = context.heap().retain_active(*state);
    auto root = context.heap().root(value).unwrap();
    auto result =
        rstd_try(advance(context, state, value, closure.as_ArrayFromAsync().reject, span));
    return complete(context, state->capability, rstd::move(result), span);
}

template <class Context>
auto invoke(Context &context, Value constructor, slice<Value> arguments, Span span) -> Outcome {
    auto receiver = context.heap().root(constructor).unwrap();
    auto source = context.heap().root(argument(arguments, 0)).unwrap();
    auto state = rstd::rc::make_rc<ArrayFromAsyncState>();
    state.get()->mapper = argument(arguments, 1);
    state.get()->receiver = argument(arguments, 2);
    auto roots = context.heap().retain_active(*state);
    auto created = rstd_try(promise::capability(
        context, Value::Object(context.intrinsics().promise_constructor), span));
    rstd_assert(created.is_Capability());
    state.get()->capability = rstd::move(created.as_Capability().value);
    auto result = rstd_try(start(context, state, receiver.value(), source.value(), span));
    rstd_try(complete(context, state->capability, rstd::move(result), span));
    return normal(state->capability.promise);
}
} // namespace vecjs::builtins::array_from_async
