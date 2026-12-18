module;
#include <rstd/macro.hpp>

export module vecjs.host:modules.loader;

import vecjs;
import :io;
import :modules.package;
import :modules.commonjs;
import :modules.paths;

using namespace rstd::prelude;
using namespace rstd::literals;
using namespace vecjs;
using rstd::path::Path;

export namespace vecjs::host {
struct ModuleLoadFailure {
    Diagnostic diagnostic;
    String detail{};
    auto report(const Source &fallback) const -> int {
        if (detail.is_empty())
            return host::report(fallback, diagnostic);
        rstd::io::eprintln("{}", detail);
        return 5;
    }
};

class FileModuleLoader : private detail::ModulePaths {
  public:
    enum class ImportMode { Detect, ModuleOnly };

  private:
    friend class ImportHostState;
    ImportMode import_mode_{ImportMode::Detect};
    using Role = detail::CommonJsRole;
    struct File {
        JsString path;
        ModuleId id;
        bool json{};
        Role role{};
        detail::CommonJsUnit cjs{};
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
    detail::CommonJsCompiler cjs_;
    Option<ModuleId> require_host_;
    Vec<File> files_;
    struct Builtin {
        JsString specifier;
        ModuleId module;
    };
    Vec<Builtin> builtins_;
    struct DataFile {
        JsString path;
        bool bytes;
        ModuleId module;
    };
    Vec<DataFile> data_files_;
    auto load_data_file(JsString path, bool bytes) -> Result<ModuleId, ModuleLoadFailure> {
        for (const auto &file : data_files_)
            if (file.path == path && file.bytes == bytes)
                return Ok(file.module);
        auto native = path.to_utf8_lossy();
        auto read = detail::read_bytes(ref<Path>(native.as_str()), usize::MAX);
        if (!read)
            return Err(ModuleLoadFailure{host_error("could not read data module"_str),
                                         read.unwrap_err().message});
        ModuleId module{};
        if (bytes)
            module = graph_.add_data(ModuleData::Bytes(read.unwrap()));
        else {
            auto text = String::from_utf8(read.unwrap());
            if (!text)
                return Err(ModuleLoadFailure{host_error("text module must be valid UTF-8"_str)});
            module = graph_.add_data(ModuleData::Text(JsString::from_utf8(text.unwrap().as_str())));
        }
        data_files_.push({rstd::move(path), bytes, module});
        return Ok(module);
    }
    struct CodeImage {
        String encoded;
        rstd::rc::Rc<Vec<u8>> bytes;
    };
    rstd::collections::HashMap<usize, CodeImage> images_;
    PackageStats package_stats_;
    BuildInputs *inputs_{};
    Option<File> package_;
    String jsx_runtime_;
    Option<Script> script_root_;
    JsString script_path_;
    usize expanded_{};

