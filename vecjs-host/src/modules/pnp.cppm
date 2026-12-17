module;
#include <rstd/macro.hpp>

export module vecjs.host:modules.pnp;

import vecjs;
import :modules.package;
import :modules.commonjs_paths;

using namespace rstd::prelude;
using namespace rstd::literals;
using rstd::path::Path;
using rstd::path::PathBuf;

namespace vecjs::host::pnp {
using namespace detail::packages;

auto pair(const Document &doc, usize id) -> Result<array<usize, 2>, String> {
    const auto &node = doc.node(id);
    if (node.kind != Kind::Array || node.elements.len() != usize(2))
        return Err("expected a pair in the PnP manifest"_Str);
    return Ok(array<usize, 2>{node.elements[usize()], node.elements[usize(1)]});
}

struct Dependency {
    String name, reference;
};
struct Package {
    String name, reference;
    PathBuf root;
    Vec<Dependency> dependencies;
    Option<Document> manifest;
};

auto package(const Document &doc, const Node &info, String name, String reference, ref<Path> base)
    -> Result<Package, String> {
    auto location = field(doc, info, "packageLocation"_str);
    auto dependencies = field(doc, info, "packageDependencies"_str);
    if (!location || !dependencies || dependencies->kind != Kind::Array)
        return Err("missing PnP package location or dependencies"_Str);
    auto path = rstd_try(text(*location));
    auto relative = path.as_str();
    if (!path_syntax(relative) || !relative.ends_with("/"_str) ||
        !(relative.starts_with("./"_str) || relative.starts_with("../"_str)) ||
        (name.is_empty() && relative != "./"_str))
        return Err(rstd::format("invalid PnP package location '{}'", relative));
    auto directory = rstd::fs::canonicalize(PathBuf::from(base).join(relative).as_path());
    if (!directory)
        return Err(rstd::format("cannot resolve PnP package location '{}'", relative));
    Package result{rstd::move(name), rstd::move(reference), directory.unwrap(), {}, {}};
    for (auto id : dependencies->elements) {
        auto ids = rstd_try(pair(doc, id));
        auto key = rstd_try(text(doc.node(ids[usize()])));
        if (!package_name(key.as_str()))
            return Err(rstd::format("invalid PnP dependency name '{}'", key));
        for (const auto &previous : result.dependencies)
            if (previous.name == key)
                return Err(rstd::format("duplicate PnP dependency '{}'", key));
        auto version = rstd_try(text(doc.node(ids[usize(1)])));
        result.dependencies.push({rstd::move(key), rstd::move(version)});
    }
    return Ok(rstd::move(result));
}
} // namespace vecjs::host::pnp

export namespace vecjs::host {
class PnpResolver {
    Vec<pnp::Package> packages_;

    auto owner(ref<Path> file) const -> const pnp::Package * {
        const pnp::Package *best{};
        for (const auto &package : packages_)
            if (file.starts_with(package.root.as_path()) &&
                (!best || package.root.as_path().len() > best->root.as_path().len()))
                best = &package;
        return best;
    }

    auto lookup(const pnp::Dependency &request) const -> const pnp::Package * {
        for (const auto &package : packages_)
            if (package.name == request.name && package.reference == request.reference)
                return &package;
        return nullptr;
    }

    auto file(const pnp::Package &package, ref<Path> base, ref<str> relative) const
        -> Result<PathBuf, String> {
        auto joined = PathBuf::from(base).join(relative);
        auto target = rstd::fs::canonicalize(joined.as_path());
        if (!target)
            return Err(rstd::format("cannot resolve '{}'", joined.as_path()));
        if (owner(target->as_path()) != &package)
            return Err(rstd::format("'{}' leaves the importing package", relative));
        auto info = rstd::fs::metadata(target->as_path());
        if (!info || !info->is_file())
            return Err(rstd::format("'{}' is not a regular module file", relative));
        auto path = target->as_path().to_str();
        if (!path)
            return Err(rstd::format("invalid module path '{}'", relative));
        return Ok(target.unwrap());
    }

