module;
#include <rstd/macro.hpp>

export module vecjs:builtins.array.iterator.joint;
import :builtins.common;
import :core.array.iterator.core;
import :core.value.number;
import rstd;
using namespace rstd::prelude;
using namespace rstd::literals;

export namespace vecjs::builtins::iterator_helpers::joint {
using ResultValue = Result<Completion, Diagnostic>;

template <class Context>
auto publish(Context &context, IteratorHelperSnapshot state) -> ResultValue {
    return normal(
        context.heap()
            .make_iterator_helper(rstd::move(state), context.intrinsics().iterator_helper_prototype)
            .unwrap()
            .value());
}

template <class Context>
auto concat(Context &context, slice<Value> args, Span span) -> ResultValue {
    Vec<IteratorSource> sources;
    Vec<Root> methods;
    for (const auto &item : args) {
        if (!item.is_Object())
            return Ok(context.type_error("expected iterable object"_str));
        auto method = rstd_try(iteration::method(
            context, item, JsSymbol::well_known(WellKnownSymbol::Iterator), span));
        if (method.abrupt())
            return Ok(rstd::move(method));
        if (method.value()->is_Undefined())
            return Ok(context.type_error("value is not iterable"_str));
        methods.push(context.heap().root(*method.value()).unwrap());
        sources.push(IteratorSource{item, *method.value()});
    }
    IteratorHelperSnapshot state{};
    state.kind = IteratorHelperKind::Concat;
    state.sources = Some(rstd::rc::make_rc<Vec<IteratorSource>>(rstd::move(sources)));
    return publish(context, rstd::move(state));
}

template <class Context, class Guard>
auto resume_concat(Context &context, IteratorHelperSnapshot &state, Guard &guard, bool returning,
                   Span span) -> ResultValue {
    auto &heap = context.heap();
    auto proto = context.intrinsics().object_prototype;
    Option<iteration::Record> current;
    if (state.outer)
        current = Some(iteration::retain(heap, *state.outer).unwrap());
    if (returning) {
        if (current) {
            auto closed = rstd_try(iteration::close(context, *current, Completion::normal(), span));
            if (closed.abrupt())
                return Ok(rstd::move(closed));
        }
        return Ok(iteration::result(heap, proto, Value{}, true));
    }
    const auto &sources = **state.sources;
    for (;;) {
        rstd_try(context.tick(span));
        if (!current) {
            if (usize(state.counter) == sources.len())
                return Ok(iteration::result(heap, proto, Value{}, true));
            const auto &source = sources[usize(state.counter++)];
            auto acquired =
                rstd_try(iteration::from_method(context, source.iterable, source.method, span));
            if (acquired.is_Abrupt())
                return Ok(rstd::move(acquired.as_Abrupt().completion));
            current = Some(rstd::move(acquired.as_Iterator().record));
        }
        auto next = rstd_try(iteration::step_value(context, *current, span));
        if (next.abrupt())
            return Ok(rstd::move(next));
        if (next.value().is_none()) {
            current = None();
            continue;
        }
        state.outer = Some(iteration::store(*current));
        guard.yield(rstd::move(state));
        return Ok(iteration::result(heap, proto, *next.value(), false));
    }
}

template <class Context>
auto close_all(Context &context, Vec<iteration::Record> &records, Completion result, Span span)
    -> ResultValue {
    for (auto i = records.len(); i > usize();) {
        i -= usize(1);
        if (!records[i].done)
            result = rstd_try(iteration::close(context, records[i], rstd::move(result), span));
    }
    return Ok(rstd::move(result));
}

template <class Context>
auto read_options(Context &context, Value options, ZipMode &mode, Span span) -> ResultValue {
    if (options.is_Undefined())
        return normal(Value{});
    if (!options.is_Object())
        return Ok(context.type_error("expected zip options"_str));
    auto read = rstd_try(context.get(options, text("mode"_str), span));
    if (read.abrupt())
        return Ok(rstd::move(read));
    if (!read.value()->is_Undefined()) {
        if (!read.value()->is_String())
            return Ok(context.type_error("expected zip mode"_str));
        const auto &value = read.value()->as_String().value;
        if (value == text("strict"_str))
            mode = ZipMode::Strict;
        else if (value == text("longest"_str))
            mode = ZipMode::Longest;
        else if (value != text("shortest"_str))
            return Ok(context.type_error("unknown zip mode"_str));
    }
    if (mode != ZipMode::Longest)
        return normal(Value{});
    auto pad = rstd_try(context.get(options, text("padding"_str), span));
    if (!pad.abrupt() && !pad.value()->is_Undefined() && !pad.value()->is_Object())
        return Ok(context.type_error("expected a padding object"_str));
    return Ok(rstd::move(pad));
}

template <class Context>
auto collect_inputs(Context &context, Value source, bool keyed, Vec<iteration::Record> &records,
                    Vec<ZipColumn> &columns, Span span) -> ResultValue {
    if (keyed) {
        auto keys = rstd_try(context.own_keys(source, span));
        if (keys.is_Abrupt())
            return Ok(rstd::move(keys.as_Abrupt().value));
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
            if (item.value()->is_Undefined())
                continue;
            auto input = rstd_try(iteration::flattenable(context, *item.value(), false, span));
            if (input.is_Abrupt())
                return Ok(rstd::move(input.as_Abrupt().completion));
            auto &record = input.as_Iterator().record;
            columns.push(ZipColumn{iteration::store(record), key.value(), {}});
            records.push(rstd::move(record));
        }
        return normal(Value{});
    }
    auto acquired = rstd_try(iteration::get(context, source, span));
    if (acquired.is_Abrupt())
        return Ok(rstd::move(acquired.as_Abrupt().completion));
    auto &outer = acquired.as_Iterator().record;
    for (;;) {
        rstd_try(context.tick(span));
        auto next = rstd_try(iteration::step_value(context, outer, span));
        if (next.abrupt())
            return Ok(rstd::move(next));
        if (next.value().is_none())
            return normal(Value{});
        auto input = rstd_try(iteration::flattenable(context, *next.value(), false, span));
        if (input.is_Abrupt()) {
            // Acquired inputs precede the enclosing iterator in the close order.
            auto failure = rstd_try(
                close_all(context, records, rstd::move(input.as_Abrupt().completion), span));
            records.clear();
            return iteration::close(context, outer, rstd::move(failure), span);
        }
        auto &record = input.as_Iterator().record;
        columns.push(ZipColumn{iteration::store(record), {}, {}});
        records.push(rstd::move(record));
    }
}

