module;
#include <rstd/macro.hpp>

export module vecjs.host:http;
export import vecjs;
export import ncrequest;
import :modules.loader;
import :io;
import :node.support;
import :http_cookies;

using namespace rstd::prelude;
using namespace rstd::literals;
using rstd::bytes::Bytes;
using rstd::sync::Arc;
using rstd::sync::Mutex;
using rstd::sync::atomic::Atomic;

export namespace vecjs::host {

struct HttpPolicy {
    Vec<String> origins;
    Vec<String> media_host_suffixes;
    String cache_partition;
    usize requests{32};
    usize upload_bytes{256 * 1024};
};

class HttpClientHost {
    struct Io {
        Arc<ncrequest::RequestControl> control = Arc<ncrequest::RequestControl>::make();
        Mutex<Option<ncrequest::ResponseBody>> body{None<ncrequest::ResponseBody>()};
        Option<Arc<ncrequest::Response>> response;
        Atomic<bool> reading{false};
    };
    struct Message {
        HostTaskId task;
        usize request;
        Option<Arc<ncrequest::Response>> head;
        Option<Bytes> bytes;
        Option<lihttpto::Headers> trailers;
        Option<String> error;
        bool eof{};
        i64 requested{}, received{};
    };
    struct Inbox {
        Vec<Message> messages;
        bool closed{};
    };
    struct Entry {
        usize id;
        Arc<Io> io;
    };
    struct CookieEntry {
        usize id;
        ScopedCookieJar storage;
    };
    struct State {
        Arc<ncrequest::Session> session;
        rstd::async::RuntimeHandle executor;
        HttpPolicy policy;
        Mutex<Inbox> inbox{Inbox{}};
        rstd::sync::Condvar ready;
        Vec<Entry> requests;
        Vec<CookieEntry> cookies;
        usize cookie_next{};
        Vec<HostTaskId> pending;
        Vec<rstd::async::JoinHandle<void>> jobs;
        usize next{};
        bool closed{};

        State(Arc<ncrequest::Session> session, rstd::async::RuntimeHandle executor,
              HttpPolicy policy)
            : session(rstd::move(session)), executor(rstd::move(executor)),
              policy(rstd::move(policy)) {}
        auto lookup(usize id) -> Option<Arc<Io>> {
            for (const auto &entry : requests)
                if (entry.id == id)
                    return Some(entry.io.clone());
            return None<Arc<Io>>();
        }
        void push(Message message) {
            {
                auto queue = inbox.lock().unwrap();
                if (queue->closed)
                    return;
                queue->messages.push(rstd::move(message));
            }
            ready.notify_one();
        }
        void keep(rstd::async::JoinHandle<void> job) {
            for (usize i = jobs.len(); i > usize(); --i)
                if (jobs[i - usize(1)].is_finished())
                    jobs.remove(i - usize(1));
            jobs.push(rstd::move(job));
        }
    };
    rstd::async::Runtime executor_;
    Arc<State> state_;

