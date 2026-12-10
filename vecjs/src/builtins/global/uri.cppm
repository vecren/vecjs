module;
#include <rstd/macro.hpp>
export module vecjs:builtins.global.uri;
import :builtins.common;
import :core.uri;
import rstd;
using namespace rstd::prelude;
using namespace rstd::literals;

export namespace vecjs::builtins::uri {
inline auto handles(NativeFunction function) -> bool {
    return function >= NativeFunction::EncodeURI && function <= NativeFunction::DecodeURIComponent;
}
inline auto convert(NativeFunction function, const JsString &input) {
    bool component = function == NativeFunction::EncodeURIComponent ||
                     function == NativeFunction::DecodeURIComponent;
    return function == NativeFunction::EncodeURI || function == NativeFunction::EncodeURIComponent
               ? vecjs::uri::encode(input, component)
               : vecjs::uri::decode(input, component);
}
template <class Context>
auto invoke(Context &context, NativeFunction function, slice<Value> args, Span span)
    -> Result<Completion, Diagnostic> {
    auto input = context.heap().root(argument(args, 0)).unwrap();
    auto converted = rstd_try(coercion::to_string(context, input.value(), span));
    if (converted.abrupt())
        return Ok(rstd::move(converted));
    auto result = convert(function, converted.value()->as_String().value);
    if (result.is_err())
        return Ok(context.uri_error("URI malformed"_str));
    return normal(Value::String(result.unwrap()));
}
template <class Context> void initialize(Context &context, ObjectId global) {
    method(context, global, NativeFunction::EncodeURI, "encodeURI"_str, 1);
    method(context, global, NativeFunction::EncodeURIComponent, "encodeURIComponent"_str, 1);
    method(context, global, NativeFunction::DecodeURI, "decodeURI"_str, 1);
    method(context, global, NativeFunction::DecodeURIComponent, "decodeURIComponent"_str, 1);
}
} // namespace vecjs::builtins::uri