template <class Context>
auto read_padding(Context &context, Value padding, bool keyed, Vec<ZipColumn> &columns,
                  Vec<Root> &roots, Span span) -> ResultValue {
    Option<iteration::Record> iterator;
    if (!keyed) {
        auto acquired = rstd_try(iteration::get(context, padding, span));
        if (acquired.is_Abrupt())
            return Ok(rstd::move(acquired.as_Abrupt().completion));
        iterator = Some(rstd::move(acquired.as_Iterator().record));
    }
    for (auto &column : columns) {
        auto next = rstd_try(keyed ? context.get(padding, PropertyKey::from_value(column.key), span)
                                   : iteration::step_value(context, *iterator, span));
        if (next.abrupt())
            return Ok(rstd::move(next));
        if (next.value().is_none())
            break;
        column.padding = *next.value();
        roots.push(context.heap().root(column.padding).unwrap());
    }
    if (iterator && !iterator->done)
        return iteration::close(context, *iterator, Completion::normal(), span);
    return normal(Value{});
}

template <class Context>
auto zip(Context &context, slice<Value> args, bool keyed, Span span) -> ResultValue {
    auto &heap = context.heap();
    auto source = heap.root(argument(args, 0)).unwrap();
    if (!source.value().is_Object())
        return Ok(context.type_error("expected iterables object"_str));
    IteratorHelperSnapshot state{};
    state.kind = keyed ? IteratorHelperKind::ZipKeyed : IteratorHelperKind::Zip;
    auto options = rstd_try(read_options(context, argument(args, 1), state.mode, span));
    if (options.abrupt())
        return Ok(rstd::move(options));
    auto padding = heap.root(*options.value()).unwrap();
    Vec<iteration::Record> records;
    auto inputs =
        rstd_try(collect_inputs(context, source.value(), keyed, records, state.columns, span));
    if (inputs.abrupt())
        return close_all(context, records, rstd::move(inputs), span);
    Vec<Root> roots;
    if (!padding.value().is_Undefined()) {
        auto padded =
            rstd_try(read_padding(context, padding.value(), keyed, state.columns, roots, span));
        if (padded.abrupt())
            return close_all(context, records, rstd::move(padded), span);
    }
    return publish(context, rstd::move(state));
}

template <class Context, class Guard>
auto resume_zip(Context &context, IteratorHelperSnapshot &state, Guard &guard, bool returning,
                Span span) -> ResultValue {
    auto &heap = context.heap();
    auto proto = context.intrinsics().object_prototype;
    Vec<iteration::Record> records;
    for (const auto &column : state.columns)
        records.push(iteration::retain(heap, column.record).unwrap());
    auto finish = [&](Completion completion) -> ResultValue {
        auto closed = rstd_try(close_all(context, records, rstd::move(completion), span));
        if (closed.abrupt())
            return Ok(rstd::move(closed));
        return Ok(iteration::result(heap, proto, Value{}, true));
    };
    if (returning || records.is_empty())
        return finish(Completion::normal());
    bool keyed = state.kind == IteratorHelperKind::ZipKeyed;
    auto row = keyed ? heap.make_object(None()).unwrap()
                     : heap.make_array(0, Some(context.intrinsics().array_prototype)).unwrap();
    bool any = false;
    for (usize i{}; i < records.len(); ++i) {
        rstd_try(context.tick(span));
        auto &record = records[i];
        auto &column = state.columns[i];
        auto value = column.padding;
        if (!record.done) {
            auto next = rstd_try(iteration::step_value(context, record, span));
            if (next.abrupt())
                return finish(rstd::move(next));
            if (record.done) {
                column.record.done = true;
                if (state.mode == ZipMode::Shortest)
                    return finish(Completion::normal());
                if (state.mode == ZipMode::Strict) {
                    if (i == usize()) {
                        // Only check done. Reading value would be observable.
                        for (usize j(1); j < records.len(); ++j) {
                            auto probe = rstd_try(iteration::step(context, records[j], span));
                            if (probe.abrupt())
                                return finish(rstd::move(probe));
                            if (!records[j].done)
                                return finish(context.type_error("unequal iterator lengths"_str));
                        }
                        return finish(Completion::normal());
                    }
                    return finish(context.type_error("unequal iterator lengths"_str));
                }
            } else {
                value = *next.value();
                any = true;
            }
        }
        auto key = keyed ? PropertyKey::from_value(column.key)
                         : PropertyKey(number::to_string(i.to_primitive()));
        (void)heap.define_data_property(row.value().as_Object().id, {key, value}).unwrap();
    }
    if (!any)
        return finish(Completion::normal());
    guard.yield(rstd::move(state));
    return Ok(iteration::result(heap, proto, row.value(), false));
}
} // namespace vecjs::builtins::iterator_helpers::joint
