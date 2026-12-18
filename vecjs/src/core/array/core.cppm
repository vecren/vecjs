module;
#include <rstd/enum.hpp>
#include <rstd/macro.hpp>

export module vecjs:core.array.core;
export import :core.heap.core;
export import :execution.completion;
export import :parse.source;
import :execution.coercion;
import :core.value.number;
import rstd;
using namespace rstd::prelude;
using namespace rstd::literals;

export namespace vecjs::array_operations {
enum class SearchKind { Includes, IndexOf, LastIndexOf };
inline auto boundary(double relative, double length) -> double {
    if (relative < 0)
        return length + relative > 0 ? length + relative : 0;
    return relative < length ? relative : length;
}
template <class Context>
auto search_indexed(Context &context, Value object, double length, Value search_element,
                    Value from_index, bool from_present, SearchKind kind, Span span)
    -> Result<Completion, Diagnostic> {
    auto &heap = context.heap();
    auto source = heap.root(object).unwrap();
    auto wanted = heap.root(search_element).unwrap();
    auto from = heap.root(from_index).unwrap();
    bool includes = kind == SearchKind::Includes;
    bool descending = kind == SearchKind::LastIndexOf;
    auto absent = includes ? Value::Boolean(false) : Value::Number(-1);
    if (length == 0)
        return Ok(Completion::normal(absent));
    double index = descending ? length - 1 : 0;
    if (!descending || from_present) {
        auto converted = rstd_try(coercion::to_integer(context, from.value(), span));
        if (converted.abrupt())
            return Ok(rstd::move(converted));
        auto relative = converted.value()->as_Number().value;
        if (descending)
            index = relative >= 0 ? (relative < length ? relative : length - 1) : length + relative;
        else
            index = relative >= 0 ? relative : (length + relative > 0 ? length + relative : 0);
    }
    for (; index >= 0 && index < length; index += descending ? -1 : 1) {
        rstd_try(context.tick(span));
        auto key = number::to_string(index);
        if (!includes) {
            auto present = rstd_try(context.has(source.value(), key, span));
            if (present.abrupt())
                return Ok(rstd::move(present));
            if (!present.value()->as_Boolean().value)
                continue;
        }
        auto found = rstd_try(context.get(source.value(), key, span));
        if (found.abrupt())
            return Ok(rstd::move(found));
        if (includes ? same_value_zero(wanted.value(), *found.value())
                     : strict_equal(wanted.value(), *found.value()))
            return Ok(Completion::normal(includes ? Value::Boolean(true) : Value::Number(index)));
    }
    return Ok(Completion::normal(absent));
}
template <class Context>
auto find_via_predicate(Context &context, Value object, double length, Value predicate,
                        Value this_arg, bool descending, bool return_index, Span span)
    -> Result<Completion, Diagnostic> {
    auto &heap = context.heap();
    auto source = heap.root(object).unwrap();
    auto callback = heap.root(predicate).unwrap();
    auto receiver = heap.root(this_arg).unwrap();
    if (!context.is_callable(callback.value()))
        return Ok(context.type_error("array predicate is not callable"_str));
    for (double index = descending ? length - 1 : 0; index >= 0 && index < length;
         index += descending ? -1 : 1) {
        rstd_try(context.tick(span));
        auto value = rstd_try(context.get(source.value(), number::to_string(index), span));
        if (value.abrupt())
            return Ok(rstd::move(value));
        auto retained = heap.root(*value.value()).unwrap();
        Vec<Value> parameters;
        parameters.push(retained.value());
        parameters.push(Value::Number(index));
        parameters.push(source.value());
        auto called =
            rstd_try(context.call(callback.value(), receiver.value(), parameters.as_slice(), span));
        if (called.abrupt())
            return Ok(rstd::move(called));
        if (called.value()->to_boolean())
            return Ok(Completion::normal(return_index ? Value::Number(index) : retained.value()));
    }
    return Ok(Completion::normal(return_index ? Value::Number(-1) : Value{}));
}
template <class Context>
auto move_element(Context &context, Value object, double from, double to, Span span)
    -> Result<Completion, Diagnostic> {
    auto source = context.heap().root(object).unwrap();
    auto from_key = number::to_string(from), to_key = number::to_string(to);
    auto present = rstd_try(context.has(object, from_key, span));
    if (present.abrupt())
        return Ok(rstd::move(present));
    if (!present.value()->as_Boolean().value)
        return context.remove(object, to_key, span);
    auto value = rstd_try(context.get(object, from_key, span));
    if (value.abrupt())
        return Ok(rstd::move(value));
    auto retained = context.heap().root(*value.value()).unwrap();
    return context.set(object, to_key, retained.value(), span);
}
} // namespace vecjs::array_operations

