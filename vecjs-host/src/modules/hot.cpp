module;
#include <rstd/macro.hpp>

module vecjs.host;

import :modules.hot;
import :modules.loader;
import vecjs;

using namespace rstd::prelude;
using namespace rstd::literals;

namespace vecjs::host {
namespace {
constexpr auto bootstrap = R"JS(
(() => {
    const {parse, stringify} = JSON
    const modules = Object.create(null)
    const keys = []
    let previous
    return function dispatch(action, key, value) {
        if (action === 'restore') {
            previous = parse(value)
        } else if (action === 'create') {
            if (modules[key]) throw 'duplicate hot module name'
            const data = Object.hasOwn(previous, key) ? previous[key] : {}
            const accept = [], dispose = []
            modules[key] = {data, accept, dispose}
            keys.push(key)
            return {
                data,
                accept(callback) {
                    if (callback === undefined) return
                    if (typeof callback !== 'function') throw 'hot.accept expects a callback'
                    accept.push(callback)
                },
                dispose(callback) {
                    if (typeof callback !== 'function') throw 'hot.dispose expects a callback'
                    dispose.push(callback)
                }
            }
        } else if (action === 'accept') {
            for (const fn of modules[key].accept) fn(value)
        } else if (action === 'snapshot') {
            const state = Object.create(null)
            for (const id of keys) state[id] = modules[id].data
            return stringify(state)
        } else if (action === 'dispose') {
            for (let i = keys.length - 1; i >= 0; --i) {
                const m = modules[keys[i]]
                for (const fn of m.dispose) {
                    try { fn(m.data) } catch {}
                }
            }
        } else if (action === 'export') {
            return stringify(value)
        }
    }
})()
)JS"_str;

auto failure(const Diagnostic &error) -> String {
    if (!error.source)
        return String::make(error.message);
    auto position = error.source->position(error.span.begin);
    return rstd::format("{}:{}:{}: {}", error.source->name(), position.line, position.column,
                        error.message);
}

auto thrown(Runtime &runtime, const Value &value) -> String {
    if (value.is_String())
        return value.as_String().value.to_utf8_lossy();
    if (value.is_Object()) {
        auto message = runtime.heap().get(value.as_Object().id, JsString::from_utf8("message"_str));
        if (message && message->is_String())
            return message->as_String().value.to_utf8_lossy();
    }
    return "module or hot callback threw an exception"_Str;
}

auto checked(Runtime &runtime, Result<Execution, Diagnostic> result) -> Result<Execution, String> {
    if (!result)
        return Err(failure(result.unwrap_err()));
    if (result->completion().abrupt())
        return Err(thrown(runtime, *result->completion().value()));
    return Ok(result.unwrap());
}

struct Guard {
    bool &busy;
    explicit Guard(bool &busy) : busy(busy) { busy = true; }
    ~Guard() { busy = false; }
};
} // namespace

auto HotSession::Generation::dispatch(ref<str> action, ref<str> name, Value value)
    -> Result<Execution, String> {
    Vec<Value> args;
    args.push(Value::String(JsString::from_utf8(action)));
    args.push(Value::String(JsString::from_utf8(name)));
    args.push(rstd::move(value));
    auto result = runtime.call(*controller->completion().value(), Value{}, args.as_slice());
    if (!result) {
        auto error = result.unwrap_err();
        return Err(error.is_Diagnostic() ? failure(error.as_Diagnostic().error)
                                         : "hot callback failed"_Str);
    }
    return checked(runtime, Ok(result.unwrap()));
}

auto HotSession::Generation::snapshot() -> Result<JsString, String> {
    auto result = rstd_try(dispatch("snapshot"_str, ""_str));
    const auto &value = *result.completion().value();
    if (!value.is_String() || value.as_String().value.length() > usize(4 * 1024 * 1024))
        return Err("invalid or oversized hot state"_Str);
    return Ok(JsString(value.as_String().value));
}

