module;
#include <rstd/enum.hpp>

export module vecjs:execution.modules.graph;
export import :parse.ast;
export import :core.heap.core;
import :parse.json;
import rstd;
import ligraph;

using namespace rstd::prelude;
using namespace rstd::literals;

export namespace vecjs {

class ModuleGraph;

struct HostModuleExport {
    JsString name;
    Root value;
};

struct ModuleId {
    const ModuleGraph *graph;
    usize index;
    auto operator==(const ModuleId &) const -> bool = default;
};

class ExportResolution {
    RSTD_ENUM(ExportResolution, (Missing), (Ambiguous),
              (Binding, (ModuleId module; JsString name;)), (Namespace, (ModuleId module;)))
};

class ModuleGraph {
    struct Node {
        Option<Script> script;
        Option<json::Document> json_document;
        Vec<Option<ModuleId>> dependencies;
        Option<Vec<HostModuleExport>> host_exports;
    };
    struct Visit {
        ModuleId module;
        JsString name;
    };
    Vec<Node> nodes_;

    static auto host_error(ref<str> message) -> Diagnostic {
        return {DiagnosticKind::HostError, {}, message};
    }
    auto node(ModuleId id) const -> Result<const Node *, Diagnostic> {
        if (id.graph != this || id.index >= nodes_.len())
            return Err(host_error("invalid module id"_str));
        return Ok(&nodes_[id.index]);
    }
    auto dependency(ModuleId id, usize request) const -> Result<ModuleId, Diagnostic> {
        const auto *source = rstd_try(node(id));
        if (request >= source->dependencies.len())
            return Err(host_error("invalid module request"_str));
        if (source->dependencies[request].is_none())
            return Err(host_error("module request is not connected"_str));
        return Ok(*source->dependencies[request]);
    }
    static auto connected_module(ref<Option<ModuleId>> dependency) -> ModuleId {
        return **dependency;
    }
    using Neighbors = decltype(rstd::mtp::declval<const Vec<Option<ModuleId>> &>().iter().rev().map(
        &connected_module));
    auto traversal() const {
        return ligraph::traversal_view<ModuleId, Diagnostic>(
            [this](ModuleId id) -> Result<rstd::empty, Diagnostic> {
                rstd_try(node(id));
                return Ok(rstd::empty{});
            },
            [this](ModuleId id) -> Result<Neighbors, Diagnostic> {
                const auto *source = rstd_try(node(id));
                for (usize request{}; request < source->dependencies.len(); ++request)
                    rstd_try(dependency(id, request));
                return Ok(source->dependencies.iter().rev().map(&connected_module));
            });
    }
    static void append_unique(Vec<JsString> &names, const JsString &name) {
        for (const auto &existing : names)
            if (existing == name)
                return;
        names.push(JsString(name));
    }
    auto exported_names(ModuleId id, Vec<ModuleId> &visited) const
        -> Result<Vec<JsString>, Diagnostic> {
        for (auto current : visited)
            if (current == id)
                return Ok(Vec<JsString>{});
        visited.push(ModuleId(id));
        const auto *module = rstd_try(node(id));
        if (module->host_exports.is_some()) {
            Vec<JsString> names;
            for (const auto &entry : *module->host_exports)
                names.push(JsString(entry.name));
            return Ok(rstd::move(names));
        }
        if (module->json_document.is_some()) {
            Vec<JsString> names;
            names.push(JsString::from_utf8("default"_str));
            return Ok(rstd::move(names));
        }
        const auto &script = *module->script;
        Vec<JsString> names;
        for (const auto &entry : script.export_entries())
            if (entry.kind != ExportKind::Star)
                append_unique(names, entry.export_name);
        for (const auto &entry : script.export_entries()) {
            if (entry.kind != ExportKind::Star)
                continue;
            auto target = rstd_try(dependency(id, *entry.request));
            auto inherited = rstd_try(exported_names(target, visited));
            for (const auto &name : inherited)
                if (name != JsString::from_utf8("default"_str))
                    append_unique(names, name);
        }
        return Ok(rstd::move(names));
    }
    auto resolve(ModuleId id, const JsString &name, Vec<Visit> &visited) const
        -> Result<ExportResolution, Diagnostic> {
        for (const auto &current : visited)
            if (current.module == id && current.name == name)
                return Ok(ExportResolution::Missing());
        visited.push(Visit{id, JsString(name)});
        const auto *module = rstd_try(node(id));
        if (module->host_exports.is_some()) {
            for (const auto &entry : *module->host_exports)
                if (entry.name == name)
                    return Ok(ExportResolution::Binding(id, JsString(name)));
            return Ok(ExportResolution::Missing());
        }
        if (module->json_document.is_some())
            return name == JsString::from_utf8("default"_str)
                       ? Ok(ExportResolution::Binding(id, JsString(name)))
                       : Ok(ExportResolution::Missing());
        const auto &script = *module->script;
        for (const auto &entry : script.export_entries()) {
            if (entry.export_name != name ||
                (entry.kind != ExportKind::Local && entry.kind != ExportKind::DefaultExpression))
                continue;
            for (const auto &import : script.import_entries()) {
                if (import.local_name != entry.local_name)
                    continue;
                if (import.kind == ImportNameKind::Namespace)
                    return Ok(
                        ExportResolution::Namespace(rstd_try(dependency(id, import.request))));
                return resolve(rstd_try(dependency(id, import.request)), import.import_name,
                               visited);
            }
            return Ok(ExportResolution::Binding(id, JsString(entry.local_name)));
        }
        for (const auto &entry : script.export_entries()) {
            if (entry.export_name != name)
                continue;
            if (entry.kind == ExportKind::Namespace)
                return Ok(ExportResolution::Namespace(rstd_try(dependency(id, *entry.request))));
            if (entry.kind == ExportKind::Indirect)
                return resolve(rstd_try(dependency(id, *entry.request)), entry.import_name,
                               visited);
        }
        if (name == JsString::from_utf8("default"_str))
            return Ok(ExportResolution::Missing());
        Option<ExportResolution> star;
        for (const auto &entry : script.export_entries()) {
            if (entry.kind != ExportKind::Star)
                continue;
            auto candidate =
                rstd_try(resolve(rstd_try(dependency(id, *entry.request)), name, visited));
            if (candidate.is_Ambiguous())
                return Ok(ExportResolution::Ambiguous());
            if (candidate.is_Missing())
                continue;
            if (star.is_none()) {
                star = Some(rstd::move(candidate));
                continue;
            }
            bool same = candidate.tag() == star->tag();
            if (same && candidate.is_Binding())
                same = candidate.as_Binding().module == star->as_Binding().module &&
                       candidate.as_Binding().name == star->as_Binding().name;
            else if (same && candidate.is_Namespace())
                same = candidate.as_Namespace().module == star->as_Namespace().module;
            if (!same)
                return Ok(ExportResolution::Ambiguous());
        }
        return star.is_some() ? Ok(rstd::move(*star)) : Ok(ExportResolution::Missing());
    }

