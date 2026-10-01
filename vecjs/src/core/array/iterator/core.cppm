module;
#include <rstd/enum.hpp>
#include <rstd/macro.hpp>

export module vecjs:core.array.iterator.core;
export import :core.heap.core;
export import :execution.completion;
export import :parse.source;
import rstd;
using namespace rstd::prelude;
using namespace rstd::literals;

export namespace vecjs::iteration {
inline auto result(Heap &heap, ObjectId prototype, Value value, bool done) -> Completion {
    auto retained = heap.root(value).unwrap();
    auto object = heap.make_object(Some(prototype)).unwrap();
    auto id = object.value().as_Object().id;
    (void)heap.define_data_property(id, {JsString::from_utf8("value"_str), rstd::move(value)})
        .unwrap();
    (void)heap.define_data_property(id, {JsString::from_utf8("done"_str), Value::Boolean(done)})
        .unwrap();
    return Completion::normal(object.value());
}
struct Record {
    Root iterator;
    Root next_method;
    bool done{};
};
inline auto retain(Heap &heap, const IteratorRecordData &data) -> Result<Record, HeapError> {
    rstd_try(heap.validate_iterator_record(data));
    auto iterator = rstd_try(heap.root(data.iterator));
    auto next = rstd_try(heap.root(data.next_method));
    return Ok(Record{rstd::move(iterator), rstd::move(next), data.done});
}
inline auto store(const Record &record) -> IteratorRecordData {
    return {record.iterator.value(), record.next_method.value(), record.done};
}
class Acquisition {
    RSTD_ENUM(Acquisition, (Iterator, (Record record;)), (Abrupt, (Completion completion;)))
};
template <class Context>
auto method(Context &context, Value object, PropertyKey key, Span span)
    -> Result<Completion, Diagnostic> {
    auto value = rstd_try(context.get(object, key, span));
    if (value.abrupt())
        return Ok(rstd::move(value));
    if (value.value()->is_Undefined() || value.value()->is_Null())
        return Ok(Completion::normal(Value{}));
    if (!context.is_callable(*value.value()))
        return Ok(context.type_error("iterator method is not callable"_str));
    return Ok(rstd::move(value));
}
template <class Context>
auto direct(Context &context, Value object, Span span) -> Result<Acquisition, Diagnostic> {
    if (!object.is_Object())
        return Ok(Acquisition::Abrupt(context.type_error("iterator is not an object"_str)));
    auto iterator = context.heap().root(object).unwrap();
    auto next = rstd_try(context.get(object, JsString::from_utf8("next"_str), span));
    if (next.abrupt())
        return Ok(Acquisition::Abrupt(rstd::move(next)));
    return Ok(Acquisition::Iterator(
        Record{rstd::move(iterator), context.heap().root(*next.value()).unwrap()}));
}
template <class Context>
auto from_method(Context &context, Value object, Value callable, Span span)
    -> Result<Acquisition, Diagnostic> {
    auto source_root = context.heap().root(object).unwrap();
    auto callable_root = context.heap().root(callable).unwrap();
    auto result = rstd_try(context.call(callable, object, {}, span));
    if (result.abrupt())
        return Ok(Acquisition::Abrupt(rstd::move(result)));
    return direct(context, *result.value(), span);
}
template <class Context>
auto get(Context &context, Value object, Span span) -> Result<Acquisition, Diagnostic> {
    auto callable =
        rstd_try(method(context, object, JsSymbol::well_known(WellKnownSymbol::Iterator), span));
    if (callable.abrupt())
        return Ok(Acquisition::Abrupt(rstd::move(callable)));
    if (callable.value()->is_Undefined())
        return Ok(Acquisition::Abrupt(context.type_error("value is not iterable"_str)));
    return from_method(context, object, *callable.value(), span);
}
template <class Context>
auto flattenable(Context &context, Value object, bool allow_string, Span span)
    -> Result<Acquisition, Diagnostic> {
    if (!object.is_Object() && !(allow_string && object.is_String()))
        return Ok(Acquisition::Abrupt(context.type_error("value is not an iterable object"_str)));
    auto root = context.heap().root(object).unwrap();
    auto callable =
        rstd_try(method(context, object, JsSymbol::well_known(WellKnownSymbol::Iterator), span));
    if (callable.abrupt())
        return Ok(Acquisition::Abrupt(rstd::move(callable)));
    if (callable.value()->is_Undefined())
        return direct(context, object, span);
    return from_method(context, object, *callable.value(), span);
}
template <class Context>
auto next(Context &context, Record &record, Span span, Option<Value> value = None())
    -> Result<Completion, Diagnostic> {
    Vec<Value> args;
    if (value.is_some())
        args.push(value.take().unwrap());
    auto result = rstd_try(
        context.call(record.next_method.value(), record.iterator.value(), args.as_slice(), span));
    if (result.abrupt()) {
        record.done = true;
        return Ok(rstd::move(result));
    }
    if (!result.value()->is_Object()) {
        record.done = true;
        return Ok(context.type_error("iterator result is not an object"_str));
    }
    return Ok(rstd::move(result));
}
template <class Context>
auto step(Context &context, Record &record, Span span) -> Result<Completion, Diagnostic> {
    auto result = rstd_try(next(context, record, span));
    if (result.abrupt())
        return Ok(rstd::move(result));
    auto root = context.heap().root(*result.value()).unwrap();
    auto done = rstd_try(context.get(root.value(), JsString::from_utf8("done"_str), span));
    if (done.abrupt()) {
        record.done = true;
        return Ok(rstd::move(done));
    }
    if (done.value()->to_boolean()) {
        record.done = true;
        return Ok(Completion::normal());
    }
    return Ok(rstd::move(result));
}
template <class Context>
auto step_value(Context &context, Record &record, Span span) -> Result<Completion, Diagnostic> {
    auto result = rstd_try(step(context, record, span));
    if (result.abrupt() || result.value().is_none())
        return Ok(rstd::move(result));
    auto root = context.heap().root(*result.value()).unwrap();
    auto value = rstd_try(context.get(root.value(), JsString::from_utf8("value"_str), span));
    if (value.abrupt())
        record.done = true;
    return Ok(rstd::move(value));
}
template <class Context>
auto close(Context &context, Record &record, Completion completion, Span span)
    -> Result<Completion, Diagnostic> {
    auto saved =
        context.heap().root(completion.value().is_some() ? *completion.value() : Value{}).unwrap();
    auto result =
        rstd_try(method(context, record.iterator.value(), JsString::from_utf8("return"_str), span));
    if (!result.abrupt()) {
        if (result.value()->is_Undefined())
            return Ok(rstd::move(completion));
        auto callable = context.heap().root(*result.value()).unwrap();
        result = rstd_try(context.call(callable.value(), record.iterator.value(), {}, span));
    }
    if (completion.kind() == CompletionKind::Throw)
        return Ok(rstd::move(completion));
    if (result.abrupt())
        return Ok(rstd::move(result));
    if (!result.value()->is_Object())
        return Ok(context.type_error("iterator return result is not an object"_str));
    return Ok(rstd::move(completion));
}
template <class Context, class Adder>
auto add_entries_from_iterable(Context &context, Value target, Value iterable, Adder &&adder,
                               Span span) -> Result<Completion, Diagnostic> {
    auto &heap = context.heap();
    auto retained_target = heap.root(target).unwrap();
    auto retained_source = heap.root(iterable).unwrap();
    auto acquired = rstd_try(get(context, iterable, span));
    if (acquired.is_Abrupt())
        return Ok(rstd::move(acquired.as_Abrupt().completion));
    auto record = rstd::move(acquired.as_Iterator().record);
    for (;;) {
        rstd_try(context.tick(span));
        auto item = rstd_try(step_value(context, record, span));
        if (item.abrupt())
            return Ok(rstd::move(item));
        if (item.value().is_none())
            return Ok(Completion::normal(target));
        if (!item.value()->is_Object())
            return close(context, record, context.type_error("iterator entry is not an object"_str),
                         span);
        auto entry = heap.root(*item.value()).unwrap();
        auto key = rstd_try(context.get(entry.value(), JsString::from_utf8("0"_str), span));
        if (key.abrupt())
            return close(context, record, rstd::move(key), span);
        auto retained_key = heap.root(*key.value()).unwrap();
        auto value = rstd_try(context.get(entry.value(), JsString::from_utf8("1"_str), span));
        if (value.abrupt())
            return close(context, record, rstd::move(value), span);
        auto retained_value = heap.root(*value.value()).unwrap();
        auto added = rstd_try(adder(target, retained_key.value(), retained_value.value()));
        if (added.abrupt())
            return close(context, record, rstd::move(added), span);
    }
}
template <class Context>
auto delegate(Context &context, Record &record, Completion received, Span span)
    -> Result<IteratorDelegationResult, Diagnostic> {
    auto retained = context.heap().root(*received.value()).unwrap();
    Value callable = record.next_method.value();
    if (received.abrupt()) {
        auto method_value = rstd_try(
            method(context, record.iterator.value(),
                   JsString::from_utf8(received.kind() == CompletionKind::Throw ? "throw"_str
                                                                                : "return"_str),
                   span));
        if (method_value.abrupt())
            return Ok(IteratorDelegationResult::Complete(rstd::move(method_value)));
        callable = *method_value.value();
        if (callable.is_Undefined()) {
            if (received.kind() == CompletionKind::Return)
                return Ok(IteratorDelegationResult::Complete(rstd::move(received)));
            auto closed = rstd_try(close(context, record, Completion::normal(), span));
            if (closed.abrupt())
                return Ok(IteratorDelegationResult::Complete(rstd::move(closed)));
            return Ok(IteratorDelegationResult::Complete(
                context.type_error("delegated iterator has no throw method"_str)));
        }
    }
    auto callable_root = context.heap().root(callable).unwrap();
    Vec<Value> arguments;
    arguments.push(Value(*received.value()));
    auto inner =
        rstd_try(context.call(callable, record.iterator.value(), arguments.as_slice(), span));
    if (inner.abrupt())
        return Ok(IteratorDelegationResult::Complete(rstd::move(inner)));
    if (!inner.value()->is_Object())
        return Ok(IteratorDelegationResult::Complete(
            context.type_error("iterator result is not an object"_str)));
    auto result_root = context.heap().root(*inner.value()).unwrap();
    auto done = rstd_try(context.get(result_root.value(), JsString::from_utf8("done"_str), span));
    if (done.abrupt())
        return Ok(IteratorDelegationResult::Complete(rstd::move(done)));
    if (!done.value()->to_boolean())
        return Ok(IteratorDelegationResult::Yield(result_root.value()));
    auto value = rstd_try(context.get(result_root.value(), JsString::from_utf8("value"_str), span));
    if (!value.abrupt() && received.kind() == CompletionKind::Return)
        value = Completion::return_(*value.value());
    return Ok(IteratorDelegationResult::Complete(rstd::move(value)));
}
} // namespace vecjs::iteration
