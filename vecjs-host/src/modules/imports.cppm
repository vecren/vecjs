module;
#include <rstd/macro.hpp>

export module vecjs.host:modules.imports;

import vecjs;
import :modules.loader;

using namespace rstd::prelude;
using namespace rstd::literals;
using namespace vecjs;

export namespace vecjs::host {
class ImportHostState {
    FileModuleLoader &loader_;
    using GraphStorage = ::alloc::boxed::Box<LinkedModuleGraph>;
    Vec<GraphStorage> graphs_;
    RunOptions options_;
    auto evaluate(Runtime &runtime, RealmId identity, ModuleId module)
        -> Result<ImportResult, Diagnostic> {
        auto *graph = graph_for(identity);
        if (!graph) {
            auto linked = rstd_try(runtime.link_module_graph(identity, loader_.graph(), module));
            rstd_try(add_graph(rstd::move(linked)));
            graph = graph_for(identity);
        } else
            rstd_try(runtime.extend_module_graph(*graph, loader_.graph(), module));
        auto evaluated =
            rstd_try(runtime.evaluate_module_graph_module_async(*graph, module, options_));
        auto namespace_object = rstd_try(runtime.module_graph_namespace_for(*graph, module));
        return Ok(ImportResult{Completion::normal(*namespace_object.completion().value()),
                               Some(Value(*evaluated.completion().value()))});
    }

  public:
    ImportHostState(FileModuleLoader &loader, RunOptions options = {})
        : loader_(loader), options_(options) {}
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
              slice<ModuleAttribute> attributes) -> Result<ImportResult, Diagnostic> {
        auto loaded = loader_.load_request(referrer, specifier, attributes);
        if (loaded.is_err())
            return Err(loaded.unwrap_err().diagnostic);
        if constexpr (rstd::mtp::same_as<Referrer, RealmId>)
            return evaluate(runtime, referrer, loaded.unwrap());
        else
            return evaluate(runtime, referrer.realm_id(), loaded.unwrap());
    }
};
inline auto load_dynamic_import(Runtime &runtime, void *opaque,
                                const Option<ScriptOrModule> &referrer, const JsString &specifier,
                                slice<ModuleAttribute> attributes)
    -> Result<ImportResult, Diagnostic> {
    auto &state = *static_cast<ImportHostState *>(opaque);
    if (referrer.is_none())
        return state.load(runtime, runtime.realm_id(), specifier, attributes);
    return state.load(runtime, *referrer, specifier, attributes);
}
} // namespace vecjs::host
