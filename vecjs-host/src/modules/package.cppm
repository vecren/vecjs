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
};

struct BuildOptions {
    ref<str> jsx_runtime{};
    slice<JsString> external{};
    ModuleResolver resolver{};
};

auto build_package(ref<Path> entry, ref<Path> root, BuildOptions options = {})
    -> Result<String, String>;

inline auto is_module_package(ref<Path> path) -> bool {
    auto name = path.to_str();
    return name && name->ends_with(".vjs"_str);
}

} // namespace vecjs::host
