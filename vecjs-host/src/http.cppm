module;
#include <rstd/macro.hpp>

export module vecjs.host:http;
export import vecjs;
export import lifetchto.http;
import :modules.loader;
import :io;
import :node.support;
import :http_cookies;

using namespace rstd::prelude;
using namespace rstd::literals;
using rstd::bytes::Bytes;
using rstd::rc::Rc;
using rstd::sync::Arc;
using rstd::sync::Mutex;

export namespace vecjs::host {

struct HttpPolicy {
    Vec<String> origins;
    Vec<String> media_host_suffixes;
    String cache_partition;
    usize requests{32};
    usize upload_bytes{256 * 1024};
};

class HttpClientHost {
    using Transfer = lifetchto::Transfer<lifetchto::http::ResponseMessage>;
    struct Response {
        Transfer transfer;
        lifetchto::http::ResponseMessage message;
    };
    struct Message {
        HostTaskId task;
        usize request;
        Option<Arc<Response>> head;
        Option<Bytes> bytes;
        Option<lihttpto::Headers> trailers;
        Option<String> error;
        bool eof{};
        i64 requested{}, received{};
    };
    struct Inbox {
        struct Queue {
            Vec<Message> messages;
            bool closed{};
        };
        Mutex<Queue> queue{Queue{}};
        rstd::sync::Condvar ready;

        void push(Message message) const {
            {
                auto guard = queue.lock().unwrap();
                if (guard->closed)
                    return;
                guard->messages.push(rstd::move(message));
            }
            ready.notify_one();
        }
        auto pop() const -> Option<Message> {
            auto guard = queue.lock().unwrap();
            if (guard->messages.is_empty())
                return None();
            return Some(guard->messages.remove(usize()));
        }
        void close() const {
            auto guard = queue.lock().unwrap();
            guard->closed = true;
            guard->messages.clear();
            ready.notify_all();
        }
        void wait_for(rstd::time::Duration duration) const {
            auto guard = queue.lock().unwrap();
            ready.wait_timeout_while(guard, duration, [](const Queue &value) {
                return !value.closed && value.messages.is_empty();
            });
        }
    };
    struct Entry {
        usize id;
        Option<lifetchto::TransferControl> control;
        Option<Arc<Response>> response;
        bool reading{}, consumed{};

        void cancel() const {
            if (control.is_some())
                control->cancel();
        }
    };
    struct CookieEntry {
        usize id;
        ScopedCookieJar storage;
    };
    struct State {
        lifetchto::Engine engine;
        lifetchto::http::Client client;
        rstd::async::RuntimeHandle executor;
        HttpPolicy policy;
        Arc<Inbox> inbox = Arc<Inbox>::make();
        Vec<Entry> requests;
        Vec<CookieEntry> cookies;
        usize cookie_next{};
        Vec<HostTaskId> pending;
        Vec<rstd::async::JoinHandle<void>> jobs;
        usize next{};
        bool closed{};

        State(lifetchto::Engine engine, lifetchto::http::Client client,
              rstd::async::RuntimeHandle executor, HttpPolicy policy)
            : engine(rstd::move(engine)), client(rstd::move(client)),
              executor(rstd::move(executor)), policy(rstd::move(policy)) {}
        auto lookup(usize id) -> Entry * {
            for (auto &entry : requests)
                if (entry.id == id)
                    return &entry;
            return nullptr;
        }
        void keep(rstd::async::JoinHandle<void> job) {
            for (usize i = jobs.len(); i > usize(); --i)
                if (jobs[i - usize(1)].is_finished())
                    jobs.remove(i - usize(1));
            jobs.push(rstd::move(job));
        }
    };
    rstd::async::Runtime executor_;
    Rc<State> state_;