    auto load_package_file(JsString path, bool trusted) -> Result<ModuleId, ModuleLoadFailure>;
    auto decode_package(slice<u8> bytes, JsString path, bool trusted)
        -> Result<ModuleId, ModuleLoadFailure>;
    auto known_file(const JsString &path, bool json, Role role = {}) const -> Option<ModuleId> {
        for (const auto &file : files_)
            if (file.path == path && file.json == json && file.role == role)
                return Some(ModuleId(file.id));
        return None<ModuleId>();
    }
    auto load_file(JsString path, bool json, Role role = {}, bool main = false)
        -> Result<ModuleId, ModuleLoadFailure> {
        if (auto known = known_file(path, json, role); known.is_some())
            return Ok(*known);
        if (inputs_ && role != Role::Runtime)
            inputs_->track(ref<Path>(path.to_utf8_lossy().as_str()));
        detail::CommonJsUnit cjs;
        if (!json && import_mode_ == ImportMode::Detect) {
            Option<Diagnostic> failure;
            auto prepared = cjs_.prepare(path, role, main, &failure);
            if (!prepared) {
                if (failure)
                    return Err(ModuleLoadFailure{failure.unwrap()});
                auto error = host_error("module could not be loaded"_str);
                error.set_source(Source({}, path.to_utf8_lossy()));
                return Err(ModuleLoadFailure{rstd::move(error), prepared.unwrap_err()});
            }
            cjs = prepared.unwrap();
        }
        return add_file(rstd::move(path), json, role, rstd::move(cjs));
    }
    auto add_file(JsString path, bool json, Role role, detail::CommonJsUnit cjs)
        -> Result<ModuleId, ModuleLoadFailure> {
        if (cjs.esm) {
            auto id = graph_.add(Script(cjs.esm->script())).unwrap();
            files_.push(File{rstd::move(path), id, false, role});
            return Ok(id);
        }
        auto native_path = path.to_utf8_lossy();
        auto loaded = cjs ? Result<Source, int>(Ok(Source(JsString::from_utf8(cjs.code.as_str()),
                                                          native_path.clone())))
                          : load_source(ref<Path>(native_path.as_str()));
        if (loaded.is_err())
            return Err(ModuleLoadFailure{host_error("module source could not be loaded"_str)});
        auto source = loaded.unwrap();
        Result<ModuleId, Diagnostic> added = Err(host_error("module loading failed"_str));
        if (json)
            added = graph_.add_json(source);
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
        files_.push(File{rstd::move(path), id, json, role, rstd::move(cjs)});
        return Ok(id);
    }
    auto load_at_path(const JsString &referrer_path, const JsString &specifier,
                      slice<ModuleAttribute> attributes) -> Result<ModuleId, ModuleLoadFailure> {
        if (package_)
            return Err(ModuleLoadFailure{
                host_error("dynamic import is unavailable in module packages"_str)});
        if (auto known = builtin(specifier); known.is_some()) {
            if (!attributes.is_empty())
                return Err(ModuleLoadFailure{
                    host_error("builtin module attributes are not supported"_str)});
            return Ok(*known);
        }
        if (builtin(referrer_path).is_some())
            return Err(ModuleLoadFailure{
                host_error("builtin modules may only import registered modules"_str)});
        if (root_.length() == usize())
            return Err(ModuleLoadFailure{host_error("file module loading is disabled"_str)});
        auto type = request_type(attributes);
        if (!type)
            return Err(ModuleLoadFailure{type.unwrap_err()});
        auto path = requested_path(referrer_path, specifier, inputs_);
        if (path.is_err())
            return Err(ModuleLoadFailure{path.unwrap_err()});
        if (*type == ModuleType::Text || *type == ModuleType::Bytes)
            return load_data_file(path.unwrap(), *type == ModuleType::Bytes);
        return load_file(path.unwrap(), *type == ModuleType::Json);
    }
    auto builtin(const JsString &specifier) const -> Option<ModuleId> {
        for (const auto &entry : builtins_)
            if (entry.specifier == specifier)
                return Some(ModuleId(entry.module));
        return None<ModuleId>();
    }
    auto validate_builtin(const JsString &specifier) const -> Result<rstd::empty, Diagnostic> {
        rstd_try(validate_builtin_name(specifier));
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
    auto load_edge(usize index, const Script &source, const ModuleRequest &request, bool &deferred)
        -> Result<ModuleId, ModuleLoadFailure> {
        const auto &file = files_[index];
        if (!file.cjs) {
            auto result =
                load_for(source, file.path, request.specifier, request.attributes.as_slice());
            if (!result) {
                auto failure = result.unwrap_err();
                if (!failure.diagnostic.source) {
                    failure.diagnostic.span = request.span;
                    failure.diagnostic.set_source(source.source());
                }
                return Err(rstd::move(failure));
            }
            return Ok(result.unwrap());
        }
        auto edge = file.cjs.edge(request.specifier);
        deferred = edge.deferred;
        if (edge.external) {
            auto id = file.role == Role::Runtime ? require_host_ : builtin(edge.path);
            if (!id)
                return Err(ModuleLoadFailure{host_error("unregistered CommonJS host module"_str)});
            return Ok(ModuleId(*id));
        }
        return load_file(rstd::move(edge.path), edge.json, edge.role);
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
                bool deferred{};
                auto target = rstd_try(load_edge(index, source, item, deferred));
                auto connected = graph_.connect(files_[index].id, request, target);
                if (connected.is_err())
                    return Err(ModuleLoadFailure{connected.unwrap_err()});
                if (deferred) {
                    auto result = graph_.defer(files_[index].id, request);
                    if (!result)
                        return Err(ModuleLoadFailure{result.unwrap_err()});
                }
            }
            ++expanded_;
        }
        return Ok(rstd::empty{});
    }