  public:
    ModuleGraph() = default;
    ModuleGraph(const ModuleGraph &) = delete;
    ModuleGraph(ModuleGraph &&) = delete;
    auto operator=(const ModuleGraph &) -> ModuleGraph & = delete;
    auto operator=(ModuleGraph &&) -> ModuleGraph & = delete;

    auto add(Script script) -> Result<ModuleId, Diagnostic> {
        if (!script.is_module())
            return Err(host_error("expected a module parse result"_str));
        Vec<Option<ModuleId>> dependencies;
        for (usize request{}; request < script.module_requests().len(); ++request)
            dependencies.push(None<ModuleId>());
        auto id = ModuleId{this, nodes_.len()};
        nodes_.push(
            Node{Some(rstd::move(script)), None<json::Document>(), rstd::move(dependencies)});
        return Ok(id);
    }
    auto add_json(const JsString &source) -> Result<ModuleId, Diagnostic> {
        auto parsed = json::parse_text(source);
        if (parsed.is_err()) {
            auto error = parsed.unwrap_err();
            return Err(
                Diagnostic{error.kind == json::ErrorKind::Limit ? DiagnosticKind::ResourceLimit
                                                                : DiagnosticKind::SyntaxError,
                           {},
                           error.kind == json::ErrorKind::Limit ? "JSON text limit exceeded"_str
                                                                : "invalid JSON module"_str});
        }
        auto id = ModuleId{this, nodes_.len()};
        nodes_.push(Node{None<Script>(), Some(parsed.unwrap()), {}});
        return Ok(id);
    }
    auto add_host(Vec<HostModuleExport> exports) -> Result<ModuleId, Diagnostic> {
        for (usize i{}; i < exports.len(); ++i) {
            for (usize j{}; j < i; ++j)
                if (exports[i].name == exports[j].name)
                    return Err(host_error("duplicate host module export"_str));
        }
        auto id = ModuleId{this, nodes_.len()};
        nodes_.push(Node{None<Script>(), None<json::Document>(), {}, Some(rstd::move(exports))});
        return Ok(id);
    }
    auto is_host(ModuleId id) const -> Result<bool, Diagnostic> {
        return Ok(rstd_try(node(id))->host_exports.is_some());
    }
    auto host_exports(ModuleId id) const -> Result<slice<HostModuleExport>, Diagnostic> {
        const auto *module = rstd_try(node(id));
        if (module->host_exports.is_none())
            return Err(host_error("module is not a host module"_str));
        return Ok(module->host_exports->as_slice());
    }
    auto connect(ModuleId source, usize request, ModuleId target)
        -> Result<rstd::empty, Diagnostic> {
        rstd_try(node(target));
        const auto *record = rstd_try(node(source));
        if (request >= record->dependencies.len())
            return Err(host_error("invalid module request"_str));
        auto &slot = nodes_[source.index].dependencies[request];
        if (slot.is_some() && *slot != target)
            return Err(host_error("module request has a different target"_str));
        slot = Some(target);
        return Ok(rstd::empty{});
    }
    auto script(ModuleId id) const -> Result<Script, Diagnostic> {
        const auto *module = rstd_try(node(id));
        if (module->script.is_none())
            return Err(host_error("module has no source text script"_str));
        return Ok(Script(*module->script));
    }
    auto is_json(ModuleId id) const -> Result<bool, Diagnostic> {
        return Ok(rstd_try(node(id))->json_document.is_some());
    }
    auto json_document(ModuleId id) const -> Result<const json::Document *, Diagnostic> {
        const auto *module = rstd_try(node(id));
        if (module->json_document.is_none())
            return Err(host_error("module is not JSON"_str));
        return Ok(&*module->json_document);
    }
    auto request_count(ModuleId id) const -> Result<usize, Diagnostic> {
        return Ok(rstd_try(node(id))->dependencies.len());
    }
    auto requested(ModuleId id, usize request) const -> Result<ModuleId, Diagnostic> {
        return dependency(id, request);
    }
    auto get_exported_names(ModuleId id) const -> Result<Vec<JsString>, Diagnostic> {
        Vec<ModuleId> visited;
        return exported_names(id, visited);
    }
    auto resolve_export(ModuleId id, const JsString &name) const
        -> Result<ExportResolution, Diagnostic> {
        Vec<Visit> visited;
        return resolve(id, name, visited);
    }
    auto validate(ModuleId root) const -> Result<rstd::empty, Diagnostic> {
        Vec<ModuleId> roots;
        roots.push(ModuleId(root));
        auto visited = ligraph::DenseVisitMap(nodes_.len());
        auto work = rstd_try(ligraph::dfs(
            traversal(), roots.as_slice(),
            [visited = rstd::move(visited)](ModuleId id) mutable { return visited(id.index); }));
        while (auto next = work.next()) {
            auto id = rstd_try(rstd::move(*next));
            const auto *module = rstd_try(node(id));
            if (module->json_document.is_some() || module->host_exports.is_some())
                continue;
            const auto &source = *module->script;
            for (const auto &import : source.import_entries()) {
                if (import.kind == ImportNameKind::Namespace)
                    continue;
                auto resolution = rstd_try(
                    resolve_export(rstd_try(dependency(id, import.request)), import.import_name));
                if (resolution.is_Missing() || resolution.is_Ambiguous())
                    return Err(Diagnostic{
                        DiagnosticKind::SyntaxError, {}, "unresolvable module import"_str});
            }
            for (const auto &entry : source.export_entries()) {
                if (entry.kind != ExportKind::Indirect)
                    continue;
                auto resolution = rstd_try(resolve_export(id, entry.export_name));
                if (resolution.is_Missing() || resolution.is_Ambiguous())
                    return Err(Diagnostic{
                        DiagnosticKind::SyntaxError, {}, "unresolvable module export"_str});
            }
        }
        return Ok(rstd::empty{});
    }
};

} // namespace vecjs
