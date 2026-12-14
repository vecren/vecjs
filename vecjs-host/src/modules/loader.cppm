module;
#include <rstd/macro.hpp>

export module vecjs.host:modules.loader;

import vecjs;
import :io;

using namespace rstd::prelude;
using namespace rstd::literals;
using namespace vecjs;
using rstd::path::Path;
using rstd::path::PathBuf;

export namespace vecjs::host {
struct ModuleLoadFailure {
    Diagnostic diagnostic;
};

class FileModuleLoader {
    struct File {
        JsString path;
        ModuleId id;
        bool json{};
    };

    struct LoadedRequest {
        Script referrer;
        ModuleRequest request;
        ModuleId module;
    };
    Vec<LoadedRequest> loaded_;
    struct RecordedRequest {
        ScriptOrModule referrer;
        ModuleRequest request;
        ModuleId module;
    };
    Vec<RecordedRequest> recorded_;
    struct RealmRequest {
        RealmId referrer;
        ModuleRequest request;
        ModuleId module;
    };
    Vec<RealmRequest> realm_requests_;
    ModuleGraph graph_;
    Vec<File> files_;
    struct Builtin {
        JsString specifier;
        ModuleId module;
    };
    Vec<Builtin> builtins_;
    JsString root_;
    String jsx_runtime_;
    Option<Script> script_root_;
    JsString script_path_;
    usize expanded_{};

