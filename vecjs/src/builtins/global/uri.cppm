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
    return function >= NativeFunction::EncodeURI && function <= NativeFunction::Unescape;
}
inline auto convert(NativeFunction function, const JsString &input) {
    bool component = function == NativeFunction::EncodeURIComponent ||
                     function == NativeFunction::DecodeURIComponent;
    return function == NativeFunction::EncodeURI || function == NativeFunction::EncodeURIComponent
               ? vecjs::uri::encode(input, component)
               : vecjs::uri::decode(input, component);
}
inline auto convert_into(Value &destination, NativeFunction function, const JsString &input)
    -> bool {
    if (function == NativeFunction::Unescape) {
        destination.replace_String(vecjs::uri::unescape(input));
        return true;
    }
    if (function == NativeFunction::Escape) {
        destination.replace_String(vecjs::uri::escape(input));
        return true;
    }
    auto converted = convert(function, input);
    if (converted.is_err())
        return false;
    destination.replace_String(rstd::move(converted).unwrap());
    return true;
}
template <class Context> auto malformed(Context &context) {
    return context.uri_error("URI malformed"_str);
}
template <class Context>
auto invoke(Context &context, NativeFunction function, slice<Value> args, Span span)
    -> Result<Completion, Diagnostic> {
    auto input = context.heap().root(argument(args, 0)).unwrap();
    auto converted = rstd_try(coercion::to_string(context, input.value(), span));
    if (converted.abrupt())
        return Ok(rstd::move(converted));
    Value result;
    if (!convert_into(result, function, converted.value()->as_String().value))
        return Ok(malformed(context));
    return normal(rstd::move(result));
}
template <class Context> void initialize(Context &context, ObjectId global) {
    method(context, global, NativeFunction::Escape, "escape"_str, 1);
    method(context, global, NativeFunction::Unescape, "unescape"_str, 1);
    method(context, global, NativeFunction::EncodeURI, "encodeURI"_str, 1);
    method(context, global, NativeFunction::EncodeURIComponent, "encodeURIComponent"_str, 1);
    method(context, global, NativeFunction::DecodeURI, "decodeURI"_str, 1);
    method(context, global, NativeFunction::DecodeURIComponent, "decodeURIComponent"_str, 1);
}
} // namespace vecjs::builtins::uri