    HttpClientHost(rstd::async::Runtime executor, Rc<State> state)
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
    static auto http_error(const lifetchto::Error &error, ref<str> fallback,
                           const Transfer *transfer = nullptr) -> String {
        if (error.is_Canceled())
            return String::make("ABORT_ERR"_str);
        // Cancellation can close a transport while it is still starting.
        if (transfer) {
            auto reason = transfer->control().snapshot().stop_requested;
            if (reason.is_some() && *reason == lifetchto::StopReason::Canceled)
                return String::make("ABORT_ERR"_str);
        }
        return String::make(fallback);
    }
    static auto fetch(Arc<Inbox> inbox, Transfer transfer, usize id, HostTaskId task, i64 requested)
        -> lifetchto::coro<void> {
        Message message{task, id};
        message.requested = requested;
        auto response = co_await transfer.output();
        message.received = rstd::cmp::max(requested, cookie_time());
        if (response.is_err()) {
            message.error =
                Some(http_error(response.unwrap_err(), "ERR_HTTP_TRANSPORT"_str, &transfer));
        } else {
            message.head = Some(
                Arc<Response>::make(Response{rstd::move(transfer), rstd::move(response).unwrap()}));
        }
        inbox->push(rstd::move(message));
    }
    static auto read(Arc<Inbox> inbox, Arc<Response> response, usize id, HostTaskId task)
        -> lifetchto::coro<void> {
        Message message{task, id};
        auto &body = response->message.body;
        auto &transfer = response->transfer;
        auto part = co_await body.next();
        if (part.is_err()) {
            message.error = Some(http_error(part.unwrap_err(), "ERR_HTTP_BODY"_str, &transfer));
        } else if (part->is_some()) {
            message.bytes = part->take();
        } else {
            auto report = co_await transfer.control().wait();
            if (report->logical.result.is_err()) {
                auto error = transfer.take_error();
                message.error =
                    Some(error.is_some() ? http_error(*error, "ERR_HTTP_BODY"_str, &transfer)
                                         : String::make("ERR_HTTP_BODY"_str));
            } else {
                auto trailers = body.trailers();
                if (trailers.is_err()) {
                    message.error =
                        Some(http_error(trailers.unwrap_err(), "ERR_HTTP_BODY"_str, &transfer));
                } else {
                    message.eof = true;
                    message.trailers = rstd::move(trailers).unwrap();
                }
            }
        }
        inbox->push(rstd::move(message));
    }
    static auto begin(State *state, HostContext context, slice<Value> args)
        -> Result<Completion, Diagnostic> {
        if (state->closed || (args.len() != usize(6) && args.len() != usize(7)))
            return Err(failure("HTTP host is unavailable"_str));
        if (state->requests.len() >= state->policy.requests ||
            state->next >= usize(9007199254740991ull))
            return Err(
                Diagnostic{DiagnosticKind::ResourceLimit, {}, "HTTP request limit exceeded"_str});
        auto url = rstd_try(text(args[usize()]));
        auto method = rstd_try(text(args[usize(1)]));
        auto parsed = lihttpto::Url::parse_http(url.as_str());
        if (parsed.is_err() || !allows(state->policy, *parsed))
            return Ok(context->type_error("HTTP origin is not permitted"_str));
        auto verb = lihttpto::Method::parse(method.as_str());
        if (verb.is_err())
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
        lifetchto::http::ExecuteOptions options;
        options.cookies = lifetchto::http::RequestCookies::Disabled();
        options.partition = String::make(state->policy.cache_partition.as_str());
        if (args.len() == usize(7) && !args[usize(6)].is_Null()) {
            auto id = rstd_try(number(args[usize(6)]));
            bool found{};
            for (const auto &entry : state->cookies)
                if (entry.id == id) {
                    options.cookies = lifetchto::http::RequestCookies::Shared(
                        Arc<rstd::dyn<lifetchto::http::CookieJar>>::make(entry.storage.clone()));
                    found = true;
                    break;
                }
            if (!found)
                return Ok(context->type_error("cookie jar is closed"_str));
            if (headers.get("Cookie"_str).is_some())
                return Ok(context->type_error("cookie header conflicts with cookie jar"_str));
        }
        lifetchto::http::UploadPlan upload;
        if (!args[usize(3)].is_Null()) {
            auto bytes = rstd_try(context->copy_bytes(args[usize(3)], state->policy.upload_bytes));
            if (bytes.is_none())
                return Ok(context->type_error("HTTP body must be a byte view"_str));
            upload = lifetchto::http::UploadPlan::bytes(Bytes::copy_from_slice(bytes->as_slice()));
        }
        auto task = rstd_try(context->start_task(args[usize(4)], args[usize(5)]));
        auto id = ++state->next;
        state->pending.push(HostTaskId(task));
        auto requested = cookie_time();
        auto submission = state->client.execute(
            {{rstd::move(parsed).unwrap(), rstd::move(verb).unwrap(), rstd::move(headers)},
             rstd::move(upload)},
            rstd::move(options));
        if (submission.is_err()) {
            state->requests.push(Entry{id});
            Message message{task, id};
            message.error =
                Some(http_error(submission.unwrap_err().error, "ERR_HTTP_TRANSPORT"_str));
            state->inbox->push(rstd::move(message));
        } else {
            auto transfer = rstd::move(submission).unwrap();
            state->requests.push(Entry{id, Some(transfer.control())});
            state->keep(state->executor.spawn(
                fetch(state->inbox.clone(), rstd::move(transfer), id, task, requested)));
        }
        return Ok(Completion::normal(Value::Number(double(id.to_primitive()))));
    }
    static auto next(State *state, HostContext context, slice<Value> args)
        -> Result<Completion, Diagnostic> {
        if (state->closed || args.len() != usize(3))
            return Err(failure("HTTP host is unavailable"_str));
        auto id = rstd_try(number(args[usize()]));
        auto *entry = state->lookup(id);
        if (!entry || entry->reading || (!entry->consumed && entry->response.is_none()))
            return Ok(context->type_error("HTTP response is not readable"_str));
        auto task = rstd_try(context->start_task(args[usize(1)], args[usize(2)]));
        entry->reading = true;
        state->pending.push(HostTaskId(task));
        if (entry->consumed) {
            Message message{task, id};
            message.error = Some(String::make("ERR_HTTP_BODY_CONSUMED"_str));
            state->inbox->push(rstd::move(message));
        } else {
            state->keep(state->executor.spawn(
                read(state->inbox.clone(), entry->response->clone(), id, task)));
        }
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
            const auto &head = (*message.head)->message.head;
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
            const auto &cache = (*message.head)->message.cache;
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
                     lifetchto::http::ClientConfig config = {},
                     rstd::alloc::SharedAllocator buffer_allocator = {})
        -> Result<HttpClientHost, Diagnostic> {
        if (policy.requests == usize() || policy.requests > usize(32))
            return Err(failure("invalid HTTP request limit"_str));
        if (config.policy.redirect.is_some())
            return Err(failure("HTTP host does not follow redirects"_str));
        auto executor = rstd::async::RuntimeBuilder::multi_thread()
                            .worker_threads(usize(2))
                            .enable_all()
                            .build();
        if (executor.is_err())
            return Err(failure("HTTP executor initialization failed"_str));
        auto runtime = executor.unwrap();
        auto engine = lifetchto::Engine::make(runtime.handle());
        if (engine.is_err())
            return Err(failure("HTTP engine initialization failed"_str));
        auto backend = lifetchto::http::NativeBackend::make(
            engine->resources(), rstd::move(transport), rstd::move(buffer_allocator));
        if (backend.is_err())
            return Err(failure("HTTP transport initialization failed"_str));
        auto client = lifetchto::http::Client::make(
            engine->handle(), lifetchto::http::BackendBinding::Owned(backend->backend()),
            rstd::move(config));
        if (client.is_err())
            return Err(failure("HTTP client initialization failed"_str));
        auto state =
            rstd::rc::make_rc<State>(rstd::move(engine).unwrap(), rstd::move(client).unwrap(),
                                     runtime.handle(), rstd::move(policy));
        return Ok(HttpClientHost(rstd::move(runtime), rstd::move(state)));
    }
    auto install(Runtime &runtime, FileModuleLoader &loader) -> Result<ModuleId, Diagnostic> {
        rstd_try(install_node_support(runtime, loader));
        Vec<HostModuleExport> exports;
        auto add = [&](ref<str> name, auto callback) {
            auto invoke = [owner = state_.clone(), callback](HostContext context, Value,
                                                             slice<Value> args, slice<Value>) {
                return callback(owner.clone().get(), context, args);
            };
            auto function = runtime.make_host_function(name, 0, rstd::move(invoke)).unwrap();
            exports.push(HostModuleExport{JsString::from_utf8(name), rstd::move(function)});
        };
        add("cookieCreate"_str,
            [](State *state, HostContext context,
               slice<Value> args) -> Result<Completion, Diagnostic> {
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
            [](State *state, HostContext context,
               slice<Value> args) -> Result<Completion, Diagnostic> {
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
            [](State *state, HostContext context,
               slice<Value> args) -> Result<Completion, Diagnostic> {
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
        add("begin"_str, begin);
        add("next"_str, next);
        add("cancel"_str,
            [](State *state, HostContext, slice<Value> args) -> Result<Completion, Diagnostic> {
                if (args.len() != usize(1))
                    return Err(failure("invalid HTTP cancellation"_str));
                if (auto *entry = state->lookup(rstd_try(number(args[usize()]))))
                    entry->cancel();
                return Ok(Completion::normal(Value{}));
            });
        add("release"_str,
            [](State *state, HostContext, slice<Value> args) -> Result<Completion, Diagnostic> {
                if (args.len() != usize(1))
                    return Err(failure("invalid HTTP release"_str));
                auto id = rstd_try(number(args[usize()]));
                for (usize i{}; i < state->requests.len(); ++i) {
                    if (state->requests[i].id != id)
                        continue;
                    state->requests[i].cancel();
                    state->requests.remove(i);
                    break;
                }
                return Ok(Completion::normal(Value{}));
            });
        add("fatal"_str, [](State *, HostContext, slice<Value>) -> Result<Completion, Diagnostic> {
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
        auto *state = state_.get();
        usize completed{};
        while (completed < maximum) {
            auto message = state->inbox->pop();
            if (message.is_none())
                break;
            for (usize i{}; i < state->pending.len(); ++i)
                if (state->pending[i] == message->task) {
                    state->pending.remove(i);
                    break;
                }
            if (auto *entry = state->lookup(message->request)) {
                if (message->head.is_some()) {
                    entry->response = Some(message->head->clone());
                } else if (entry->reading) {
                    entry->reading = false;
                    if (message->eof || message->error.is_some()) {
                        entry->consumed = true;
                        entry->response = None();
                    }
                }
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
        auto *state = state_.get();
        if (!state || state->closed)
            return;
        state->closed = true;
        for (auto &entry : state->requests)
            entry.cancel();
        for (auto &job : state->jobs)
            job.abort();
        state->client.request_close();
        state->engine.request_close();
        (void)executor_.block_on(state->client.close());
        (void)executor_.block_on(state->engine.close());
        for (auto &entry : state->cookies)
            entry.storage.request_close();
        state->cookies.clear();
        state->inbox->close();
    }
    void wait_for(rstd::time::Duration duration) { state_->inbox->wait_for(duration); }
    void close(Runtime &runtime) {
        stop();
        auto *state = state_.get();
        for (auto task : state->pending)
            runtime.discard_host_task(task);
        state->pending.clear();
        state->requests.clear();
    }
};

} // namespace vecjs::host
