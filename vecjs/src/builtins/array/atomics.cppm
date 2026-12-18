module;
#include <rstd/macro.hpp>

export module vecjs:builtins.array.atomics;
import :builtins.common;
import rstd;
using rstd::time::Duration;
using namespace rstd::prelude;
using namespace rstd::literals;

export namespace vecjs::builtins::atomics {
inline auto handles(NativeFunction function) -> bool {
    return function >= NativeFunction::AtomicsLoad && function <= NativeFunction::AtomicsNotify;
}
inline auto operation(NativeFunction function) -> AtomicOperation {
    switch (function) {
    case NativeFunction::AtomicsLoad:
        return AtomicOperation::Load;
    case NativeFunction::AtomicsStore:
        return AtomicOperation::Store;
    case NativeFunction::AtomicsExchange:
        return AtomicOperation::Exchange;
    case NativeFunction::AtomicsCompareExchange:
        return AtomicOperation::CompareExchange;
    case NativeFunction::AtomicsAdd:
        return AtomicOperation::Add;
    case NativeFunction::AtomicsSub:
        return AtomicOperation::Subtract;
    case NativeFunction::AtomicsAnd:
        return AtomicOperation::And;
    case NativeFunction::AtomicsOr:
        return AtomicOperation::Or;
    case NativeFunction::AtomicsXor:
        return AtomicOperation::Xor;
    default:
        rstd::panic("invalid Atomics operation");
    }
}
template <class Context>
auto invoke(Context &context, NativeFunction function, slice<Value> args, Span span)
    -> Result<Completion, Diagnostic> {
    if (function == NativeFunction::AtomicsPause) {
        auto count = argument(args, 0);
        if (!count.is_Undefined() &&
            (!count.is_Number() || !f64(count.as_Number().value).is_finite() ||
             f64(count.as_Number().value).trunc().to_primitive() != count.as_Number().value))
            return Ok(context.type_error("Atomics.pause expects an integer"_str));
        rstd::hint::spin_loop();
        return normal(Value{});
    }
    if (function == NativeFunction::AtomicsIsLockFree) {
        auto size = rstd_try(coercion::to_integer(context, argument(args, 0), span));
        if (size.abrupt())
            return Ok(rstd::move(size));
        return normal(Value::Boolean(size.value()->as_Number().value == 4));
    }
    auto &heap = context.heap();
    auto array = heap.root(argument(args, 0)).unwrap();
    if (!array.value().is_Object())
        return Ok(context.type_error("Atomics requires an integer TypedArray"_str));
    auto id = array.value().as_Object().id;
    auto bounds = heap.typed_array_bounds(id).unwrap();
    bool waiting =
        function == NativeFunction::AtomicsWait || function == NativeFunction::AtomicsWaitAsync;
    bool waitable = waiting || function == NativeFunction::AtomicsNotify;
    if (bounds.is_none() || bounds->out_of_bounds ||
        (waitable ? bounds->type != binary_numeric::ElementType::Int32 &&
                        bounds->type != binary_numeric::ElementType::BigInt64
                  : !binary_numeric::unclamped_integer(bounds->type)))
        return Ok(context.type_error("Atomics requires an in-bounds integer TypedArray"_str));
    if (!waitable && function != NativeFunction::AtomicsLoad && heap.is_immutable(bounds->buffer))
        return Ok(context.type_error("immutable Atomics buffer"_str));
    if (waiting && heap.shared_array_buffer_snapshot(bounds->buffer).unwrap().is_none())
        return Ok(context.type_error("Atomics.wait requires a SharedArrayBuffer"_str));
    auto index = rstd_try(coercion::to_index(context, argument(args, 1), span));
    if (index.abrupt())
        return Ok(rstd::move(index));
    auto requested = usize(index.value()->as_Number().value);
    if (requested >= bounds->length)
        return Ok(context.range_error("Atomics index out of range"_str));
    auto type = bounds->type;
    auto width = binary_numeric::size(type);
    auto offset = bounds->byte_offset + requested * usize(width);
    auto buffer = bounds->buffer;
    if (function == NativeFunction::AtomicsNotify) {
        usize count = usize::MAX;
        if (!argument(args, 2).is_Undefined()) {
            auto value = rstd_try(coercion::to_integer(context, argument(args, 2), span));
            if (value.abrupt())
                return Ok(rstd::move(value));
            auto number = value.value()->as_Number().value;
            count = number <= 0                                   ? usize()
                    : number >= double(usize::MAX.to_primitive()) ? usize::MAX
                                                                  : usize(number);
        }
        return context.notify_atomic_waiters(buffer, offset, count, span);
    }
    if (waiting) {
        auto value = rstd_try(binary_numeric::bigint(type)
                                  ? coercion::to_bigint(context, argument(args, 2), span)
                                  : coercion::to_number(context, argument(args, 2), span));
        if (value.abrupt())
            return Ok(rstd::move(value));
        auto expected = binary_numeric::encode(type, *value.value());
        auto timeout_value = rstd_try(coercion::to_number(context, argument(args, 3), span));
        if (timeout_value.abrupt())
            return Ok(rstd::move(timeout_value));
        auto duration = timeout_value.value()->as_Number().value;
        Option<Duration> timeout;
        if (!f64(duration).is_nan() && duration != f64::INFINITY_.to_primitive()) {
            auto converted = Duration::from_secs_f64(duration > 0 ? duration / 1000 : 0);
            if (duration > 0 && converted.is_zero())
                converted = Duration::from_nanos(u64(1));
            timeout = Some(converted);
        }
        if (function == NativeFunction::AtomicsWaitAsync)
            return context.atomic_wait_async(buffer, offset, width, expected, timeout, span);
        if (!context.agent_can_suspend())
            return Ok(context.type_error("Agent cannot suspend"_str));
        auto handle = heap.prepare_atomic_wait(buffer, offset, width, expected, timeout).unwrap();
        rstd_assert(handle.is_some());
        auto status = rstd_try(context.wait_atomic(*handle, span));
        return normal(Value::String(text(status == AtomicWaitStatus::NotEqual   ? "not-equal"_str
                                         : status == AtomicWaitStatus::TimedOut ? "timed-out"_str
                                                                                : "ok"_str)));
    }
    Value converted;
    rstd::uint64_t operand = 0;
    rstd::uint64_t expected = 0;
    auto convert = [&](Value value) -> Result<Completion, Diagnostic> {
        return binary_numeric::bigint(type) ? coercion::to_bigint(context, value, span)
                                            : coercion::to_integer(context, value, span);
    };
    if (function != NativeFunction::AtomicsLoad) {
        auto value = rstd_try(convert(argument(args, 2)));
        if (value.abrupt())
            return Ok(rstd::move(value));
        converted = *value.value();
        operand = binary_numeric::encode(type, converted);
        if (function == NativeFunction::AtomicsCompareExchange) {
            expected = operand;
            auto replacement = rstd_try(convert(argument(args, 3)));
            if (replacement.abrupt())
                return Ok(rstd::move(replacement));
            operand = binary_numeric::encode(type, *replacement.value());
        }
    }
    bounds = heap.typed_array_bounds(id).unwrap();
    if (bounds->out_of_bounds)
        return Ok(context.type_error("Atomics TypedArray is out of bounds"_str));
    auto source = heap.buffer_snapshot(buffer).unwrap().unwrap();
    if (offset >= source.byte_length)
        return Ok(context.range_error("Atomics index out of range"_str));
    auto old =
        heap.atomic_buffer_access(buffer, offset, width, operation(function), operand, expected)
            .unwrap();
    if (old.is_none())
        return Ok(context.range_error("Atomics index out of range"_str));
    return normal(function == NativeFunction::AtomicsStore ? converted
                                                           : binary_numeric::decode(type, *old));
}
template <class Context> void initialize(Context &context, ObjectId global) {
    auto object = context.heap().make_object(Some(context.intrinsics().object_prototype)).unwrap();
    auto id = object.value().as_Object().id;
    data(context.heap(), global, "Atomics"_str, object.value());
    method(context, id, NativeFunction::AtomicsLoad, "load"_str, 2);
    method(context, id, NativeFunction::AtomicsStore, "store"_str, 3);
    method(context, id, NativeFunction::AtomicsExchange, "exchange"_str, 3);
    method(context, id, NativeFunction::AtomicsCompareExchange, "compareExchange"_str, 4);
    method(context, id, NativeFunction::AtomicsAdd, "add"_str, 3);
    method(context, id, NativeFunction::AtomicsSub, "sub"_str, 3);
    method(context, id, NativeFunction::AtomicsAnd, "and"_str, 3);
    method(context, id, NativeFunction::AtomicsOr, "or"_str, 3);
    method(context, id, NativeFunction::AtomicsXor, "xor"_str, 3);
    method(context, id, NativeFunction::AtomicsPause, "pause"_str, 0);
    method(context, id, NativeFunction::AtomicsIsLockFree, "isLockFree"_str, 1);
    method(context, id, NativeFunction::AtomicsWait, "wait"_str, 4);
    method(context, id, NativeFunction::AtomicsWaitAsync, "waitAsync"_str, 4);
    method(context, id, NativeFunction::AtomicsNotify, "notify"_str, 3);
    (void)context.heap()
        .define_data_property(id, {context.symbols().well_known(WellKnownSymbol::ToStringTag),
                                   Value::String(text("Atomics"_str)), false, false, true})
        .unwrap();
}
} // namespace vecjs::builtins::atomics