auto HotSession::Generation::start(const Script &script, const JsString &snapshot, bool replacing)
    -> Result<rstd::empty, String> {
    controller = Some(rstd_try(checked(runtime, runtime.run(script))));
    rstd_try(dispatch("restore"_str, ""_str, Value::String(snapshot)));
    for (usize i{}; i < graph->size(); ++i) {
        const auto &module = graph->module_at(i);
        if (module.is_json() || module.is_host())
            continue;
        auto meta = runtime.module_import_meta(module);
        if (!meta)
            return Err(failure(meta.unwrap_err()));
        auto hot = rstd_try(dispatch("create"_str, module.script().source().name()));
        auto defined = runtime.heap().define_data_property(
            meta->value().as_Object().id,
            {JsString::from_utf8("hot"_str), *hot.completion().value()});
        if (!defined || !*defined)
            return Err("could not install import.meta.hot"_Str);
    }
    auto evaluated = rstd_try(checked(runtime, runtime.evaluate_module_graph_async(*graph)));
    rstd_try(checked(runtime, runtime.run_job_checkpoint()));
    auto status = runtime.heap().promise_snapshot(evaluated.completion().value()->as_Object().id);
    if (!status || status->state == PromiseState::Pending)
        return Err("hot module evaluation did not complete"_Str);
    if (status->state == PromiseState::Rejected)
        return Err(thrown(runtime, status->result));
    if (replacing) {
        for (usize i{}; i < graph->size(); ++i) {
            const auto &module = graph->module_at(i);
            if (module.is_json() || module.is_host())
                continue;
            auto exports = rstd_try(checked(runtime, runtime.module_namespace(module)));
            rstd_try(dispatch("accept"_str, module.script().source().name(),
                              *exports.completion().value()));
        }
        rstd_try(checked(runtime, runtime.run_job_checkpoint()));
    }
    return Ok(rstd::empty{});
}

HotSession::Generation::~Generation() {
    if (controller)
        (void)dispatch("dispose"_str, ""_str);
}

auto HotSession::update(slice<u8> package) -> Result<bool, String> {
    if (busy_)
        return Err("hot session is busy"_Str);
    Guard guard(busy_);
    auto *current = active_ ? active_->as_mut_ptr().as_raw_ptr() : nullptr;
    if (current && current->package.as_slice() == package)
        return Ok(false);
    auto storage = Storage::make();
    auto *next = storage.as_mut_ptr().as_raw_ptr();
    if (setup_)
        rstd_try(setup_(context_, next->runtime, next->loader));
    auto entry = next->loader.load_package(package);
    if (!entry)
        return Err(failure(entry.unwrap_err().diagnostic));
    auto linked = next->runtime.link_module_graph(next->loader.graph(), entry.unwrap());
    if (!linked)
        return Err(failure(linked.unwrap_err()));
    next->loader.restore_bytecode(next->runtime, *linked);
    next->graph = Some(linked.unwrap());
    if (!bootstrap_) {
        auto script = parse_script(bootstrap);
        if (!script)
            return Err(failure(script.unwrap_err()));
        bootstrap_ = Some(script.unwrap());
    }
    auto state = current ? rstd_try(current->snapshot()) : JsString::from_utf8("{}"_str);
    rstd_try(next->start(*bootstrap_, state, current != nullptr));
    next->package.extend_from_slice(package);
    auto retired = active_.take();
    active_ = Some(rstd::move(storage));
    ++revision_;
    return Ok(true);
}

auto HotSession::export_json(ref<str> name) -> Result<String, String> {
    if (!active_ || busy_)
        return Err("no available hot generation"_Str);
    Guard guard(busy_);
    auto &current = *active_->as_mut_ptr().as_raw_ptr();
    auto value = rstd_try(checked(current.runtime, current.runtime.read_module_graph_export(
                                                       *current.graph, JsString::from_utf8(name))));
    auto result = rstd_try(current.dispatch("export"_str, name, *value.completion().value()));
    const auto &json = *result.completion().value();
    if (!json.is_String())
        return Err("export is not JSON serializable"_Str);
    return Ok(json.as_String().value.to_utf8_lossy());
}

void HotSession::close() {
    if (!busy_) {
        Guard guard(busy_);
        active_ = None<Storage>();
    }
}
} // namespace vecjs::host