    static auto host_error(ref<str> message) -> Diagnostic {
        return {DiagnosticKind::HostError, {}, message};
    }
    static auto canonical(ref<Path> path) -> Option<JsString> {
        auto resolved = rstd::fs::canonicalize(path);
        if (resolved.is_err())
            return None<JsString>();
        auto buffer = resolved.unwrap();
        auto text = buffer.as_path().to_str();
        if (text.is_none())
            return None<JsString>();
        return Some(JsString::from_utf8(*text));
    }
    auto inside_root(const JsString &path) const -> bool {
        auto path_bytes = path.to_utf8_lossy();
        auto root_bytes = root_.to_utf8_lossy();
        auto candidate = ref<Path>(path_bytes.as_str());
        auto root = ref<Path>(root_bytes.as_str());
        return candidate.starts_with(root) && !(candidate == root);
    }
    auto requested_path(const JsString &referrer, const JsString &specifier) const
        -> Result<JsString, Diagnostic> {
        if (!specifier.is_well_formed())
            return Err(host_error("module specifier is not well formed"_str));
        auto utf8 = specifier.to_utf8_lossy();
        auto name = utf8.as_str();
        if (!name.starts_with("./"_str) && !name.starts_with("../"_str))
            return Err(Diagnostic{DiagnosticKind::UnsupportedFeature,
                                  {},
                                  "only relative JavaScript module requests are supported"_str});
        for (auto unit : specifier.units())
            if (unit == u16(0))
                return Err(host_error("module specifier contains NUL"_str));
        auto path = referrer.to_utf8_lossy();
        auto parent = ref<Path>(path.as_str()).parent().unwrap();
        auto joined = PathBuf::from(parent).join(ref<Path>(name));
        auto resolved = canonical(joined.as_path());
        if (resolved.is_none())
            return Err(host_error("module request could not be resolved"_str));
        if (!inside_root(*resolved))
            return Err(host_error("module request leaves the module root"_str));
        return Ok(rstd::move(*resolved));
    }
    static auto request_is_json(slice<ModuleAttribute> attributes) -> Result<bool, Diagnostic> {
        bool json = false;
        for (const auto &attribute : attributes) {
            if (attribute.key != JsString::from_utf8("type"_str))
                return Err(Diagnostic{DiagnosticKind::UnsupportedFeature,
                                      {},
                                      "unsupported module import attribute"_str});
            if (attribute.value != JsString::from_utf8("json"_str))
                return Err(host_error("unsupported module type"_str));
            json = true;
        }
        return Ok(json);
    }
    auto known_file(const JsString &path, bool json) const -> Option<ModuleId> {
        for (const auto &file : files_)
            if (file.path == path && file.json == json)
                return Some(ModuleId(file.id));
        return None<ModuleId>();
    }
    auto load_file(JsString path, bool json) -> Result<ModuleId, ModuleLoadFailure> {
        if (auto known = known_file(path, json); known.is_some())
            return Ok(*known);
        auto native_path = path.to_utf8_lossy();
        auto loaded = load_source(ref<Path>(native_path.as_str()));
        if (loaded.is_err())
            return Err(ModuleLoadFailure{host_error("module source could not be loaded"_str)});
        auto source = loaded.unwrap();
        Result<ModuleId, Diagnostic> added = Err(host_error("module loading failed"_str));
        if (json)
            added = graph_.add_json(source.text());
        else {
            auto options = file_parse_options(source.name(), jsx_runtime_.as_str());
            auto parsed = parse_module(rstd::move(source), options);
            if (parsed.is_err())
                return Err(ModuleLoadFailure{parsed.unwrap_err()});
            added = graph_.add(parsed.unwrap());
        }
        if (added.is_err())
            return Err(ModuleLoadFailure{added.unwrap_err()});
        auto id = added.unwrap();
        files_.push(File{rstd::move(path), id, json});
        return Ok(id);
    }
    auto load_at_path(const JsString &referrer_path, const JsString &specifier,
                      slice<ModuleAttribute> attributes) -> Result<ModuleId, ModuleLoadFailure> {
        if (auto known = builtin(specifier); known.is_some()) {
            if (!attributes.is_empty())
                return Err(ModuleLoadFailure{
                    host_error("builtin module attributes are not supported"_str)});
            return Ok(*known);
        }
        if (builtin(referrer_path).is_some())
            return Err(ModuleLoadFailure{
                host_error("builtin modules may only import registered modules"_str)});
        auto json = request_is_json(attributes);
        if (json.is_err())
            return Err(ModuleLoadFailure{json.unwrap_err()});
        auto path = requested_path(referrer_path, specifier);
        if (path.is_err())
            return Err(ModuleLoadFailure{path.unwrap_err()});
        return load_file(path.unwrap(), json.unwrap());
    }
    auto builtin(const JsString &specifier) const -> Option<ModuleId> {
        for (const auto &entry : builtins_)
            if (entry.specifier == specifier)
                return Some(ModuleId(entry.module));
        return None<ModuleId>();
    }
    auto validate_builtin(const JsString &specifier) const -> Result<rstd::empty, Diagnostic> {
        auto name = specifier.to_utf8_lossy();
        if (!specifier.is_well_formed() || name.as_str().is_empty() ||
            name.as_str().starts_with("."_str) || name.as_str().starts_with("/"_str))
            return Err(host_error("invalid builtin module specifier"_str));
        for (auto unit : specifier.units())
            if (unit == u16())
                return Err(host_error("builtin module specifier contains NUL"_str));
        if (builtin(specifier).is_some())
            return Err(host_error("builtin module is already registered"_str));
        return Ok(rstd::empty{});
    }
    static auto own_request(const JsString &specifier, slice<ModuleAttribute> attributes)
        -> ModuleRequest {
        Vec<ModuleAttribute> owned;
        for (const auto &attribute : attributes)
            owned.push(ModuleAttribute{JsString(attribute.key), JsString(attribute.value)});
        return {JsString(specifier), rstd::move(owned)};
    }
    auto load_for(const Script &referrer, const JsString &referrer_path, const JsString &specifier,
                  slice<ModuleAttribute> attributes) -> Result<ModuleId, ModuleLoadFailure> {
        for (const auto &loaded : loaded_)
            if (loaded.referrer.same_identity(referrer) &&
                loaded.request.matches(specifier, attributes))
                return Ok(loaded.module);
        auto module = rstd_try(load_at_path(referrer_path, specifier, attributes));
        loaded_.push(LoadedRequest{Script(referrer), own_request(specifier, attributes), module});
        return Ok(module);
    }
    auto referrer_path(const Script &referrer) const -> Option<JsString> {
        if (script_root_.is_some() && script_root_->same_identity(referrer))
            return Some(JsString(script_path_));
        for (const auto &file : files_)
            if (!file.json && graph_.script(file.id).unwrap().same_identity(referrer))
                return Some(JsString(file.path));
        return None<JsString>();
    }
    auto expand() -> Result<rstd::empty, ModuleLoadFailure> {
        while (expanded_ < files_.len()) {
            auto index = expanded_;
            if (files_[index].json) {
                ++expanded_;
                continue;
            }
            auto source = graph_.script(files_[index].id).unwrap();
            for (usize request{}; request < source.module_requests().len(); ++request) {
                const auto &item = source.module_requests()[request];
                auto target = rstd_try(load_for(source, files_[index].path, item.specifier,
                                                item.attributes.as_slice()));
                auto connected = graph_.connect(files_[index].id, request, target);
                if (connected.is_err())
                    return Err(ModuleLoadFailure{connected.unwrap_err()});
            }
            ++expanded_;
        }
        return Ok(rstd::empty{});
    }