    HttpClientHost(rstd::async::Runtime executor, Arc<State> state)
        : executor_(rstd::move(executor)), state_(rstd::move(state)) {}
    static auto failure(ref<str> message) -> Diagnostic {
        return {DiagnosticKind::HostError, {}, message};
    }
    static auto text(Value value) -> Result<String, Diagnostic> {
        if (!value.is_String() || !value.as_String().value.is_well_formed())
            return Err(failure("HTTP argument must be a well-formed string"_str));
        return Ok(value.as_String().value.to_utf8_lossy());
    }
    static auto number(Value value) -> Result<usize, Diagnostic> {
        if (!value.is_Number())
            return Err(failure("invalid HTTP request id"_str));
        auto n = value.as_Number().value;
        if (!f64(n).is_finite() || n <= 0 || n > 9007199254740991.0 ||
            f64(n).trunc().to_primitive() != n)
            return Err(failure("invalid HTTP request id"_str));
        return Ok(usize(static_cast<rstd::size_t>(n)));
    }
    static auto allows(const HttpPolicy &policy, const lihttpto::Url &url) -> bool {
        auto origin = url.http_origin();
        if (origin.is_none() || !url.username().is_empty() || !url.password().is_empty())
            return false;
        auto serialized = origin->serialize();
        for (const auto &allowed : policy.origins)
            if (serialized.as_str() == allowed.as_str())
                return true;
        if (origin->scheme.as_str() != "https"_str || origin->port != u16(443))
            return false;
        for (const auto &suffix : policy.media_host_suffixes)
            if (origin->host.as_str().ends_with(suffix.as_str()) &&
                origin->host.len() > suffix.len())
                return true;
        return false;
    }
    static auto cookie_time() -> i64 {
        auto now =
            rstd::time::SystemTime::now().duration_since(rstd::time::SystemTime::unix_epoch());
        return now.is_ok() ? i64(now->as_secs().to_primitive()) : i64();
    }
    static auto fetch(Arc<State> state, Arc<Io> io, usize id, ncrequest::Request request,
                      HostTaskId task) -> ncrequest::coro<void> {
        Message message{task, id};
        message.requested = cookie_time();
        auto submission = state->session->send(rstd::move(request), Some(io->control.clone()));
        if (submission.is_err()) {
            message.error = Some(String::make(submission.unwrap_err().error.is_Canceled()
                                                  ? "ABORT_ERR"_str
                                                  : "ERR_HTTP_TRANSPORT"_str));
            state->push(rstd::move(message));
            co_return;
        }
        auto pending = rstd::move(submission).unwrap();
        auto response = co_await pending.response();
        message.received = rstd::cmp::max(message.requested, cookie_time());
        if (response.is_err()) {
            const auto &error = response.unwrap_err();
            message.error =
                Some(String::make(error.is_Transport() && error.as_Transport().cause.is_Canceled()
                                      ? "ABORT_ERR"_str
                                      : "ERR_HTTP_TRANSPORT"_str));
        } else {
            auto owned = rstd::move(response).unwrap();
            auto body = owned->take_body();
            if (body.is_err()) {
                message.error = Some(String::make("ERR_HTTP_BODY"_str));
            } else {
                *io->body.lock().unwrap() = Some(rstd::move(body).unwrap());
                message.head = Some(rstd::move(owned));
            }
        }
        state->push(rstd::move(message));
    }
    static auto read(Arc<State> state, Arc<Io> io, usize id, HostTaskId task)
        -> ncrequest::coro<void> {
        Option<ncrequest::ResponseBody> body;
        {
            auto stored = io->body.lock().unwrap();
            body = stored->take();
        }
        Message message{task, id};
        if (body.is_none()) {
            message.error = Some(String::make("ERR_HTTP_BODY_CONSUMED"_str));
        } else {
            auto part = co_await body->next();
            if (part.is_err()) {
                const auto &error = part.unwrap_err();
                message.error = Some(
                    String::make(error.is_Transport() && error.as_Transport().cause.is_Canceled()
                                     ? "ABORT_ERR"_str
                                     : "ERR_HTTP_BODY"_str));
            } else if (part->is_none()) {
                auto trailers = body->trailers();
                if (trailers.is_err()) {
                    message.error = Some(String::make("ERR_HTTP_BODY"_str));
                } else {
                    message.eof = true;
                    message.trailers = rstd::move(trailers).unwrap();
                }
            } else {
                message.bytes = part->take();
                *io->body.lock().unwrap() = body.take();
            }
        }
        state->push(rstd::move(message));
    }
    static auto begin(Arc<State> state, HostContext context, slice<Value> args)
        -> Result<Completion, Diagnostic> {
        if (state->closed || (args.len() != usize(6) && args.len() != usize(7)))
            return Err(failure("HTTP host is unavailable"_str));
        if (state->requests.len() >= state->policy.requests ||
            state->next >= usize(9007199254740991ull))
            return Err(
                Diagnostic{DiagnosticKind::ResourceLimit, {}, "HTTP request limit exceeded"_str});
        auto url = rstd_try(text(args[usize()]));
        auto method = rstd_try(text(args[usize(1)]));
        auto parsed = ncrequest::Request::from_url(url.as_str());
        if (parsed.is_err() || !allows(state->policy, parsed->url_info()))
            return Ok(context->type_error("HTTP origin is not permitted"_str));
        auto request = rstd::move(parsed).unwrap();
        if (request.try_set_method(method.as_str()).is_err())
            return Ok(context->type_error("invalid HTTP method"_str));
        auto length = rstd_try(context->get(args[usize(2)], JsString::from_utf8("length"_str)));
        if (length.abrupt())
            return Ok(rstd::move(length));
        if (!length.value()->is_Number())
            return Ok(context->type_error("headers must be an array"_str));
        auto count = length.value()->as_Number().value;
        if (count < 0 || count > 256 || f64(count).trunc().to_primitive() != count)
            return Ok(context->type_error("invalid HTTP headers"_str));
        lihttpto::Headers headers;
        for (rstd::size_t i{}; i < static_cast<rstd::size_t>(count); i += 2) {
            if (i + 1 >= static_cast<rstd::size_t>(count))
                return Ok(context->type_error("invalid HTTP headers"_str));
            auto key = rstd_try(
                context->get(args[usize(2)], JsString::from_utf8(rstd::format("{}", i).as_str())));
            if (key.abrupt())
                return Ok(rstd::move(key));
            auto value = rstd_try(context->get(
                args[usize(2)], JsString::from_utf8(rstd::format("{}", i + 1).as_str())));
            if (value.abrupt())
                return Ok(rstd::move(value));
            auto name = rstd_try(text(*key.value()));
            auto field = rstd_try(text(*value.value()));
            if (headers.add(name.as_str(), field.as_str()).is_err())
                return Ok(context->type_error("invalid HTTP header"_str));
        }
        auto options = request.options().clone();
        options.execution.cookies = lifetchto::http::RequestCookies::Disabled();
        options.execution.partition = String::make(state->policy.cache_partition.as_str());
        if (args.len() == usize(7) && !args[usize(6)].is_Null()) {
            auto id = rstd_try(number(args[usize(6)]));
            bool found{};
            for (const auto &entry : state->cookies)
                if (entry.id == id) {
                    options.execution.cookies = lifetchto::http::RequestCookies::Shared(
                        Arc<rstd::dyn<lifetchto::http::CookieJar>>::make(entry.storage.clone()));
                    found = true;
                    break;
                }
            if (!found)
                return Ok(context->type_error("cookie jar is closed"_str));
            if (headers.get("Cookie"_str).is_some())
                return Ok(context->type_error("cookie header conflicts with cookie jar"_str));
        }
        request.update_header(headers);
        if (!args[usize(3)].is_Null()) {
            auto bytes = rstd_try(context->copy_bytes(args[usize(3)], state->policy.upload_bytes));
            if (bytes.is_none())
                return Ok(context->type_error("HTTP body must be a byte view"_str));
            request.set_body(Bytes::copy_from_slice(bytes->as_slice()));
        }
        request.set_options(rstd::move(options));
        auto task = rstd_try(context->start_task(args[usize(4)], args[usize(5)]));
        auto id = ++state->next;
        auto io = Arc<Io>::make();
        state->requests.push(Entry{id, io.clone()});
        state->pending.push(HostTaskId(task));
        state->keep(
            state->executor.spawn(fetch(state.clone(), io.clone(), id, rstd::move(request), task)));
        return Ok(Completion::normal(Value::Number(double(id.to_primitive()))));
    }
    static auto next(Arc<State> state, HostContext context, slice<Value> args)
        -> Result<Completion, Diagnostic> {
        if (state->closed || args.len() != usize(3))
            return Err(failure("HTTP host is unavailable"_str));
        auto id = rstd_try(number(args[usize()]));
        auto io = state->lookup(id);
        if (io.is_none() || (*io)->response.is_none() || (*io)->reading.exchange(true))
            return Ok(context->type_error("HTTP response is not readable"_str));
        auto registered = context->start_task(args[usize(1)], args[usize(2)]);
        if (registered.is_err()) {
            (*io)->reading.store(false);
            return Err(registered.unwrap_err());
        }
        auto task = registered.unwrap();
        state->pending.push(HostTaskId(task));
        state->keep(state->executor.spawn(read(state.clone(), io->clone(), id, task)));
        return Ok(Completion::normal(Value{}));
    }
    static void property(Runtime &runtime, const Root &object, ref<str> key, Value value) {
        runtime.heap()
            .define_data_property(object.value().as_Object().id,
                                  {JsString::from_utf8(key), rstd::move(value)})
            .unwrap();
    }
    static auto latin(slice<u8> bytes) -> Value {
        Vec<u16> units;
        units.reserve(bytes.len());
        for (auto value : bytes)
            units.push(u16(value.to_primitive()));
        return Value::String(JsString::from_units(rstd::move(units)));
    }
    static auto raw_headers(Runtime &runtime, const lihttpto::Headers &headers) -> Root {
        auto array = runtime.make_host_array().unwrap();
        rstd::size_t index{};
        for (const auto &field : headers) {
            property(runtime, array, rstd::format("{}", index++).as_str(),
                     Value::String(JsString::from_utf8(field.name.as_str())));
            property(runtime, array, rstd::format("{}", index++).as_str(),
                     latin(field.value.as_slice()));
        }
        return array;
    }
    static auto result_value(Runtime &runtime, Message &message) -> Result<Root, Diagnostic> {
        if (message.error.is_some())
            return Ok(runtime.heap()
                          .root(Value::String(JsString::from_utf8(message.error->as_str())))
                          .unwrap());
        if (message.bytes.is_some()) {
            auto bytes = runtime.make_host_bytes(message.bytes->as_slice());
            if (bytes.is_err())
                return Err(failure("HTTP byte allocation failed"_str));
            return Ok(bytes.unwrap());
        }
        auto record = runtime.heap().make_object(None<ObjectId>()).unwrap();
        if (message.head.is_some()) {
            auto &head = (*message.head)->head();
            property(runtime, record, "statusCode"_str,
                     Value::Number(head.status.value().to_primitive()));
            property(runtime, record, "statusMessage"_str,
                     head.reason.is_some() ? latin(head.reason->as_slice())
                                           : Value::String(JsString{}));
            auto version = head.version.is_some()
                               ? rstd::format("{}.{}", head.version->major(), head.version->minor())
                               : String::make();
            property(runtime, record, "httpVersion"_str,
                     Value::String(JsString::from_utf8(version.as_str())));
            auto cache = (*message.head)->cache();
            auto info = runtime.heap().make_object(None<ObjectId>()).unwrap();
            property(runtime, info, "requested"_str,
                     Value::Number(message.requested.to_primitive()));
            property(runtime, info, "received"_str, Value::Number(message.received.to_primitive()));
            property(runtime, info, "originReceived"_str,
                     Value::Number(message.received.to_primitive()));
            property(runtime, info, "cached"_str, Value::Boolean(cache.from_cache()));
            property(
                runtime, info, "validated"_str,
                Value::Boolean(cache.validation == lifetchto::http::CacheValidation::Confirmed));
            property(runtime, record, "cacheInfo"_str, info.value());
            auto headers = raw_headers(runtime, head.headers);
            property(runtime, record, "rawHeaders"_str, headers.value());
        } else if (message.eof) {
            property(runtime, record, "eof"_str, Value::Boolean(true));
            lihttpto::Headers empty;
            auto trailers =
                raw_headers(runtime, message.trailers.is_some() ? *message.trailers : empty);
            property(runtime, record, "rawTrailers"_str, trailers.value());
        }
        return Ok(record);
    }