  public:
    FileModuleLoader() : FileModuleLoader(JsString{}) {}
    FileModuleLoader(JsString root, ImportMode mode) : FileModuleLoader(rstd::move(root)) {
        import_mode_ = mode;
    }
    // inputs is borrowed until detach_inputs() or destruction.
    explicit FileModuleLoader(JsString root, ref<str> jsx_runtime = ""_str,
                              BuildInputs *inputs = nullptr)
        : ModulePaths(rstd::move(root)), cjs_(root_, {}, {}, false, {}, inputs), inputs_(inputs),
          jsx_runtime_(String::make(jsx_runtime)) {}
    void detach_inputs() {
        cjs_.detach_inputs();
        inputs_ = nullptr;
    }
    auto package_stats() const -> PackageStats { return package_stats_; }
    FileModuleLoader(const FileModuleLoader &) = delete;
    FileModuleLoader(FileModuleLoader &&) = delete;
    auto graph() const -> const ModuleGraph & { return graph_; }
    auto register_module_source(JsString specifier, Root source) -> Result<ModuleId, Diagnostic> {
        rstd_try(validate_builtin(specifier));
        if (!source.value().is_Object())
            return Err(host_error("module source must be an object"_str));
        auto module = graph_.add_data(ModuleData::SourceObject(rstd::move(source)));
        builtins_.push(Builtin{rstd::move(specifier), module});
        return Ok(module);
    }
    auto register_builtin(JsString specifier, Script script) -> Result<ModuleId, Diagnostic> {
        rstd_try(validate_builtin(specifier));
        auto module = rstd_try(graph_.add(rstd::move(script)));
        files_.push(File{JsString(specifier), module, false});
        cjs_.register_builtin(specifier);
        builtins_.push(Builtin{rstd::move(specifier), module});
        return Ok(module);
    }
    auto register_builtin(JsString specifier, Vec<HostModuleExport> exports)
        -> Result<ModuleId, Diagnostic> {
        rstd_try(validate_builtin(specifier));
        auto module = rstd_try(graph_.add_host(rstd::move(exports)));
        cjs_.register_builtin(specifier);
        builtins_.push(Builtin{rstd::move(specifier), module});
        return Ok(module);
    }
    using ModulePaths::canonical_directory;
    using ModulePaths::canonical_path;
    using ModulePaths::parent_directory;
    static auto inline_path(const JsString &root) -> JsString {
        return root.concat(JsString::from_utf8("/<eval>"_str));
    }
    void set_script_root(JsString path, Script script) {
        script_path_ = rstd::move(path);
        script_root_ = Some(rstd::move(script));
    }

    auto load(JsString root_path, Script script) -> Result<ModuleId, ModuleLoadFailure> {
        if (package_)
            return Err(ModuleLoadFailure{host_error("module package is already loaded"_str)});
        if (root_.length() == usize() || !inside_root(root_path))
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
    auto restore_bytecode(Runtime &, LinkedModuleGraph &, bool trusted = false) const -> usize;
    // Only enable trusted for authenticated build output. Snapshots can bypass parsing.
    auto load_package(slice<u8> bytes, bool trusted = false) -> Result<ModuleId, ModuleLoadFailure>;
    auto load_ambiguous_script(const JsString &path, const Source &source,
                               const Option<Script> &script)
        -> Result<Option<ModuleId>, ModuleLoadFailure> {
        if (package_ || root_.length() == usize() || !inside_root(path))
            return Err(
                ModuleLoadFailure{host_error("entry module is outside the module root"_str)});
        if (auto known = known_file(path, false))
            return Ok(Some(ModuleId(*known)));
        Option<Diagnostic> failure;
        auto prepared = cjs_.prepare_entry(path, source, script, failure);
        if (!prepared) {
            if (failure)
                return Err(ModuleLoadFailure{failure.unwrap()});
            return Err(ModuleLoadFailure{host_error("cannot inspect entry module"_str),
                                         prepared.unwrap_err()});
        }
        if (!*prepared && !prepared->esm)
            return Ok(None<ModuleId>());
        auto module = rstd_try(add_file(JsString(path), false, {}, prepared.unwrap()));
        rstd_try(expand());
        return Ok(Some(ModuleId(module)));
    }
    auto load_entry(ref<Path> path, bool trusted = false) -> Result<ModuleId, ModuleLoadFailure> {
        if (root_.length() == usize())
            return Err(ModuleLoadFailure{host_error("file module loading is disabled"_str)});
        auto resolved = canonical(path);
        if (resolved.is_none() || !inside_root(*resolved))
            return Err(
                ModuleLoadFailure{host_error("entry module is outside the module root"_str)});
        if (package_) {
            if (package_->path == *resolved)
                return Ok(ModuleId(package_->id));
            return Err(ModuleLoadFailure{host_error("module package is already loaded"_str)});
        }
        if (is_module_package(path))
            return load_package_file(rstd::move(*resolved), trusted);
        auto module = rstd_try(load_file(rstd::move(*resolved), false, {}, true));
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