  public:
    explicit FileModuleLoader(JsString root, ref<str> jsx_runtime = ""_str)
        : root_(rstd::move(root)), jsx_runtime_(String::make(jsx_runtime)) {}
    FileModuleLoader(const FileModuleLoader &) = delete;
    FileModuleLoader(FileModuleLoader &&) = delete;
    auto graph() const -> const ModuleGraph & { return graph_; }
    auto register_builtin(JsString specifier, Script script) -> Result<ModuleId, Diagnostic> {
        rstd_try(validate_builtin(specifier));
        auto module = rstd_try(graph_.add(rstd::move(script)));
        files_.push(File{JsString(specifier), module, false});
        builtins_.push(Builtin{rstd::move(specifier), module});
        return Ok(module);
    }
    auto register_builtin(JsString specifier, Vec<HostModuleExport> exports)
        -> Result<ModuleId, Diagnostic> {
        rstd_try(validate_builtin(specifier));
        auto module = rstd_try(graph_.add_host(rstd::move(exports)));
        builtins_.push(Builtin{rstd::move(specifier), module});
        return Ok(module);
    }
    static auto canonical_path(ref<Path> path) -> Option<JsString> { return canonical(path); }
    static auto canonical_directory(ref<Path> path) -> Option<JsString> {
        auto metadata = rstd::fs::metadata(path);
        if (metadata.is_err() || !metadata.unwrap().is_dir())
            return None<JsString>();
        return canonical(path);
    }
    static auto parent_directory(const JsString &path) -> JsString {
        auto native_path = path.to_utf8_lossy();
        auto parent = ref<Path>(native_path.as_str()).parent().unwrap_or(ref<Path>("/"_str));
        return JsString::from_utf8(parent.to_str().unwrap());
    }
    static auto inline_path(const JsString &root) -> JsString {
        return root.concat(JsString::from_utf8("/<eval>"_str));
    }
    void set_script_root(JsString path, Script script) {
        script_path_ = rstd::move(path);
        script_root_ = Some(rstd::move(script));
    }

    auto load(JsString root_path, Script script) -> Result<ModuleId, ModuleLoadFailure> {
        if (!inside_root(root_path))
            return Err(
                ModuleLoadFailure{host_error("entry module is outside the module root"_str)});
        if (auto known = known_file(root_path, false); known.is_some())
            return Ok(*known);
        auto root = graph_.add(rstd::move(script));
        if (root.is_err())
            return Err(ModuleLoadFailure{root.unwrap_err()});
        auto root_id = root.unwrap();
        files_.push(File{rstd::move(root_path), root_id, false});
        rstd_try(expand());
        return Ok(root_id);
    }
    auto load_entry(ref<Path> path) -> Result<ModuleId, ModuleLoadFailure> {
        auto resolved = canonical(path);
        if (resolved.is_none() || !inside_root(*resolved))
            return Err(
                ModuleLoadFailure{host_error("entry module is outside the module root"_str)});
        auto module = rstd_try(load_file(rstd::move(*resolved), false));
        rstd_try(expand());
        return Ok(module);
    }
    auto load_request(const Script &referrer, const JsString &specifier,
                      slice<ModuleAttribute> attributes) -> Result<ModuleId, ModuleLoadFailure> {
        auto source_path = referrer_path(referrer);
        if (source_path.is_none())
            return Err(ModuleLoadFailure{host_error("module referrer is not registered"_str)});
        auto target = rstd_try(load_for(referrer, *source_path, specifier, attributes));
        rstd_try(expand());
        return Ok(target);
    }
    auto load_request(const ScriptOrModule &referrer, const JsString &specifier,
                      slice<ModuleAttribute> attributes) -> Result<ModuleId, ModuleLoadFailure> {
        for (const auto &loaded : recorded_)
            if (loaded.referrer.same_identity(referrer) &&
                loaded.request.matches(specifier, attributes)) {
                rstd_try(expand());
                return Ok(loaded.module);
            }
        auto source_path = referrer_path(referrer.script());
        if (source_path.is_none())
            return Err(ModuleLoadFailure{host_error("module referrer is not registered"_str)});
        auto module = referrer.script().is_module()
                          ? load_for(referrer.script(), *source_path, specifier, attributes)
                          : load_at_path(*source_path, specifier, attributes);
        auto target = rstd_try(rstd::move(module));
        recorded_.push(
            RecordedRequest{ScriptOrModule(referrer), own_request(specifier, attributes), target});
        rstd_try(expand());
        return Ok(target);
    }
    auto load_request(RealmId referrer, const JsString &specifier,
                      slice<ModuleAttribute> attributes) -> Result<ModuleId, ModuleLoadFailure> {
        for (const auto &loaded : realm_requests_)
            if (loaded.referrer == referrer && loaded.request.matches(specifier, attributes)) {
                rstd_try(expand());
                return Ok(loaded.module);
            }
        auto target = rstd_try(load_at_path(inline_path(root_), specifier, attributes));
        realm_requests_.push(RealmRequest{referrer, own_request(specifier, attributes), target});
        rstd_try(expand());
        return Ok(target);
    }
};
} // namespace vecjs::host
