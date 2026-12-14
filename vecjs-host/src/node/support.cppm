module;
#include <rstd/macro.hpp>
export module vecjs.host:node.support;
export import vecjs;
import lihttpto;
import licrypto;
import :modules.loader;
using namespace rstd::prelude;
using namespace rstd::literals;

namespace vecjs::host {
static auto failure(ref<str> message) -> Diagnostic {
    return {DiagnosticKind::HostError, {}, message};
}
static auto text(Value value) -> Result<String, Diagnostic> {
    if (!value.is_String() || !value.as_String().value.is_well_formed())
        return Err(failure("argument must be a well-formed string"_str));
    return Ok(value.as_String().value.to_utf8_lossy());
}
export auto install_node_support(Runtime &runtime, FileModuleLoader &loader)
    -> Result<ModuleId, Diagnostic> {
    Vec<HostModuleExport> exports;
    auto add = [&](ref<str> name, auto callback) {
        auto function = runtime.make_host_function(name, 0, rstd::move(callback)).unwrap();
        exports.push(HostModuleExport{JsString::from_utf8(name), rstd::move(function)});
    };
    add("encodeUTF8"_str,
        [](HostContext context, Value, slice<Value> args,
           slice<Value>) -> Result<Completion, Diagnostic> {
            if (args.len() != usize(1) || !args[usize()].is_String())
                return Ok(context->type_error("UTF-8 input must be a string"_str));
            auto bytes = args[usize()].as_String().value.to_utf8_lossy();
            if (bytes.len() > usize(8 * 1024 * 1024))
                return Err(Diagnostic{
                    DiagnosticKind::ResourceLimit, {}, "UTF-8 input limit exceeded"_str});
            return context->make_bytes(bytes.as_str().as_bytes());
        });
    add("decodeUTF8"_str,
        [](HostContext context, Value, slice<Value> args,
           slice<Value>) -> Result<Completion, Diagnostic> {
            if (args.len() != usize(1))
                return Ok(context->type_error("invalid UTF-8 input"_str));
            auto bytes = rstd_try(context->copy_bytes(args[usize()], usize(8 * 1024 * 1024)));
            if (bytes.is_none())
                return Ok(context->type_error("UTF-8 input must be bytes"_str));
            return Ok(
                Completion::normal(Value::String(JsString::from_utf8_lossy(bytes->as_slice()))));
        });
    add("parseUrl"_str,
        [](HostContext context, Value, slice<Value> args,
           slice<Value>) -> Result<Completion, Diagnostic> {
            if (args.len() < usize(1) || args.len() > usize(2))
                return Ok(context->type_error("invalid URL arguments"_str));
            auto input = rstd_try(text(args[usize()]));
            Result<lihttpto::Url, lihttpto::UrlError> parsed = lihttpto::Url::parse(input.as_str());
            if (args.len() == usize(2) && !args[usize(1)].is_Undefined()) {
                auto base = rstd_try(text(args[usize(1)]));
                auto parent = lihttpto::Url::parse(base.as_str());
                if (parent.is_err())
                    return Ok(context->type_error("invalid URL base"_str));
                parsed = lihttpto::Url::parse(input.as_str(), *parent);
            }
            if (parsed.is_err())
                return Ok(context->type_error("invalid URL"_str));
            auto url = parsed.unwrap();
            auto record = rstd_try(context->make_object());
            auto field = [&](ref<str> key, ref<str> value) -> Result<empty, Diagnostic> {
                auto defined = rstd_try(context->define(
                    *record.value(), JsString::from_utf8(key),
                    PropertyDescriptor{.value = Some(Value::String(JsString::from_utf8(value))),
                                       .writable = Some(false),
                                       .enumerable = Some(true),
                                       .configurable = Some(false)}));
                if (defined.abrupt())
                    return Err(failure("URL result allocation failed"_str));
                return Ok(empty{});
            };
            rstd_try(field("href"_str, url.as_ref()));
            auto scheme = String::make(url.scheme().unwrap_or(""_str));
            scheme.push_str(":"_str);
            rstd_try(field("protocol"_str, scheme.as_str()));
            rstd_try(field("hostname"_str, url.host().unwrap_or(""_str)));
            rstd_try(field("port"_str, url.port().unwrap_or(""_str)));
            rstd_try(field("username"_str, url.username()));
            rstd_try(field("password"_str, url.password()));
            rstd_try(field("pathname"_str, url.path()));
            auto query = String::make();
            if (url.query().is_some()) {
                query.push_str("?"_str);
                query.push_str(*url.query());
            }
            rstd_try(field("search"_str, query.as_str()));
            auto fragment = String::make();
            if (url.fragment().is_some()) {
                fragment.push_str("#"_str);
                fragment.push_str(*url.fragment());
            }
            rstd_try(field("hash"_str, fragment.as_str()));
            auto origin = url.origin();
            if (origin.is_err())
                return Ok(context->type_error("invalid URL origin"_str));
            auto serialized = origin->serialize();
            rstd_try(field("origin"_str, serialized.as_str()));
            return Ok(rstd::move(record));
        });
    add("digestMd5"_str,
        [](HostContext context, Value, slice<Value> args,
           slice<Value>) -> Result<Completion, Diagnostic> {
            if (args.len() != usize(1))
                return Ok(context->type_error("invalid digest input"_str));
            auto bytes = rstd_try(context->copy_bytes(args[usize()], usize(8 * 1024 * 1024)));
            if (bytes.is_none())
                return Ok(context->type_error("digest input must be bytes"_str));
            auto result = licrypto::md5_hex(bytes->as_slice());
            if (result.is_err())
                return Err(failure("MD5 digest failed"_str));
            return Ok(Completion::normal(Value::String(JsString::from_utf8(result->as_str()))));
        });
    add("digestSha256"_str,
        [](HostContext context, Value, slice<Value> args,
           slice<Value>) -> Result<Completion, Diagnostic> {
            if (args.len() != usize(1))
                return Ok(context->type_error("invalid digest input"_str));
            auto bytes = rstd_try(context->copy_bytes(args[usize()], usize(8 * 1024 * 1024)));
            if (bytes.is_none())
                return Ok(context->type_error("digest input must be bytes"_str));
            auto digest = licrypto::sha256_digest(bytes->as_slice());
            if (digest.is_err())
                return Err(failure("SHA-256 digest failed"_str));
            return context->make_bytes(digest->as_bytes());
        });
    add("randomBytes"_str,
        [](HostContext context, Value, slice<Value> args,
           slice<Value>) -> Result<Completion, Diagnostic> {
            if (args.len() != usize(1) || !args[usize()].is_Number())
                return Ok(context->type_error("invalid random byte count"_str));
            auto count = args[usize()].as_Number().value;
            if (!f64(count).is_finite() || count < 0 || count > 65536 ||
                f64(count).trunc().to_primitive() != count)
                return Ok(context->type_error("invalid random byte count"_str));
            Vec<u8> bytes;
            bytes.resize(usize(static_cast<rstd::size_t>(count)), u8());
            if (rstd::random::fill_secure(bytes.as_mut_slice().as_mut_ref()).is_err())
                return Err(failure("secure random source unavailable"_str));
            return context->make_bytes(bytes.as_slice());
        });
    add("parseForm"_str,
        [](HostContext context, Value, slice<Value> args,
           slice<Value>) -> Result<Completion, Diagnostic> {
            if (args.len() != usize(1))
                return Ok(context->type_error("invalid query input"_str));
            auto input = rstd_try(text(args[usize()]));
            if (input.len() > usize(64 * 1024))
                return Err(failure("query input limit exceeded"_str));
            auto parsed = lihttpto::QueryParams::parse_form(input.as_str());
            if (parsed.is_err())
                return Ok(context->type_error("invalid query encoding"_str));
            auto record = rstd_try(context->make_object());
            rstd::size_t index{};
            auto iterator = parsed->iter();
            while (auto pair = iterator.next()) {
                for (auto value : array<ref<str>, 2>{(*pair)->name(), (*pair)->value()}) {
                    auto defined = rstd_try(context->define(
                        *record.value(), JsString::from_utf8(rstd::format("{}", index++).as_str()),
                        PropertyDescriptor{.value = Some(Value::String(JsString::from_utf8(value))),
                                           .writable = Some(false),
                                           .enumerable = Some(true),
                                           .configurable = Some(false)}));
                    if (defined.abrupt())
                        return Ok(rstd::move(defined));
                }
            }
            auto length = rstd_try(
                context->define(*record.value(), JsString::from_utf8("length"_str),
                                PropertyDescriptor{.value = Some(Value::Number(double(index))),
                                                   .writable = Some(false)}));
            if (length.abrupt())
                return Ok(rstd::move(length));
            return Ok(rstd::move(record));
        });
    add("encodeForm"_str,
        [](HostContext context, Value, slice<Value> args,
           slice<Value>) -> Result<Completion, Diagnostic> {
            if (args.len() != usize(1))
                return Ok(context->type_error("invalid query fields"_str));
            auto length = rstd_try(context->get(args[usize()], JsString::from_utf8("length"_str)));
            if (length.abrupt())
                return Ok(rstd::move(length));
            if (!length.value()->is_Number())
                return Ok(context->type_error("query fields must be an array"_str));
            auto count = length.value()->as_Number().value;
            if (!f64(count).is_finite() || count < 0 || count > 512 ||
                f64(count).trunc().to_primitive() != count)
                return Ok(context->type_error("query field limit exceeded"_str));
            lihttpto::QueryParams params;
            for (rstd::size_t i{}; i < static_cast<rstd::size_t>(count); i += 2) {
                if (i + 1 >= static_cast<rstd::size_t>(count))
                    return Ok(context->type_error("invalid query pair"_str));
                auto key = rstd_try(context->get(
                    args[usize()], JsString::from_utf8(rstd::format("{}", i).as_str())));
                if (key.abrupt())
                    return Ok(rstd::move(key));
                auto value = rstd_try(context->get(
                    args[usize()], JsString::from_utf8(rstd::format("{}", i + 1).as_str())));
                if (value.abrupt())
                    return Ok(rstd::move(value));
                auto name = rstd_try(text(*key.value()));
                auto field = rstd_try(text(*value.value()));
                if (name.len() > usize(8192) || field.len() > usize(8192))
                    return Err(failure("query field limit exceeded"_str));
                params.add(name.as_str(), field.as_str());
            }
            auto output = params.encode_form();
            if (output.len() > usize(256 * 1024))
                return Err(failure("query output limit exceeded"_str));
            return Ok(Completion::normal(Value::String(JsString::from_utf8(output.as_str()))));
        });
    return loader.register_builtin(JsString::from_utf8("host:node"_str), rstd::move(exports));
}
} // namespace vecjs::host
