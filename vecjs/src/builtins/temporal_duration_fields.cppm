module;
#include <rstd/macro.hpp>
export module vecjs:builtins.temporal_duration_fields;
export import :builtins.temporal_options;
import :builtins.common;
import :core.temporal_calendar;
import rstd;
using namespace rstd::prelude;
using namespace rstd::literals;

export namespace vecjs::builtins::temporal::duration {
using namespace vecjs::temporal;
template <class Context>
auto read_field(Context &context, Value input, double &field, Span span)
    -> Result<Completion, Diagnostic> {
    auto n = rstd_try(coercion::to_number(context, input, span));
    if (n.abrupt())
        return Ok(rstd::move(n));
    auto number = f64(n.value()->as_Number().value);
    if (!number.is_finite() || number.trunc() != number)
        return Ok(context.range_error("duration field must be integral"_str));
    field = number == f64() ? 0 : number.to_primitive();
    return normal(Value{});
}

template <class Context>
auto convert(Context &context, Value input, Duration &out, bool partial, Span span)
    -> Result<Completion, Diagnostic> {
    if (!partial) {
        if (auto existing = context.heap().duration_value(input)) {
            out = *existing;
            return normal(Value{});
        }
        if (input.is_String()) {
            auto parsed = parse_duration(input.as_String().value);
            if (!parsed)
                return Ok(context.range_error("invalid ISO duration"_str));
            out = *parsed;
            return normal(Value{});
        }
    }
    if (!input.is_Object())
        return Ok(context.type_error("expected a duration object"_str));
    constexpr unsigned order[] = {3, 4, 8, 7, 5, 1, 9, 6, 2, 0};
    bool any = false;
    for (auto index : order) {
        auto value = rstd_try(context.get(input, text(duration_fields[index]), span));
        if (value.abrupt())
            return Ok(rstd::move(value));
        if (value.value()->is_Undefined())
            continue;
        auto field = rstd_try(read_field(context, *value.value(), out.fields[index], span));
        if (field.abrupt())
            return Ok(rstd::move(field));
        any = true;
    }
    if (!any)
        return Ok(context.type_error("missing duration fields"_str));
    if (!out.valid())
        return Ok(context.range_error("invalid duration"_str));
    return normal(Value{});
}

} // namespace vecjs::builtins::temporal::duration