export namespace vecjs::array_sort {
enum class Holes { Skip, ReadThrough };
enum class Comparison { Array, TypedArray };
class Sorted {
    RSTD_ENUM(Sorted, (Values, (Vec<Root> items;)), (Abrupt, (Completion completion;)))
};
template <class Context>
auto compare(Context &context, Value x, Value y, Value comparator, Comparison mode, Span span)
    -> Result<Completion, Diagnostic> {
    if (mode == Comparison::Array && (x.is_Undefined() || y.is_Undefined()))
        return Ok(
            Completion::normal(Value::Number(x.is_Undefined() ? (y.is_Undefined() ? 0 : 1) : -1)));
    if (!comparator.is_Undefined()) {
        auto left = context.heap().root(x).unwrap();
        auto right = context.heap().root(y).unwrap();
        auto function = context.heap().root(comparator).unwrap();
        Vec<Value> args;
        args.push(Value(x));
        args.push(Value(y));
        auto called = rstd_try(context.call(comparator, Value{}, args.as_slice(), span));
        if (called.abrupt())
            return Ok(rstd::move(called));
        auto converted = rstd_try(coercion::to_number(context, *called.value(), span));
        if (converted.abrupt())
            return Ok(rstd::move(converted));
        auto value = converted.value()->as_Number().value;
        return Ok(Completion::normal(Value::Number(value != value ? 0 : value)));
    }
    if (mode == Comparison::TypedArray) {
        if (x.is_BigInt()) {
            auto order = x.as_BigInt().value.compare(y.as_BigInt().value);
            return Ok(Completion::normal(Value::Number(order)));
        }
        auto a = x.as_Number().value;
        auto b = y.as_Number().value;
        if (a != a || b != b)
            return Ok(Completion::normal(Value::Number(a != a ? (b != b ? 0 : 1) : -1)));
        if (a < b)
            return Ok(Completion::normal(Value::Number(-1)));
        if (a > b)
            return Ok(Completion::normal(Value::Number(1)));
        if (a == 0 && b == 0 && f64(a).is_sign_negative() != f64(b).is_sign_negative())
            return Ok(Completion::normal(Value::Number(f64(a).is_sign_negative() ? -1 : 1)));
        return Ok(Completion::normal(Value::Number(0)));
    }
    auto left = context.heap().root(x).unwrap();
    auto right = context.heap().root(y).unwrap();
    auto a = rstd_try(coercion::to_string(context, x, span));
    if (a.abrupt())
        return Ok(rstd::move(a));
    auto b = rstd_try(coercion::to_string(context, y, span));
    if (b.abrupt())
        return Ok(rstd::move(b));
    const auto &as = a.value()->as_String().value;
    const auto &bs = b.value()->as_String().value;
    return Ok(Completion::normal(Value::Number(as < bs ? -1 : bs < as ? 1 : 0)));
}
template <class Context>
auto compare(Context &context, Value x, Value y, Value comparator, Span span)
    -> Result<Completion, Diagnostic> {
    return compare(context, x, y, comparator, Comparison::Array, span);
}
template <class Context>
auto indexed_properties(Context &context, Value object, double length, Value comparator,
                        Holes holes, Comparison mode, Span span) -> Result<Sorted, Diagnostic> {
    auto source = context.heap().root(object).unwrap();
    auto function = context.heap().root(comparator).unwrap();
    Vec<Root> items;
    for (double index = 0; index < length; ++index) {
        rstd_try(context.tick(span));
        if (mode == Comparison::TypedArray) {
            rstd_try(context.tick(span));
            auto value = context.heap()
                             .read_typed_array_element(object.as_Object().id, usize(index))
                             .unwrap();
            items.push(context.heap().root(value.unwrap()).unwrap());
            continue;
        }
        auto key = number::to_string(index);
        if (holes == Holes::Skip) {
            auto present = rstd_try(context.has(object, key, span));
            if (present.abrupt())
                return Ok(Sorted::Abrupt(rstd::move(present)));
            if (!present.value()->as_Boolean().value)
                continue;
        }
        auto read = rstd_try(context.get(object, key, span));
        if (read.abrupt())
            return Ok(Sorted::Abrupt(rstd::move(read)));
        items.push(context.heap().root(*read.value()).unwrap());
    }
    auto count = items.len().to_primitive();
    for (decltype(count) width = 1; width < count;
         width = (width > count / 2) ? count : width * 2) {
        auto merged = Vec<Root>::with_capacity(items.len());
        for (decltype(count) base = 0; base < count;) {
            auto middle = base + (width < count - base ? width : count - base);
            auto end = middle + (width < count - middle ? width : count - middle);
            auto left = base, right = middle;
            while (left < middle || right < end) {
                rstd_try(context.tick(span));
                bool take_left = right == end;
                if (left < middle && right < end) {
                    auto order =
                        rstd_try(compare(context, items[usize(left)].value(),
                                         items[usize(right)].value(), comparator, mode, span));
                    if (order.abrupt())
                        return Ok(Sorted::Abrupt(rstd::move(order)));
                    take_left = order.value()->as_Number().value <= 0;
                }
                auto index = take_left ? left++ : right++;
                merged.push(rstd::move(items[usize(index)]));
            }
            base = end;
        }
        items = rstd::move(merged);
    }
    return Ok(Sorted::Values(rstd::move(items)));
}
template <class Context>
auto indexed_properties(Context &context, Value object, double length, Value comparator,
                        Holes holes, Span span) -> Result<Sorted, Diagnostic> {
    return indexed_properties(context, object, length, comparator, holes, Comparison::Array, span);
}
} // namespace vecjs::array_sort
