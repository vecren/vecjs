module;
#include <rstd/macro.hpp>

export module vecjs:builtins.array.iterator.core;
export import :builtins.common;
import :core.array.iterator.core;
import :builtins.array.iterator.joint;
import :core.value.number;
import rstd;
using namespace rstd::prelude;
using namespace rstd::literals;

export namespace vecjs::builtins::iterator_helpers {
inline auto handles(NativeFunction function) -> bool {
    return function >= NativeFunction::IteratorFrom && function <= NativeFunction::IteratorFind;
}
template <class Context>
auto result(Context &context, Value value, bool done) -> Result<Completion, Diagnostic> {
    return Ok(iteration::result(context.heap(), context.intrinsics().object_prototype,
                                rstd::move(value), done));
}
inline auto advance_counter(rstd::uint64_t &counter, Span span) -> Result<rstd::empty, Diagnostic> {
    if (counter == ~rstd::uint64_t(0))
        return Err(
            Diagnostic{DiagnosticKind::ResourceLimit, span, "iterator counter limit exceeded"_str});
    ++counter;
    return Ok(rstd::empty{});
}
class ResumeGuard {
    Heap &heap_;
    Root helper_;
    bool active_;
    Option<IteratorHelperSnapshot> next_;

  public:
    ResumeGuard(Heap &heap, ObjectId helper, bool active)
        : heap_(heap), helper_(heap.root(Value::Object(helper)).unwrap()), active_(active) {}
    ~ResumeGuard() {
        if (active_)
            heap_.finish_iterator_helper(helper_.value().as_Object().id, rstd::move(next_))
                .unwrap();
    }
    void yield(IteratorHelperSnapshot snapshot) { next_ = Some(rstd::move(snapshot)); }
};
template <class Context>
auto resume(Context &context, Value receiver, bool returning, Span span)
    -> Result<Completion, Diagnostic> {
    auto &heap = context.heap();
    if (!receiver.is_Object())
        return Ok(context.type_error("incompatible iterator helper receiver"_str));
    auto resumed = heap.resume_iterator_helper(receiver.as_Object().id, returning);
    if (resumed.is_err())
        return Ok(context.type_error("incompatible or executing iterator helper"_str));
    auto state = resumed.unwrap();
    if (state.is_none())
        return result(context, Value{}, true);
    ResumeGuard guard(heap, receiver.as_Object().id, state->started);
    if (state->kind == IteratorHelperKind::Concat)
        return joint::resume_concat(context, *state, guard, returning, span);
    if (state->kind == IteratorHelperKind::Zip || state->kind == IteratorHelperKind::ZipKeyed)
        return joint::resume_zip(context, *state, guard, returning, span);
    auto outer = iteration::retain(heap, *state->outer).unwrap();
    auto callback = heap.root(state->callback).unwrap();
    Option<iteration::Record> inner;
    if (state->inner.is_some())
        inner = Some(iteration::retain(heap, *state->inner).unwrap());
    if (returning) {
        auto completion = state->started ? Completion::return_(Value{}) : Completion::normal();
        if (inner.is_some())
            completion = rstd_try(iteration::close(context, *inner, rstd::move(completion), span));
        completion = rstd_try(iteration::close(context, outer, rstd::move(completion), span));
        if (completion.kind() == CompletionKind::Throw)
            return Ok(rstd::move(completion));
        return result(context, Value{}, true);
    }
    auto yield = [&](Value value) -> Result<Completion, Diagnostic> {
        state->outer = Some(iteration::store(outer));
        state->inner = inner.is_some() ? Some(iteration::store(*inner)) : None();
        guard.yield(state.take().unwrap());
        return result(context, rstd::move(value), false);
    };
    if (state->kind == IteratorHelperKind::Chunks || state->kind == IteratorHelperKind::Windows) {
        auto group = heap.make_array(0, Some(context.intrinsics().array_prototype)).unwrap();
        auto previous = rstd::move(state->window);
        rstd::uint64_t count = 0;
        auto append = [&](Value item) {
            (void)heap
                .define_data_property(group.value().as_Object().id,
                                      {number::to_string(static_cast<double>(count)), item})
                .unwrap();
            if (state->kind == IteratorHelperKind::Windows && count != 0)
                state->window.push(rstd::move(item));
            ++count;
        };
        for (const auto &item : previous)
            append(item);
        while (count < state->remaining) {
            rstd_try(context.tick(span));
            auto next = rstd_try(iteration::step_value(context, outer, span));
            if (next.abrupt())
                return Ok(rstd::move(next));
            if (next.value().is_none()) {
                if (count && previous.is_empty() && state->allow_partial)
                    return result(context, group.value(), false);
                return result(context, Value{}, true);
            }
            append(*next.value());
        }
        return yield(group.value());
    }
    for (;;) {
        rstd_try(context.tick(span));
        if (state->kind == IteratorHelperKind::FlatMap && inner.is_some()) {
            auto next = rstd_try(iteration::step_value(context, *inner, span));
            if (next.abrupt())
                return iteration::close(context, outer, rstd::move(next), span);
            if (next.value().is_some())
                return yield(*next.value());
            inner = None();
            rstd_try(advance_counter(state->counter, span));
        }
        if (state->kind == IteratorHelperKind::Take && !state->unlimited && state->remaining == 0) {
            auto closed =
                rstd_try(iteration::close(context, outer, Completion::return_(Value{}), span));
            if (closed.kind() == CompletionKind::Throw)
                return Ok(rstd::move(closed));
            return result(context, Value{}, true);
        }
        if (state->kind == IteratorHelperKind::Drop && (state->unlimited || state->remaining > 0)) {
            if (!state->unlimited)
                --state->remaining;
            auto skipped = rstd_try(iteration::step(context, outer, span));
            if (skipped.abrupt())
                return Ok(rstd::move(skipped));
            if (skipped.value().is_none())
                return result(context, Value{}, true);
            rstd_try(advance_counter(state->counter, span));
            continue;
        }
        if (state->kind == IteratorHelperKind::Take && !state->unlimited)
            --state->remaining;
        auto next = rstd_try(iteration::step_value(context, outer, span));
        if (next.abrupt())
            return Ok(rstd::move(next));
        if (next.value().is_none())
            return result(context, Value{}, true);
        auto value = heap.root(*next.value()).unwrap();
        if (state->kind == IteratorHelperKind::Take || state->kind == IteratorHelperKind::Drop) {
            rstd_try(advance_counter(state->counter, span));
            return yield(value.value());
        }
        Vec<Value> arguments;
        arguments.push(value.value());
        arguments.push(Value::Number(static_cast<double>(state->counter)));
        auto called = rstd_try(context.call(callback.value(), Value{}, arguments.as_slice(), span));
        if (called.abrupt())
            return iteration::close(context, outer, rstd::move(called), span);
        if (state->kind == IteratorHelperKind::FlatMap) {
            auto acquired = rstd_try(iteration::flattenable(context, *called.value(), false, span));
            if (acquired.is_Abrupt())
                return iteration::close(context, outer, rstd::move(acquired.as_Abrupt().completion),
                                        span);
            inner = Some(rstd::move(acquired.as_Iterator().record));
            continue;
        }
        rstd_try(advance_counter(state->counter, span));
        if (state->kind == IteratorHelperKind::Map)
            return yield(*called.value());
        if (called.value()->to_boolean())
            return yield(value.value());
    }
}
template <class Context>
auto consume(Context &context, NativeFunction function, iteration::Record &record, Value callback,
             slice<Value> args, Span span) -> Result<Completion, Diagnostic> {
    auto &heap = context.heap();
    auto callback_root = heap.root(callback).unwrap();
    auto accumulator = heap.root(argument(args, 1)).unwrap();
    Option<Root> array;
    rstd::uint64_t counter = 0;
    if (function == NativeFunction::IteratorToArray)
        array = Some(heap.make_array(0, Some(context.intrinsics().array_prototype)).unwrap());
    if (function == NativeFunction::IteratorReduce && args.len() < usize(2)) {
        auto first = rstd_try(iteration::step_value(context, record, span));
        if (first.abrupt())
            return Ok(rstd::move(first));
        if (first.value().is_none())
            return Ok(
                context.type_error("cannot reduce an empty iterator without an initial value"_str));
        accumulator = heap.root(*first.value()).unwrap();
        counter = 1;
    }
    for (;;) {
        rstd_try(context.tick(span));
        auto next = rstd_try(iteration::step_value(context, record, span));
        if (next.abrupt())
            return Ok(rstd::move(next));
        if (next.value().is_none()) {
            if (array.is_some()) {
                if (counter > 0xffffffffu)
                    return Ok(context.range_error("invalid array length"_str));
                return normal(array->value());
            }
            if (function == NativeFunction::IteratorReduce)
                return normal(accumulator.value());
            if (function == NativeFunction::IteratorSome ||
                function == NativeFunction::IteratorEvery)
                return normal(Value::Boolean(function == NativeFunction::IteratorEvery));
            return normal(Value{});
        }
        auto value = heap.root(*next.value()).unwrap();
        if (array.is_some()) {
            (void)heap
                .define_data_property(
                    array->value().as_Object().id,
                    {number::to_string(static_cast<double>(counter)), value.value()})
                .unwrap();
        } else {
            Vec<Value> arguments;
            if (function == NativeFunction::IteratorReduce)
                arguments.push(accumulator.value());
            arguments.push(value.value());
            arguments.push(Value::Number(static_cast<double>(counter)));
            auto called =
                rstd_try(context.call(callback_root.value(), Value{}, arguments.as_slice(), span));
            if (called.abrupt())
                return iteration::close(context, record, rstd::move(called), span);
            if (function == NativeFunction::IteratorReduce)
                accumulator = heap.root(*called.value()).unwrap();
            else if (function != NativeFunction::IteratorForEach) {
                bool selected = called.value()->to_boolean();
                if ((function == NativeFunction::IteratorEvery && !selected) ||
                    (function != NativeFunction::IteratorEvery && selected)) {
                    auto result = function == NativeFunction::IteratorFind
                                      ? value.value()
                                      : Value::Boolean(selected);
                    return iteration::close(context, record, Completion::normal(result), span);
                }
            }
        }
        rstd_try(advance_counter(counter, span));
    }
}
template <class Context>
auto consume_values(Context &context, NativeFunction function, iteration::Record &record,
                    Value search, double skip, const JsString &separator, Span span)
    -> Result<Completion, Diagnostic> {
    bool includes = function == NativeFunction::IteratorIncludes;
    Vec<u16> output;
    bool first = true;
    for (;;) {
        rstd_try(context.tick(span));
        auto next = rstd_try(iteration::step_value(context, record, span));
        if (next.abrupt())
            return Ok(rstd::move(next));
        if (next.value().is_none()) {
            if (includes)
                return normal(Value::Boolean(false));
            return normal(Value::String(JsString::from_units(rstd::move(output))));
        }
        if (includes) {
            if (skip > 0)
                --skip;
            else if (same_value_zero(search, *next.value()))
                return iteration::close(context, record, Completion::normal(Value::Boolean(true)),
                                        span);
            continue;
        }
        if (!first)
            output.extend_from_slice(separator.units());
        first = false;
        if (!next.value()->is_Null() && !next.value()->is_Undefined()) {
            auto value = context.heap().root(*next.value()).unwrap();
            auto part = rstd_try(coercion::to_string(context, value.value(), span));
            if (part.abrupt())
                return iteration::close(context, record, rstd::move(part), span);
            output.extend_from_slice(part.value()->as_String().value.units());
        }
    }
}

template <class Context>
auto invoke(Context &context, NativeFunction function, Value receiver, slice<Value> args, Span span)
    -> Result<Completion, Diagnostic> {
    auto &heap = context.heap();
    auto intrinsics = context.intrinsics();
    if (function == NativeFunction::IteratorConcat)
        return joint::concat(context, args, span);
    if (function == NativeFunction::IteratorZip || function == NativeFunction::IteratorZipKeyed)
        return joint::zip(context, args, function == NativeFunction::IteratorZipKeyed, span);
    if (function == NativeFunction::IteratorDispose) {
        auto owner = heap.root(receiver).unwrap();
        auto method = rstd_try(iteration::method(context, receiver, text("return"_str), span));
        if (method.abrupt())
            return Ok(rstd::move(method));
        if (!method.value()->is_Undefined()) {
            auto callable = heap.root(*method.value()).unwrap();
            auto called = rstd_try(context.call(callable.value(), owner.value(), {}, span));
            if (called.abrupt())
                return Ok(rstd::move(called));
        }
        return normal(Value{});
    }
    if (function == NativeFunction::IteratorFrom) {
        auto acquired = rstd_try(iteration::flattenable(context, argument(args, 0), true, span));
        if (acquired.is_Abrupt())
            return Ok(rstd::move(acquired.as_Abrupt().completion));
        auto &record = acquired.as_Iterator().record;
        auto matches = rstd_try(context.ordinary_has_instance(
            Value::Object(intrinsics.iterator_constructor), record.iterator.value(), span));
        if (matches.abrupt())
            return Ok(rstd::move(matches));
        if (matches.value()->to_boolean())
            return normal(record.iterator.value());
        return normal(heap.make_iterator_wrapper(iteration::store(record),
                                                 intrinsics.iterator_wrapper_prototype)
                          .unwrap()
                          .value());
    }
    if (function == NativeFunction::IteratorHelperNext ||
        function == NativeFunction::IteratorHelperReturn)
        return resume(context, receiver, function == NativeFunction::IteratorHelperReturn, span);
    if (!receiver.is_Object())
        return Ok(context.type_error("iterator receiver is not an object"_str));
    auto receiver_root = heap.root(receiver).unwrap();
    if (function == NativeFunction::IteratorWrapperNext ||
        function == NativeFunction::IteratorWrapperReturn) {
        auto stored = heap.wrapped_iterator(receiver.as_Object().id);
        if (stored.is_err())
            return Ok(context.type_error("incompatible iterator wrapper receiver"_str));
        auto record = iteration::retain(heap, stored.unwrap()).unwrap();
        if (function == NativeFunction::IteratorWrapperNext)
            return context.call(record.next_method.value(), record.iterator.value(), {}, span);
        auto method =
            rstd_try(iteration::method(context, record.iterator.value(), text("return"_str), span));
        if (method.abrupt())
            return Ok(rstd::move(method));
        if (method.value()->is_Undefined())
            return result(context, Value{}, true);
        auto callable = heap.root(*method.value()).unwrap();
        return context.call(callable.value(), record.iterator.value(), {}, span);
    }
    auto callback = argument(args, 0);
    auto callback_root = heap.root(callback).unwrap();
    auto initial_root = heap.root(argument(args, 1)).unwrap();
    auto temporary = iteration::retain(heap, {receiver, Value{}, false}).unwrap();
    double limit = 0;
    bool partial = function == NativeFunction::IteratorChunks;
    JsString separator;
    if (function == NativeFunction::IteratorChunks || function == NativeFunction::IteratorWindows) {
        if (!callback.is_Number() || !f64(callback.as_Number().value).is_finite() ||
            number::to_integer(callback.as_Number().value) != callback.as_Number().value)
            return iteration::close(context, temporary,
                                    context.type_error("expected an integer size"_str), span);
        limit = callback.as_Number().value;
        if (limit < 1 || limit > 0xffffffffu)
            return iteration::close(context, temporary,
                                    context.range_error("invalid iterator size"_str), span);
        auto mode = initial_root.value();
        if (!partial && !mode.is_Undefined()) {
            partial = mode.is_String() && mode.as_String().value == text("allow-partial"_str);
            if (!partial && (!mode.is_String() || mode.as_String().value != text("only-full"_str)))
                return iteration::close(context, temporary,
                                        context.type_error("invalid window mode"_str), span);
        }
    } else if (function == NativeFunction::IteratorIncludes) {
        auto skip = initial_root.value();
        if (!skip.is_Undefined()) {
            if (!skip.is_Number() ||
                number::to_integer(skip.as_Number().value) != skip.as_Number().value)
                return iteration::close(context, temporary,
                                        context.type_error("expected an integer skip count"_str),
                                        span);
            limit = skip.as_Number().value;
            if (limit < 0 || (f64(limit).is_finite() && limit > 9007199254740991.0))
                return iteration::close(context, temporary,
                                        context.range_error("invalid skip count"_str), span);
        }
    } else if (function == NativeFunction::IteratorJoin) {
        if (callback.is_Undefined())
            separator = text(","_str);
        else {
            auto converted = rstd_try(coercion::to_string(context, callback, span));
            if (converted.abrupt())
                return iteration::close(context, temporary, rstd::move(converted), span);
            separator = converted.value()->as_String().value;
        }
    } else if (function == NativeFunction::IteratorTake ||
               function == NativeFunction::IteratorDrop) {
        auto number = rstd_try(coercion::to_number(context, callback, span));
        if (number.abrupt())
            return iteration::close(context, temporary, rstd::move(number), span);
        auto value = number.value()->as_Number().value;
        limit = number::to_integer(value);
        if (f64(value).is_nan() || limit < 0 ||
            (f64(limit).is_finite() && limit > 9007199254740991.0))
            return iteration::close(context, temporary,
                                    context.range_error("invalid iterator limit"_str), span);
    } else if (function != NativeFunction::IteratorToArray && !context.is_callable(callback))
        return iteration::close(context, temporary,
                                context.type_error("iterator callback is not callable"_str), span);
    auto acquired = rstd_try(iteration::direct(context, receiver, span));
    if (acquired.is_Abrupt())
        return Ok(rstd::move(acquired.as_Abrupt().completion));
    auto &record = acquired.as_Iterator().record;
    if (function == NativeFunction::IteratorIncludes || function == NativeFunction::IteratorJoin)
        return consume_values(context, function, record, callback, limit, separator, span);
    if (function >= NativeFunction::IteratorReduce)
        return consume(context, function, record, callback, args, span);
    auto kind = function == NativeFunction::IteratorMap       ? IteratorHelperKind::Map
                : function == NativeFunction::IteratorFilter  ? IteratorHelperKind::Filter
                : function == NativeFunction::IteratorTake    ? IteratorHelperKind::Take
                : function == NativeFunction::IteratorDrop    ? IteratorHelperKind::Drop
                : function == NativeFunction::IteratorChunks  ? IteratorHelperKind::Chunks
                : function == NativeFunction::IteratorWindows ? IteratorHelperKind::Windows
                                                              : IteratorHelperKind::FlatMap;
    IteratorHelperSnapshot state{
        kind,
        Some(iteration::store(record)),
        kind == IteratorHelperKind::Take || kind == IteratorHelperKind::Drop ? Value{} : callback,
        0,
        0,
        false,
        None(),
        false};
    state.allow_partial = partial;
    state.unlimited = limit >= 0x1p64;
    state.remaining = state.unlimited ? 0 : static_cast<rstd::uint64_t>(limit);
    return normal(heap.make_iterator_helper(rstd::move(state), intrinsics.iterator_helper_prototype)
                      .unwrap()
                      .value());
}
template <class Context> void initialize(Context &context) {
    auto i = context.intrinsics();
    method(context, i.iterator_constructor, NativeFunction::IteratorFrom, "from"_str, 1);
    method(context, i.iterator_constructor, NativeFunction::IteratorConcat, "concat"_str, 0);
    method(context, i.iterator_constructor, NativeFunction::IteratorZip, "zip"_str, 1);
    method(context, i.iterator_constructor, NativeFunction::IteratorZipKeyed, "zipKeyed"_str, 1);
    auto dispose =
        context.make_function(NativeFunction::IteratorDispose, "[Symbol.dispose]"_str, 0);
    (void)context.heap()
        .define_data_property(i.iterator_prototype, {JsSymbol::well_known(WellKnownSymbol::Dispose),
                                                     dispose.value(), true, false, true})
        .unwrap();
    method(context, i.iterator_wrapper_prototype, NativeFunction::IteratorWrapperNext, "next"_str,
           0);
    method(context, i.iterator_wrapper_prototype, NativeFunction::IteratorWrapperReturn,
           "return"_str, 0);
    method(context, i.iterator_helper_prototype, NativeFunction::IteratorHelperNext, "next"_str, 0);
    method(context, i.iterator_helper_prototype, NativeFunction::IteratorHelperReturn, "return"_str,
           0);
    (void)context.heap()
        .define_data_property(i.iterator_helper_prototype,
                              {JsSymbol::well_known(WellKnownSymbol::ToStringTag),
                               Value::String(text("Iterator Helper"_str)), false, false, true})
        .unwrap();
    struct Method {
        NativeFunction function;
        ref<str> name;
        unsigned length;
    };
    const Method methods[] = {{NativeFunction::IteratorMap, "map"_str, 1},
                              {NativeFunction::IteratorFilter, "filter"_str, 1},
                              {NativeFunction::IteratorTake, "take"_str, 1},
                              {NativeFunction::IteratorDrop, "drop"_str, 1},
                              {NativeFunction::IteratorFlatMap, "flatMap"_str, 1},
                              {NativeFunction::IteratorChunks, "chunks"_str, 1},
                              {NativeFunction::IteratorWindows, "windows"_str, 1},
                              {NativeFunction::IteratorIncludes, "includes"_str, 1},
                              {NativeFunction::IteratorJoin, "join"_str, 1},
                              {NativeFunction::IteratorReduce, "reduce"_str, 1},
                              {NativeFunction::IteratorToArray, "toArray"_str, 0},
                              {NativeFunction::IteratorForEach, "forEach"_str, 1},
                              {NativeFunction::IteratorSome, "some"_str, 1},
                              {NativeFunction::IteratorEvery, "every"_str, 1},
                              {NativeFunction::IteratorFind, "find"_str, 1}};
    for (const auto &entry : methods)
        method(context, i.iterator_prototype, entry.function, entry.name, entry.length);
}
} // namespace vecjs::builtins::iterator_helpers
export namespace vecjs::builtins::iterator {
inline auto handles(NativeFunction function) -> bool {
    return function >= NativeFunction::ArrayKeys && function <= NativeFunction::IteratorFind;
}
template <class Context> auto result(Context &context, Value value, bool done) -> Completion {
    return iteration::result(context.heap(), context.intrinsics().object_prototype,
                             rstd::move(value), done);
}
class ResumeGuard {
    Heap &heap_;
    ObjectId id_;
    Option<rstd::uint64_t> next_;