  public:
    HttpClientHost(const HttpClientHost &) = delete;
    HttpClientHost(HttpClientHost &&) = default;
    ~HttpClientHost() { stop(); }
    static auto make(HttpPolicy policy, lifetchto::http::TransportOptions transport = {},
                     ncrequest::SessionOptions options = {}) -> Result<HttpClientHost, Diagnostic> {
        if (policy.requests == usize() || policy.requests > usize(32))
            return Err(failure("invalid HTTP request limit"_str));
        if (options.http.policy.redirect.is_some())
            return Err(failure("HTTP host does not follow redirects"_str));
        auto executor = rstd::async::RuntimeBuilder::multi_thread()
                            .worker_threads(usize(2))
                            .enable_all()
                            .build();
        if (executor.is_err())
            return Err(failure("HTTP executor initialization failed"_str));
        auto runtime = executor.unwrap();
        auto session = ncrequest::Session::make(runtime.handle(), rstd::move(transport), options);
        if (session.is_err())
            return Err(failure("HTTP session initialization failed"_str));
        auto state = Arc<State>::make(session.unwrap(), runtime.handle(), rstd::move(policy));
        return Ok(HttpClientHost(rstd::move(runtime), rstd::move(state)));
    }
    auto install(Runtime &runtime, FileModuleLoader &loader) -> Result<ModuleId, Diagnostic> {
        rstd_try(install_node_support(runtime, loader));
        Vec<HostModuleExport> exports;
        auto add = [&](ref<str> name, auto callback) {
            auto function = runtime.make_host_function(name, 0, rstd::move(callback)).unwrap();
            exports.push(HostModuleExport{JsString::from_utf8(name), rstd::move(function)});
        };
        add("cookieCreate"_str,
            [state = state_.clone()](HostContext context, Value, slice<Value> args,
                                     slice<Value>) -> Result<Completion, Diagnostic> {
                if (args.len() != usize(1) || state->cookies.len() >= usize(8))
                    return Ok(context->type_error("cookie jar limit exceeded"_str));
                auto length =
                    rstd_try(context->get(args[usize()], JsString::from_utf8("length"_str)));
                if (length.abrupt())
                    return Ok(rstd::move(length));
                if (!length.value()->is_Number())
                    return Ok(context->type_error("cookie domains must be an array"_str));
                auto count = length.value()->as_Number().value;
                if (count < 0 || count > 32 || f64(count).trunc().to_primitive() != count)
                    return Ok(context->type_error("invalid cookie domains"_str));
                CookieDomains domains;
                for (rstd::size_t i{}; i < static_cast<rstd::size_t>(count); ++i) {
                    auto value = rstd_try(context->get(
                        args[usize()], JsString::from_utf8(rstd::format("{}", i).as_str())));
                    if (value.abrupt())
                        return Ok(rstd::move(value));
                    auto domain = rstd_try(text(*value.value()));
                    bool permitted = false;
                    if (domain.as_str().contains("."_str) && !domain.as_str().starts_with("."_str))
                        for (const auto &allowed : state->policy.origins) {
                            auto url = lihttpto::Url::parse_http(allowed.as_str());
                            if (url.is_ok() && url->host().is_some() &&
                                (*url->host() == domain.as_str() ||
                                 url->host()->ends_with(rstd::format(".{}", domain).as_str())))
                                permitted = true;
                        }
                    if (!permitted)
                        return Ok(context->type_error("cookie domain is not permitted"_str));
                    domains.domains.push(rstd::move(domain));
                }
                lihttpto::CookieOptions options;
                options.max_entries = usize(128);
                options.suffixes =
                    Some(Arc<rstd::dyn<lihttpto::PublicSuffixPolicy>>::make(rstd::move(domains)));
                auto id = ++state->cookie_next;
                state->cookies.push({id, ScopedCookieJar(rstd::move(options))});
                return Ok(Completion::normal(Value::Number(double(id.to_primitive()))));
            });
        add("cookieAccess"_str,
            [state = state_.clone()](HostContext context, Value, slice<Value> args,
                                     slice<Value>) -> Result<Completion, Diagnostic> {
                if (args.len() != usize(3))
                    return Ok(context->type_error("invalid cookie arguments"_str));
                auto id = rstd_try(number(args[usize()]));
                auto target = rstd_try(text(args[usize(1)]));
                auto url = lihttpto::Url::parse_http(target.as_str());
                if (url.is_err() || !allows(state->policy, *url))
                    return Ok(context->type_error("cookie origin is not permitted"_str));
                for (const auto &entry : state->cookies)
                    if (entry.id == id) {
                        if (!args[usize(2)].is_Null()) {
                            auto input = rstd_try(text(args[usize(2)]));
                            auto cookie = lihttpto::SetCookie::parse(input.as_str());
                            if (cookie.is_err() || !entry.storage.set(*url, *cookie, cookie_time()))
                                return Ok(context->type_error("invalid cookie"_str));
                        }
                        auto selected = entry.storage.select(*url, cookie_time());
                        if (selected.is_err())
                            return Ok(context->type_error("cookie jar is closed"_str));
                        auto encoded = selected->encode();
                        return Ok(Completion::normal(
                            Value::String(JsString::from_utf8(encoded.as_str()))));
                    }
                return Ok(context->type_error("cookie jar is closed"_str));
            });
        add("cookieClose"_str,
            [state = state_.clone()](HostContext context, Value, slice<Value> args,
                                     slice<Value>) -> Result<Completion, Diagnostic> {
                if (args.len() != usize(1))
                    return Ok(context->type_error("invalid cookie arguments"_str));
                auto id = rstd_try(number(args[usize()]));
                for (usize i{}; i < state->cookies.len(); ++i)
                    if (state->cookies[i].id == id) {
                        state->cookies[i].storage.request_close();
                        state->cookies.remove(i);
                        break;
                    }
                return Ok(Completion::normal(Value{}));
            });
        add("begin"_str,
            [state = state_.clone()](HostContext context, Value, slice<Value> args, slice<Value>) {
                return begin(state.clone(), context, args);
            });
        add("next"_str,
            [state = state_.clone()](HostContext context, Value, slice<Value> args, slice<Value>) {
                return next(state.clone(), context, args);
            });
        add("cancel"_str,
            [state = state_.clone()](HostContext, Value, slice<Value> args,
                                     slice<Value>) -> Result<Completion, Diagnostic> {
                if (args.len() != usize(1))
                    return Err(failure("invalid HTTP cancellation"_str));
                auto io = state->lookup(rstd_try(number(args[usize()])));
                if (io.is_some())
                    (*io)->control->cancel();
                return Ok(Completion::normal(Value{}));
            });
        add("release"_str,
            [state = state_.clone()](HostContext, Value, slice<Value> args,
                                     slice<Value>) -> Result<Completion, Diagnostic> {
                if (args.len() != usize(1))
                    return Err(failure("invalid HTTP release"_str));
                auto id = rstd_try(number(args[usize()]));
                for (usize i{}; i < state->requests.len(); ++i) {
                    if (state->requests[i].id != id)
                        continue;
                    state->requests[i].io->control->cancel();
                    state->requests.remove(i);
                    break;
                }
                return Ok(Completion::normal(Value{}));
            });
        add("fatal"_str,
            [](HostContext, Value, slice<Value>, slice<Value>) -> Result<Completion, Diagnostic> {
                return Err(failure("unhandled HTTP listener error"_str));
            });
        return loader.register_builtin(JsString::from_utf8("host:http"_str), rstd::move(exports));
    }
    static auto install_standard_library(FileModuleLoader &loader, ref<rstd::path::Path> root)
        -> Result<empty, Diagnostic> {
        struct SourceFile {
            ref<str> specifier;
            ref<str> file;
        };
        const SourceFile files[]{{"node:events"_str, "events.mjs"_str},
                                 {"node:buffer"_str, "buffer.mjs"_str},
                                 {"node:url"_str, "url.mjs"_str},
                                 {"node:crypto"_str, "crypto.mjs"_str},
                                 {"host:http-client"_str, "http-client.mjs"_str},
                                 {"node:http"_str, "http.mjs"_str},
                                 {"node:https"_str, "https.mjs"_str}};
        for (const auto &file : files) {
            auto path = rstd::path::PathBuf::from(root).join(ref<rstd::path::Path>(file.file));
            auto source = load_source(path.as_path(), usize(256 * 1024));
            if (source.is_err())
                return Err(failure("standard library source could not be loaded"_str));
            auto parsed = rstd_try(parse_module(source.unwrap()));
            rstd_try(
                loader.register_builtin(JsString::from_utf8(file.specifier), rstd::move(parsed)));
        }
        return Ok(empty{});
    }
    auto poll(Runtime &runtime, usize maximum = usize(32)) -> Result<usize, Diagnostic> {
        usize completed{};
        while (completed < maximum) {
            Option<Message> message;
            {
                auto queue = state_->inbox.lock().unwrap();
                if (queue->messages.is_empty())
                    break;
                message = Some(queue->messages.remove(usize()));
            }
            for (usize i{}; i < state_->pending.len(); ++i)
                if (state_->pending[i] == message->task) {
                    state_->pending.remove(i);
                    break;
                }
            if (message->head.is_some()) {
                auto io = state_->lookup(message->request);
                if (io.is_some())
                    (*io)->response = Some(message->head->clone());
            } else {
                auto io = state_->lookup(message->request);
                if (io.is_some())
                    (*io)->reading.store(false);
            }
            auto value = rstd_try(result_value(runtime, *message));
            auto result =
                runtime.complete_host_task(message->task, value.value(), message->error.is_some());
            if (result.is_err())
                return Err(failure("HTTP completion failed"_str));
            if (result->is_some() && result->unwrap().completion().abrupt())
                return Err(failure("HTTP listener threw"_str));
            ++completed;
        }
        return Ok(completed);
    }
    void stop() {
        if (!state_ || state_->closed)
            return;
        state_->closed = true;
        for (auto &entry : state_->requests)
            entry.io->control->cancel();
        for (auto &job : state_->jobs)
            job.abort();
        state_->session->request_close();
        (void)executor_.block_on(state_->session->close());
        for (auto &entry : state_->cookies)
            entry.storage.request_close();
        state_->cookies.clear();
        auto queue = state_->inbox.lock().unwrap();
        queue->closed = true;
        queue->messages.clear();
        state_->ready.notify_all();
    }
    void wait_for(rstd::time::Duration duration) {
        auto queue = state_->inbox.lock().unwrap();
        state_->ready.wait_timeout_while(queue, duration, [](const Inbox &value) {
            return !value.closed && value.messages.is_empty();
        });
    }
    void close(Runtime &runtime) {
        stop();
        for (auto task : state_->pending)
            runtime.discard_host_task(task);
        state_->pending.clear();
        state_->requests.clear();
    }
};

} // namespace vecjs::host
