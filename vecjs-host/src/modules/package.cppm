export module vecjs.host:modules.package;

import vecjs;

using namespace rstd::prelude;
using namespace rstd::literals;
using rstd::path::Path;
using rstd::path::PathBuf;

export namespace vecjs::host {

struct ModuleResolver {
    using Resolve = auto (*)(const void *, ref<Path> importer_path, ref<str> specifier)
        -> Result<PathBuf, String>;

    // Borrowed for build_package. A resolver authorizes both bare and relative requests.
    const void *context{};
    Resolve resolve{};
    Resolve resolve_require{};
    using PackageType = auto (*)(const void *, ref<Path>) -> Result<Option<bool>, String>;
    PackageType commonjs{};
};

class BuildInputs {
    struct Stamp {
        Option<rstd::time::SystemTime> modified;
        u64 length;
        bool exists;
        auto operator==(const Stamp &) const -> bool = default;
    };
    struct Input {
        PathBuf path;
        Stamp stamp;
    };
    Vec<Input> files_;
    rstd::collections::HashSet<String> paths_;

    static auto inspect(ref<Path> path) -> Stamp {
        auto info = rstd::fs::metadata(path);
        if (!info)
            return {};
        return {info->modified().ok(), info->len(), true};
    }

  public:
    void track(ref<Path> path) {
        auto text = path.to_str();
        if (!text || paths_.insert(String::make(*text)))
            files_.push({PathBuf::from(path), inspect(path)});
    }
    auto contains(ref<Path> path) const -> bool {
        if (auto input = path.to_str(); input && paths_.contains(String::make(*input)))
            return true;
        auto resolved = rstd::fs::canonicalize(path);
        if (!resolved)
            return false;
        auto text = resolved->as_path().to_str();
        return text && paths_.contains(String::make(*text));
    }
    auto changed() const -> bool {
        for (const auto &input : files_)
            if (inspect(input.path.as_path()) != input.stamp)
                return true;
        return false;
    }
};

struct BuildOptions {
    ref<str> jsx_runtime{};
    slice<JsString> external{};
    ModuleResolver resolver{};
    bool minify{}, tree_shaking{}, sourcemap{}, precompile{};
    slice<JsString> require_targets{};
    BuildInputs *inputs{};
};

auto source_map_json(SourceMap map) -> String;

enum class EntryFormat { Script, Detect, CommonJs, Module };
auto entry_format(ref<Path> path, ref<Path> root) -> EntryFormat;

struct PackageStats {
    usize parsed_scripts{};
    usize restored_scripts{};
};

auto build_snapshot(ref<Path> entry, ref<Path> root, BuildOptions options = {})
    -> Result<Vec<u8>, String>;

auto build_package(ref<Path> entry, ref<Path> root, BuildOptions options = {})
    -> Result<String, String>;

inline auto is_module_package(ref<Path> path) -> bool {
    auto name = path.to_str();
    return name && name->ends_with(".vjs"_str);
}

} // namespace vecjs::host