  public:
    ResumeGuard(Heap &heap, ObjectId id) : heap_(heap), id_(id) {}
    ~ResumeGuard() { heap_.finish_iterator(id_, next_).unwrap(); }
    void yield(rstd::uint64_t next) { next_ = Some(next); }
};
template <class Context>
auto invoke(Context &context, NativeFunction function, Value callee, Value receiver,
            slice<Value> args, Value new_target, Span span) -> Result<Completion, Diagnostic> {
    auto &heap = context.heap();
    auto intrinsics = context.intrinsics();
    if (iterator_helpers::handles(function))
        return iterator_helpers::invoke(context, function, receiver, args, span);
    if (function == NativeFunction::Iterator) {
        if (new_target.is_Undefined() || same_value(new_target, callee))
            return Ok(context.type_error("Iterator requires a derived constructor"_str));
        auto prototype = rstd_try(
            prototype_from_constructor(context, new_target, PrototypeIntrinsic::Iterator, span));
        if (prototype.abrupt())
            return Ok(rstd::move(prototype));
        return normal(
            heap.make_object(Some(ObjectId(prototype.value()->as_Object().id))).unwrap().value());
    }
    if (function == NativeFunction::IteratorConstructorGet)
        return normal(Value::Object(intrinsics.iterator_constructor));
    if (function == NativeFunction::IteratorTagGet)
        return normal(Value::String(text("Iterator"_str)));
    if (function == NativeFunction::IteratorConstructorSet ||
        function == NativeFunction::IteratorTagSet) {
        if (!receiver.is_Object() || receiver.as_Object().id == intrinsics.iterator_prototype)
            return Ok(context.type_error("cannot assign iterator prototype property"_str));
        PropertyKey key =
            function == NativeFunction::IteratorConstructorSet
                ? PropertyKey(text("constructor"_str))
                : PropertyKey(context.symbols().well_known(WellKnownSymbol::ToStringTag));
        auto queried = rstd_try(context.own_property(receiver, key, span));
        if (queried.is_Abrupt())
            return Ok(rstd::move(queried.as_Abrupt().value));
        const auto &own = queried.as_Property().value;
        auto written = own.is_none()
                           ? rstd_try(define(context, receiver.as_Object().id, key,
                                             {.value = Some(argument(args, 0)),
                                              .writable = Some(true),
                                              .enumerable = Some(true),
                                              .configurable = Some(true)},
                                             span))
                           : rstd_try(context.set(receiver, key, argument(args, 0), span));
        if (written.abrupt())
            return Ok(rstd::move(written));
        return normal(Value{});
    }
    if (function == NativeFunction::IteratorIdentity)
        return normal(receiver);
    if (function == NativeFunction::ArrayKeys || function == NativeFunction::ArrayValues ||
        function == NativeFunction::ArrayEntries) {
        auto object = rstd_try(context.to_object(receiver, span));
        if (object.abrupt())
            return Ok(rstd::move(object));
        auto kind = function == NativeFunction::ArrayKeys      ? NativeIteratorKind::ArrayKeys
                    : function == NativeFunction::ArrayEntries ? NativeIteratorKind::ArrayEntries
                                                               : NativeIteratorKind::ArrayValues;
        return normal(heap.make_iterator(kind, *object.value(), intrinsics.array_iterator_prototype)
                          .unwrap()
                          .value());
    }
    if (function == NativeFunction::StringIterator) {
        if (receiver.is_Null() || receiver.is_Undefined())
            return Ok(context.type_error("cannot iterate null or undefined"_str));
        auto value = rstd_try(coercion::to_string(context, receiver, span));
        if (value.abrupt())
            return Ok(rstd::move(value));
        return normal(heap.make_iterator(NativeIteratorKind::String, *value.value(),
                                         intrinsics.string_iterator_prototype)
                          .unwrap()
                          .value());
    }
    if (!receiver.is_Object())
        return Ok(context.type_error("incompatible iterator receiver"_str));
    auto id = receiver.as_Object().id;
    auto resumed = heap.resume_iterator(id, function == NativeFunction::StringIteratorNext);
    if (resumed.is_err())
        return Ok(context.type_error("incompatible or executing iterator"_str));
    auto snapshot = resumed.unwrap();
    if (snapshot.is_none())
        return Ok(result(context, Value{}, true));
    ResumeGuard guard(heap, id);
    if (snapshot->kind == NativeIteratorKind::String) {
        const auto &string = snapshot->source.as_String().value;
        if (snapshot->position >= string.length().to_primitive())
            return Ok(result(context, Value{}, true));
        auto position = usize(static_cast<rstd::size_t>(snapshot->position));
        auto next = position + usize(string.code_point_at(position) > 0xffff ? 2 : 1);
        auto value = string.substring(position, next);
        guard.yield(next.to_primitive());
        return Ok(result(context, Value::String(rstd::move(value)), false));
    }
    double count;
    if (snapshot->source.is_Object() &&
        heap.typed_array_snapshot(snapshot->source.as_Object().id).unwrap().is_some()) {
        auto bounds = heap.typed_array_bounds(snapshot->source.as_Object().id).unwrap().unwrap();
        if (bounds.out_of_bounds)
            return Ok(context.type_error("TypedArray is out of bounds"_str));
        count = double(bounds.length.to_primitive());
    } else {
        auto length = rstd_try(coercion::length_of_array_like(context, snapshot->source, span));
        if (length.abrupt())
            return Ok(rstd::move(length));
        count = length.value()->as_Number().value;
    }
    auto index = static_cast<double>(snapshot->position);
    if (index >= count)
        return Ok(result(context, Value{}, true));
    Value value = Value::Number(index);
    if (snapshot->kind != NativeIteratorKind::ArrayKeys) {
        auto element = rstd_try(context.get(snapshot->source, number::to_string(index), span));
        if (element.abrupt())
            return Ok(rstd::move(element));
        value = *element.value();
        if (snapshot->kind == NativeIteratorKind::ArrayEntries) {
            auto pair = heap.make_array(0, Some(intrinsics.array_prototype)).unwrap();
            (void)heap
                .define_data_property(pair.value().as_Object().id,
                                      {text("0"_str), Value::Number(index)})
                .unwrap();
            (void)heap.define_data_property(pair.value().as_Object().id, {text("1"_str), value})
                .unwrap();
            value = pair.value();
        }
    }
    guard.yield(snapshot->position + 1);
    return Ok(result(context, rstd::move(value), false));
}
template <class Context> void initialize(Context &context, ObjectId global) {
    iterator_helpers::initialize(context);
    auto &heap = context.heap();
    auto i = context.intrinsics();
    auto iterator_key = context.symbols().well_known(WellKnownSymbol::Iterator);
    auto tag_key = context.symbols().well_known(WellKnownSymbol::ToStringTag);
    data(heap, global, "Iterator"_str, Value::Object(i.iterator_constructor));
    (void)heap
        .define_data_property(
            i.iterator_constructor,
            {text("prototype"_str), Value::Object(i.iterator_prototype), false, false, false})
        .unwrap();
    auto constructor_get =
        context.make_function(NativeFunction::IteratorConstructorGet, "get constructor"_str, 0);
    auto constructor_set =
        context.make_function(NativeFunction::IteratorConstructorSet, "set constructor"_str, 1);
    auto tag_get =
        context.make_function(NativeFunction::IteratorTagGet, "get [Symbol.toStringTag]"_str, 0);
    auto tag_set =
        context.make_function(NativeFunction::IteratorTagSet, "set [Symbol.toStringTag]"_str, 1);
    (void)heap
        .define_accessor_property(i.iterator_prototype,
                                  {text("constructor"_str), constructor_get.value(),
                                   constructor_set.value(), false, true})
        .unwrap();
    (void)heap
        .define_accessor_property(i.iterator_prototype,
                                  {tag_key, tag_get.value(), tag_set.value(), false, true})
        .unwrap();
    method(context, i.array_prototype, NativeFunction::ArrayKeys, "keys"_str, 0);
    method(context, i.array_prototype, NativeFunction::ArrayEntries, "entries"_str, 0);
    data(heap, i.array_prototype, "values"_str, Value::Object(i.array_values));
    (void)heap
        .define_data_property(i.array_prototype,
                              {iterator_key, Value::Object(i.array_values), true, false, true})
        .unwrap();
    auto string_iterator =
        context.make_function(NativeFunction::StringIterator, "[Symbol.iterator]"_str, 0);
    (void)heap
        .define_data_property(i.string_prototype,
                              {iterator_key, string_iterator.value(), true, false, true})
        .unwrap();
    auto identity =
        context.make_function(NativeFunction::IteratorIdentity, "[Symbol.iterator]"_str, 0);
    (void)heap
        .define_data_property(i.iterator_prototype,
                              {iterator_key, identity.value(), true, false, true})
        .unwrap();
    method(context, i.array_iterator_prototype, NativeFunction::ArrayIteratorNext, "next"_str, 0);
    method(context, i.string_iterator_prototype, NativeFunction::StringIteratorNext, "next"_str, 0);
    (void)heap
        .define_data_property(
            i.array_iterator_prototype,
            {tag_key, Value::String(text("Array Iterator"_str)), false, false, true})
        .unwrap();
    (void)heap
        .define_data_property(
            i.string_iterator_prototype,
            {tag_key, Value::String(text("String Iterator"_str)), false, false, true})
        .unwrap();
}
} // namespace vecjs::builtins::iterator
