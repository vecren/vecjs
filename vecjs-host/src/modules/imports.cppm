module;
#include <rstd/macro.hpp>

export module vecjs.host:modules.imports;

import vecjs;
import :modules.loader;
import :modules.commonjs;

using namespace rstd::prelude;
using namespace rstd::literals;
using namespace vecjs;

export namespace vecjs::host {
class ImportHostState {
    FileModuleLoader &loader_;
    using GraphStorage = ::alloc::boxed::Box<LinkedModuleGraph>;
    Vec<GraphStorage> graphs_;
    RunOptions options_;
    auto evaluate(Runtime &runtime, RealmId identity, ModuleId module, ImportPhase phase)
        -> Result<ImportResult, Diagnostic> {
        if (phase == ImportPhase::Source) {
            auto source = rstd_try(loader_.graph().module_source(module));
            return Ok(ImportResult{Completion::normal(rstd::move(source)), {}});
        }
        auto *graph = graph_for(identity);
        if (!graph) {
            auto linked = rstd_try(runtime.link_module_graph(identity, loader_.graph(), module));
            rstd_try(add_graph(rstd::move(linked)));
            graph = graph_for(identity);
        } else
            rstd_try(runtime.extend_module_graph(*graph, loader_.graph(), module));
        if (phase == ImportPhase::Defer)
            return runtime.import_deferred(*graph, module, options_);
        auto evaluated =
            rstd_try(runtime.evaluate_module_graph_module_async(*graph, module, options_));
        auto namespace_object = rstd_try(runtime.module_graph_namespace_for(*graph, module));
        return Ok(ImportResult{Completion::normal(*namespace_object.completion().value()),
                               Some(Value(*evaluated.completion().value()))});
    }

  public:
    ImportHostState(FileModuleLoader &loader, RunOptions options = {})
        : loader_(loader), options_(options) {}
    auto install_require(Runtime &runtime) -> Result<rstd::empty, Diagnostic> {
        if (loader_.require_host_ || !loader_.files_.is_empty() || loader_.package_)
            return Err(Diagnostic{DiagnosticKind::HostError,
                                  {},
                                  "require host must be installed before loading modules"_str});
        auto callback = [root = loader_.root_](HostContext context, Value, slice<Value> args,
                                               slice<Value>) -> Result<Completion, Diagnostic> {
            if (args.len() == usize(1) && args[usize()].is_String()) {
                auto paths =
                    detail::CommonJsCompiler(root).search_paths(args[usize()].as_String().value);
                return Ok(Completion::normal(Value::String(JsString::from_utf8(paths.as_str()))));
            }
            if (args.len() != usize(3) || !args[usize()].is_String() ||
                !args[usize(1)].is_String() || !args[usize(2)].is_Boolean())
                return Ok(context->type_error("invalid CommonJS request"_str));
            auto result = detail::CommonJsCompiler(root).open(args[usize()].as_String().value,
                                                              args[usize(1)].as_String().value,
                                                              args[usize(2)].as_Boolean().value);
            if (!result)
                return Ok(context->type_error(result.unwrap_err().as_str()));
            if (!*result)
                return Ok(Completion::normal(Value{}));
            return Ok(Completion::normal(Value::String(**result)));
        };
        auto function = runtime.make_host_function("open"_str, 3, rstd::move(callback));
        if (!function)
            return Err(Diagnostic{DiagnosticKind::HostError, {}, "cannot create require host"_str});
        Vec<HostModuleExport> exports;
        exports.push(HostModuleExport{JsString::from_utf8("open"_str), function.unwrap()});
        loader_.require_host_ = Some(rstd_try(loader_.graph_.add_host(rstd::move(exports))));
        loader_.cjs_.enable_dynamic_host();
        return Ok(rstd::empty{});
    }

    auto graph_for(RealmId realm) -> LinkedModuleGraph * {
        for (auto &graph : graphs_)
            if (graph.as_ptr().as_raw_ptr()->realm_id() == Some(realm))
                return graph.as_mut_ptr().as_raw_ptr();
        return nullptr;
    }
    auto add_graph(LinkedModuleGraph graph) -> Result<rstd::empty, Diagnostic> {
        if (graph.realm_id().is_none() || graph_for(*graph.realm_id()))
            return Err(Diagnostic{DiagnosticKind::HostError,
                                  {},
                                  "module graph Realm is absent or already registered"_str});
        graphs_.push(GraphStorage::make(rstd::move(graph)));
        return Ok(rstd::empty{});
    }
    template <class Referrer>
        requires(rstd::mtp::same_as<Referrer, RealmId> ||
                 rstd::mtp::same_as<Referrer, ScriptOrModule>)
    auto load(Runtime &runtime, const Referrer &referrer, const JsString &specifier,
              slice<ModuleAttribute> attributes, ImportPhase phase = {})
        -> Result<ImportResult, Diagnostic> {
        auto loaded = loader_.load_request(referrer, specifier, attributes);
        if (loaded.is_err())
            return Err(loaded.unwrap_err().diagnostic);
        if constexpr (rstd::mtp::same_as<Referrer, RealmId>)
            return evaluate(runtime, referrer, loaded.unwrap(), phase);
        else
            return evaluate(runtime, referrer.realm_id(), loaded.unwrap(), phase);
    }
};
inline auto load_phase_import(Runtime &runtime, void *opaque,
                              const Option<ScriptOrModule> &referrer, const JsString &specifier,
                              slice<ModuleAttribute> attributes, ImportPhase phase)
    -> Result<ImportResult, Diagnostic> {
    auto &state = *static_cast<ImportHostState *>(opaque);
    if (referrer.is_none())
        return state.load(runtime, runtime.realm_id(), specifier, attributes, phase);
    return state.load(runtime, *referrer, specifier, attributes, phase);
}
inline auto load_dynamic_import(Runtime &runtime, void *opaque,
                                const Option<ScriptOrModule> &referrer, const JsString &specifier,
                                slice<ModuleAttribute> attributes)
    -> Result<ImportResult, Diagnostic> {
    return load_phase_import(runtime, opaque, referrer, specifier, attributes,
                             ImportPhase::Evaluation);
}
} // namespace vecjs::host
