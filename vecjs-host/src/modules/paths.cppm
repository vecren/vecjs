export module vecjs.host:modules.paths;

import vecjs;
import :modules.package;
import :modules.commonjs_paths;

using namespace rstd::prelude;
using namespace rstd::literals;
using rstd::path::Path;
using rstd::path::PathBuf;

namespace vecjs::host::detail {
struct ModulePaths {
    JsString root_;
    explicit ModulePaths(JsString root) : root_(rstd::move(root)) {}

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
    auto requested_path(const JsString &referrer, const JsString &specifier,
                        BuildInputs *inputs = nullptr) const -> Result<JsString, Diagnostic> {
        if (!specifier.is_well_formed())
            return Err(host_error("module specifier is not well formed"_str));
        auto utf8 = specifier.to_utf8_lossy();
        auto name = utf8.as_str();
        if (!name.starts_with("./"_str) && !name.starts_with("../"_str)) {
            auto root = root_.to_utf8_lossy();
            auto importer = referrer.to_utf8_lossy();
            auto target =
                packages::reference(ref<Path>(root.as_str()), ref<Path>(importer.as_str()), name,
                                    false, nullptr, inputs);
            if (!target)
                return Err(host_error("invalid package import or self-reference"_str));
            if (target->local)
                return Ok(JsString::from_utf8(target->local->as_path().to_str().unwrap()));
            return Err(Diagnostic{DiagnosticKind::UnsupportedFeature,
                                  {},
                                  "only relative JavaScript module requests are supported"_str});
        }
        for (auto unit : specifier.units())
            if (unit == u16(0))
                return Err(host_error("module specifier contains NUL"_str));
        auto path = referrer.to_utf8_lossy();
        auto parent = ref<Path>(path.as_str()).parent().unwrap();
        auto joined = PathBuf::from(parent).join(ref<Path>(name));
        auto resolved = canonical(joined.as_path());
        if (resolved.is_none()) {
            if (inputs) {
                auto directory = joined.as_path().parent();
                while (directory) {
                    if (auto existing = canonical(*directory)) {
                        if (*existing == root_ || inside_root(*existing))
                            inputs->track(ref<Path>(existing->to_utf8_lossy().as_str()));
                        break;
                    }
                    directory = directory->parent();
                }
            }
            return Err(host_error("module request could not be resolved"_str));
        }
        if (!inside_root(*resolved))
            return Err(host_error("module request leaves the module root"_str));
        if (inputs)
            inputs->track(joined.as_path());
        return Ok(rstd::move(*resolved));
    }
    enum class ModuleType { JavaScript, Json, Text, Bytes };
    static auto request_type(slice<ModuleAttribute> attributes) -> Result<ModuleType, Diagnostic> {
        if (attributes.is_empty())
            return Ok(ModuleType::JavaScript);
        if (attributes.len() != usize(1) || !attributes[usize()].key.equals_ascii("type"_str))
            return Err(Diagnostic{
                DiagnosticKind::SyntaxError, {}, "unsupported module import attribute"_str});
        const auto &type = attributes[usize()].value;
        if (type.equals_ascii("json"_str))
            return Ok(ModuleType::Json);
        if (type.equals_ascii("text"_str))
            return Ok(ModuleType::Text);
        if (type.equals_ascii("bytes"_str))
            return Ok(ModuleType::Bytes);
        return Err(host_error("unsupported module type"_str));
    }
    static auto request_is_json(slice<ModuleAttribute> attributes) -> Result<bool, Diagnostic> {
        auto type = request_type(attributes);
        if (!type)
            return Err(type.unwrap_err());
        if (*type != ModuleType::JavaScript && *type != ModuleType::Json)
            return Err(host_error("text and bytes imports cannot be packaged"_str));
        return Ok(*type == ModuleType::Json);
    }
    static auto validate_builtin_name(const JsString &specifier)
        -> Result<rstd::empty, Diagnostic> {
        auto name = specifier.to_utf8_lossy();
        if (!specifier.is_well_formed() || name.as_str().is_empty() ||
            name.as_str().starts_with("."_str) || name.as_str().starts_with("/"_str))
            return Err(host_error("invalid builtin module specifier"_str));
        for (auto unit : specifier.units())
            if (unit == u16())
                return Err(host_error("builtin module specifier contains NUL"_str));
        return Ok(rstd::empty{});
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
};
} // namespace vecjs::host::detail
