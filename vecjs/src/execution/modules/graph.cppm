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

class ModuleData {
    RSTD_ENUM(ModuleData, (Text, (JsString value;)), (Bytes, (Vec<u8> value;)),
              (SourceObject, (Root value;)))
};

class ModuleGraph {
    struct Dependency {
        Option<ModuleId> target;
        bool deferred{};
    };
    struct Node {
        Option<Script> script;
        Option<json::Document> json_document;
        Vec<Dependency> dependencies;
        Option<Vec<HostModuleExport>> host_exports;
        Option<ModuleData> data;
    };
    struct Visit {
        ModuleId module;
        JsString name;
    };
    struct Lookup {
        Vec<Visit> visited;
        bool unconnected{};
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
    auto edge(ModuleId id, usize request) const -> Result<const Dependency *, Diagnostic> {
        const auto *source = rstd_try(node(id));
        if (request >= source->dependencies.len())
            return Err(host_error("invalid module request"_str));
        return Ok(&source->dependencies[request]);
    }
    auto dependency(ModuleId id, usize request, Lookup *lookup = nullptr) const
        -> Result<ModuleId, Diagnostic> {
        const auto &target = rstd_try(edge(id, request))->target;
        if (!target) {
            if (lookup)
                lookup->unconnected = true;
            return Err(host_error("module request is not connected"_str));
        }
        return Ok(*target);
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
        if (module->json_document.is_some() || module->data.is_some()) {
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
    auto resolve(ModuleId id, const JsString &name, Lookup &lookup) const
        -> Result<ExportResolution, Diagnostic> {
        for (const auto &current : lookup.visited)
            if (current.module == id && current.name == name)
                return Ok(ExportResolution::Missing());
        lookup.visited.push(Visit{id, JsString(name)});
        const auto *module = rstd_try(node(id));
        if (module->host_exports.is_some()) {
            for (const auto &entry : *module->host_exports)
                if (entry.name == name)
                    return Ok(ExportResolution::Binding(id, JsString(name)));
            return Ok(ExportResolution::Missing());
        }
        if (module->json_document.is_some() || module->data.is_some())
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
                if (script.module_requests()[import.request].phase == ImportPhase::Defer)
                    return Ok(ExportResolution::Binding(id, JsString(import.local_name)));
                if (import.kind == ImportNameKind::Namespace)
                    return Ok(ExportResolution::Namespace(
                        rstd_try(dependency(id, import.request, &lookup))));
                return resolve(rstd_try(dependency(id, import.request, &lookup)),
                               import.import_name, lookup);
            }
            return Ok(ExportResolution::Binding(id, JsString(entry.local_name)));
        }
        for (const auto &entry : script.export_entries()) {
            if (entry.export_name != name)
                continue;
            if (entry.kind == ExportKind::Namespace)
                return Ok(
                    ExportResolution::Namespace(rstd_try(dependency(id, *entry.request, &lookup))));
            if (entry.kind == ExportKind::Indirect)
                return resolve(rstd_try(dependency(id, *entry.request, &lookup)), entry.import_name,
                               lookup);
        }
        if (name == JsString::from_utf8("default"_str))
            return Ok(ExportResolution::Missing());
        Option<ExportResolution> star;
        for (const auto &entry : script.export_entries()) {
            if (entry.kind != ExportKind::Star)
                continue;
            auto candidate =
                rstd_try(resolve(rstd_try(dependency(id, *entry.request, &lookup)), name, lookup));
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

    auto validate_bindings(ModuleId id, bool allow_unconnected) const
        -> Result<rstd::empty, Diagnostic> {
        const auto *module = rstd_try(node(id));
        if (!module->script)
            return Ok(rstd::empty{});
        const auto &script = *module->script;
        auto check = [&](ModuleId target, const JsString &name, usize request,
                         ref<str> message) -> Result<rstd::empty, Diagnostic> {
            Lookup lookup;
            auto result = resolve(target, name, lookup);
            if (!result) {
                if (allow_unconnected && lookup.unconnected)
                    return Ok(rstd::empty{});
                return Err(result.unwrap_err());
            }
            if (result->is_Missing() || result->is_Ambiguous()) {
                Diagnostic error{DiagnosticKind::SyntaxError,
                                 script.module_requests()[request].span, message};
                error.set_source(script.source());
                return Err(rstd::move(error));
            }
            return Ok(rstd::empty{});
        };
        for (const auto &import : script.import_entries()) {
            if (script.module_requests()[import.request].phase == ImportPhase::Source &&
                module->dependencies[import.request].target) {
                auto source = module_source(*module->dependencies[import.request].target);
                if (!source) {
                    auto error = source.unwrap_err();
                    error.span = script.module_requests()[import.request].span;
                    error.set_source(script.source());
                    return Err(rstd::move(error));
                }
            }
            if (import.kind == ImportNameKind::Namespace)
                continue;
            if (allow_unconnected && !module->dependencies[import.request].target)
                continue;
            auto target = rstd_try(dependency(id, import.request));
            rstd_try(check(target, import.import_name, import.request,
                           "unresolvable module import"_str));
        }
        for (const auto &entry : script.export_entries())
            if (entry.kind == ExportKind::Indirect)
                rstd_try(
                    check(id, entry.export_name, *entry.request, "unresolvable module export"_str));
        return Ok(rstd::empty{});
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
        Vec<Dependency> dependencies;
        for (usize request{}; request < script.module_requests().len(); ++request)
            dependencies.push(Dependency{});
        auto id = ModuleId{this, nodes_.len()};
        nodes_.push(
            Node{Some(rstd::move(script)), None<json::Document>(), rstd::move(dependencies)});
        return Ok(id);
    }
    auto add_json(const Source &source) -> Result<ModuleId, Diagnostic> {
        auto parsed = json::parse_text(source.text());
        if (parsed.is_err()) {
            auto error = parsed.unwrap_err();
            bool limit = error.kind == json::ErrorKind::Limit;
            Diagnostic failure{limit ? DiagnosticKind::ResourceLimit : DiagnosticKind::SyntaxError,
                               {error.offset, error.offset},
                               limit ? "JSON text limit exceeded"_str : "invalid JSON module"_str};
            failure.set_source(source);
            return Err(rstd::move(failure));
        }
        auto id = ModuleId{this, nodes_.len()};
        nodes_.push(Node{None<Script>(), Some(parsed.unwrap()), {}});
        return Ok(id);
    }
    auto add_json(const JsString &source) -> Result<ModuleId, Diagnostic> {
        return add_json(Source(source));
    }
    auto add_data(ModuleData value) -> ModuleId {
        auto id = ModuleId{this, nodes_.len()};
        nodes_.push(Node{None<Script>(), None<json::Document>(), {}, {}, Some(rstd::move(value))});
        return id;
    }
    auto data(ModuleId id) const -> Result<const ModuleData *, Diagnostic> {
        const auto *module = rstd_try(node(id));
        return Ok(module->data ? &*module->data : static_cast<const ModuleData *>(nullptr));
    }
    auto module_source(ModuleId id) const -> Result<Value, Diagnostic> {
        const auto *value = rstd_try(data(id));
        if (!value || !value->is_SourceObject())
            return Err(Diagnostic{DiagnosticKind::SyntaxError,
                                  {},
                                  "requested module has no source representation"_str});
        return Ok(value->as_SourceObject().value.value());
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
        rstd_try(edge(source, request));
        auto &slot = nodes_[source.index].dependencies[request].target;
        if (slot.is_some() && *slot != target)
            return Err(host_error("module request has a different target"_str));
        slot = Some(target);
        return Ok(rstd::empty{});
    }
    auto defer(ModuleId source, usize request) -> Result<rstd::empty, Diagnostic> {
        rstd_try(edge(source, request));
        const auto &script = *nodes_[source.index].script;
        if (!script.module_requests()[request].namespace_only)
            return Err(host_error("only namespace imports can be deferred"_str));
        for (const auto &entry : script.export_entries()) {
            if (entry.kind != ExportKind::Local)
                continue;
            for (const auto &binding : script.import_entries())
                if (binding.request == request && binding.local_name == entry.local_name)
                    return Err(host_error("cannot defer a re-exported namespace"_str));
        }
        nodes_[source.index].dependencies[request].deferred = true;
        return Ok(rstd::empty{});
    }
    auto is_deferred(ModuleId source, usize request) const -> Result<bool, Diagnostic> {
        return Ok(rstd_try(edge(source, request))->deferred);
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
        Lookup lookup;
        return resolve(id, name, lookup);
    }
    // Build graphs may leave requests to host-provided modules disconnected.
    auto validate_available_bindings() const -> Result<rstd::empty, Diagnostic> {
        for (usize index{}; index < nodes_.len(); ++index)
            rstd_try(validate_bindings(ModuleId{this, index}, true));
        return Ok(rstd::empty{});
    }
    auto validate(ModuleId root) const -> Result<rstd::empty, Diagnostic> {
        struct Frame {
            ModuleId id;
            usize request{};
        };
        rstd_try(node(root));
        ligraph::DenseVisitMap visited(nodes_.len());
        Vec<Frame> stack;
        Vec<ModuleId> order;
        visited(root.index);
        stack.push({root});
        while (!stack.is_empty()) {
            auto &frame = stack[stack.len() - usize(1)];
            if (frame.request == nodes_[frame.id.index].dependencies.len()) {
                order.push(ModuleId(frame.id));
                stack.pop();
                continue;
            }
            auto child = rstd_try(dependency(frame.id, frame.request++));
            if (visited(child.index))
                stack.push({child});
        }
        // Check every edge before resolving bindings in dependency-first source order.
        for (auto id : order)
            rstd_try(validate_bindings(id, false));
        return Ok(rstd::empty{});
    }
};

} // namespace vecjs