  public:
    static auto open(ref<Path> manifest_path, Option<ref<Path>> project_root = {},
                     BuildInputs *inputs = nullptr) -> Result<PnpResolver, String> {
        auto path = rstd::fs::canonicalize(manifest_path);
        if (!path || !path->as_path().parent())
            return Err(rstd::format("cannot locate PnP manifest '{}'", manifest_path));
        auto base = path->as_path().parent().unwrap();
        if (inputs)
            inputs->track(path->as_path());
        auto doc = rstd_try(pnp::read_document(path->as_path()));
        const auto &root = doc.node(doc.root());
        auto registry = pnp::field(doc, root, "packageRegistryData"_str);
        auto fallback = pnp::field(doc, root, "enableTopLevelFallback"_str);
        if (!registry || registry->kind != json::Kind::Array ||
            (fallback && (fallback->kind != json::Kind::Boolean || fallback->boolean)))
            return Err("expected a PnP registry without top-level fallback"_Str);
        PnpResolver resolver;
        for (auto id : registry->elements) {
            auto ids = rstd_try(pnp::pair(doc, id));
            const auto &key = doc.node(ids[usize()]);
            const auto &instances = doc.node(ids[usize(1)]);
            bool project = key.kind == json::Kind::Null;
            String name;
            if (!project) {
                name = rstd_try(pnp::text(key));
                if (!pnp::package_name(name.as_str()))
                    return Err(rstd::format("invalid PnP package name '{}'", name));
            }
            if (instances.kind != json::Kind::Array)
                return Err("expected PnP package instances"_Str);
            for (auto item : instances.elements) {
                auto tuple = rstd_try(pnp::pair(doc, item));
                const auto &ref = doc.node(tuple[usize()]);
                if (project != (ref.kind == json::Kind::Null))
                    return Err("invalid PnP package locator"_Str);
                String reference;
                if (!project)
                    reference = rstd_try(pnp::text(ref));
                auto package = rstd_try(pnp::package(doc, doc.node(tuple[usize(1)]), name.clone(),
                                                     rstd::move(reference), base));
                for (const auto &existing : resolver.packages_)
                    if (existing.root.as_path() == package.root.as_path() ||
                        (existing.name == package.name && existing.reference == package.reference))
                        return Err("duplicate PnP locator or location"_Str);
                resolver.packages_.push(rstd::move(package));
            }
        }
        auto project = resolver.lookup({{}, {}});
        if (!project)
            return Err("missing PnP top-level package"_Str);
        if (project_root) {
            auto directory = rstd::fs::canonicalize(*project_root);
            if (!directory || resolver.owner(directory->as_path()) != project)
                return Err("module root is outside the PnP project"_Str);
            auto info = rstd::fs::metadata(directory->as_path());
            if (!info || !info->is_dir())
                return Err("module root must be a directory"_Str);
            for (auto &package : resolver.packages_)
                if (&package == project)
                    package.root = directory.unwrap();
        }
        for (auto &package : resolver.packages_) {
            for (const auto &request : package.dependencies)
                if (!resolver.lookup(request))
                    return Err(rstd::format("missing PnP entry for '{}'", request.name));
            if (package.name.is_empty()) {
                package.manifest =
                    rstd_try(pnp::manifest(package.root.as_path(), package.root.as_path(), inputs));
                continue;
            }
            auto descriptor =
                rstd_try(resolver.file(package, package.root.as_path(), "package.json"_str));
            if (inputs)
                inputs->track(descriptor.as_path());
            auto document = rstd_try(pnp::read_document(descriptor.as_path()));
            auto name = pnp::field(document, document.node(document.root()), "name"_str);
            if (!name || name->kind != json::Kind::String ||
                name->string != JsString::from_utf8(package.name.as_str()))
                return Err(rstd::format("PnP package name mismatch for '{}'", package.name));
            package.manifest = Some(rstd::move(document));
        }
        return Ok(rstd::move(resolver));
    }

    auto resolve(ref<Path> importer, ref<str> specifier, bool require = false) const
        -> Result<PathBuf, String> {
        if (!pnp::path_syntax(specifier) && !specifier.starts_with("#"_str))
            return Err(rstd::format("invalid module request '{}'", specifier));
        auto path = rstd::fs::canonicalize(importer);
        auto package = path ? owner(path->as_path()) : nullptr;
        if (!package || !path->as_path().parent())
            return Err(rstd::format("unknown PnP importer '{}'", importer));
        if (specifier.starts_with("./"_str) || specifier.starts_with("../"_str)) {
            auto base = path->as_path().parent().unwrap();
            if (!require)
                return file(*package, base, specifier);
            auto candidate = rstd_try(pnp::require_path(
                package->root.as_path(), PathBuf::from(base).join(specifier).as_path()));
            return file(*package, base, candidate.as_path().to_str().unwrap());
        }
        auto ref =
            rstd_try(pnp::reference(package->root.as_path(), path->as_path(), specifier, require,
                                    package->manifest ? &*package->manifest : nullptr));
        if (ref.local)
            return file(*package, package->root.as_path(), ref.local->as_path().to_str().unwrap());
        if (!ref.external.is_empty())
            specifier = ref.external.as_str();
        for (const auto &request : package->dependencies) {
            auto tail = specifier.strip_prefix(request.name.as_str());
            if (!tail)
                continue;
            auto subpath = ""_str;
            if (!tail->is_empty()) {
                if (!tail->starts_with("/"_str))
                    continue;
                subpath = tail->strip_prefix("/"_str).unwrap();
                if (!pnp::package_path(subpath))
                    return Err(rstd::format("invalid package subpath '{}'", specifier));
            }
            auto target = lookup(request);
            if (!target || !target->manifest)
                return Err(rstd::format("missing package metadata for '{}'", request.name));
            auto entry = pnp::entry(*target->manifest, subpath, require);
            if (!entry)
                return Err(rstd::format("{}: {}", specifier, entry.unwrap_err()));
            auto base = target->root.as_path();
            if (require && !pnp::has_exports(*target->manifest)) {
                auto candidate = rstd_try(
                    pnp::require_path(base, PathBuf::from(base).join(entry->as_str()).as_path()));
                return file(*target, base, candidate.as_path().to_str().unwrap());
            }
            return file(*target, base, entry->as_str());
        }
        return Err(rstd::format("'{}' is not listed as a dependency of '{}'", specifier, importer));
    }

    auto resolver() const & -> ModuleResolver {
        return {this,
                [](const void *context, ref<Path> importer, ref<str> specifier) {
                    return static_cast<const PnpResolver *>(context)->resolve(importer, specifier);
                },
                [](const void *context, ref<Path> importer, ref<str> specifier) {
                    return static_cast<const PnpResolver *>(context)->resolve(importer, specifier,
                                                                              true);
                },
                [](const void *context, ref<Path> file) -> Result<Option<bool>, String> {
                    auto package = static_cast<const PnpResolver *>(context)->owner(file);
                    if (!package)
                        return Err("unknown PnP module"_Str);
                    return pnp::package_type(package->root.as_path(), file,
                                             package->manifest ? &*package->manifest : nullptr);
                }};
    }
    auto resolver() const && -> ModuleResolver = delete;
};
} // namespace vecjs::host
