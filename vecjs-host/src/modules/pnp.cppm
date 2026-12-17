module;
#include <rstd/macro.hpp>

export module vecjs.host:modules.pnp;

import vecjs;
import :modules.package;

using namespace rstd::prelude;
using namespace rstd::literals;
using rstd::path::Path;
using rstd::path::PathBuf;

namespace vecjs::host::pnp {
using json::Document;
using json::Kind;
using json::Node;

auto read_document(ref<Path> path) -> Result<Document, String> {
    auto bytes = rstd::fs::read_to_string(path);
    if (!bytes)
        return Err(rstd::format("cannot read {}: {}", path, bytes.unwrap_err()));
    auto parsed = json::parse_text(JsString::from_utf8(bytes->as_str()));
    if (!parsed)
        return Err(rstd::format("invalid JSON in {} at {}", path, parsed.unwrap_err().offset));
    if (parsed->node(parsed->root()).kind != Kind::Object)
        return Err(rstd::format("expected an object in {}", path));
    for (usize i{}; i < parsed->count(); ++i) {
        const auto &node = parsed->node(i);
        if (node.members.is_empty())
            continue;
        rstd::collections::HashSet<String> keys;
        for (const auto &member : node.members)
            if (!member.name.is_well_formed() || !keys.insert(member.name.to_utf8_lossy()))
                return Err(rstd::format("invalid or duplicate object key in {}", path));
    }
    return Ok(parsed.unwrap());
}

auto field(const Document &doc, const Node &node, ref<str> key) -> const Node * {
    auto name = JsString::from_utf8(key);
    for (const auto &member : node.members)
        if (member.name == name)
            return &doc.node(member.value);
    return nullptr;
}

auto text(const Node &node) -> Result<String, String> {
    if (node.kind != Kind::String || !node.string.is_well_formed())
        return Err("expected a string in package metadata"_Str);
    auto value = node.string.to_utf8_lossy();
    if (value.is_empty() || value.as_str().contains("\0"_str))
        return Err("invalid string in package metadata"_Str);
    return Ok(rstd::move(value));
}

auto pair(const Document &doc, usize id) -> Result<array<usize, 2>, String> {
    const auto &node = doc.node(id);
    if (node.kind != Kind::Array || node.elements.len() != usize(2))
        return Err("expected a pair in the PnP manifest"_Str);
    return Ok(array<usize, 2>{node.elements[usize()], node.elements[usize(1)]});
}

auto path_syntax(ref<str> path) -> bool {
    return !path.is_empty() && !path.contains("\0"_str) && !path.contains("\\"_str) &&
           !path.contains(":"_str) && !path.contains("?"_str) && !path.contains("#"_str) &&
           !path.starts_with("/"_str);
}

auto package_path(ref<str> path) -> bool {
    if (!path_syntax(path) || path.contains("%"_str) || path.contains("*"_str))
        return false;
    for (;;) {
        auto split = path.split_once("/"_str);
        auto part = split ? split->get<0>() : path;
        if (part.is_empty() || part == "."_str || part == ".."_str || part == "node_modules"_str)
            return false;
        if (!split)
            return true;
        path = split->get<1>();
    }
}

auto package_name(ref<str> name) -> bool {
    if (!package_path(name))
        return false;
    auto split = name.split_once("/"_str);
    if (name.starts_with("@"_str))
        return split && split->get<0>().len() > usize(1) && !split->get<1>().contains("/"_str);
    return !split;
}

auto export_target(const Document &doc, const Node &node) -> Result<Option<String>, String> {
    if (node.kind == Kind::Null)
        return Err("package export is disabled"_Str);
    if (node.kind == Kind::String) {
        auto target = rstd_try(text(node));
        auto path = target.as_str().strip_prefix("./"_str);
        if (!path || !package_path(*path))
            return Err(rstd::format("invalid package export target '{}'", target));
        return Ok(Some(rstd::move(target)));
    }
    if (node.kind != Kind::Object)
        return Err("expected a string or condition object in package exports"_Str);
    // Conditions are matched in declaration order, including default.
    for (const auto &member : node.members) {
        auto condition = member.name.to_utf8_lossy();
        if (condition.as_str() == "import"_str || condition.as_str() == "default"_str) {
            auto selected = rstd_try(export_target(doc, doc.node(member.value)));
            if (selected)
                return Ok(rstd::move(selected));
        }
    }
    return Ok(None<String>());
}

auto entry(const Document &doc, ref<str> subpath) -> Result<String, String> {
    const auto &root = doc.node(doc.root());
    if (auto exports = field(doc, root, "exports"_str)) {
        bool paths{}, conditions{};
        for (const auto &member : exports->members) {
            if (member.name.to_utf8_lossy().as_str().starts_with("."_str))
                paths = true;
            else
                conditions = true;
        }
        if (paths && conditions)
            return Err("package exports mixes subpaths and conditions"_Str);
        auto key = subpath.is_empty() ? "."_Str : rstd::format("./{}", subpath);
        auto selected = paths                ? field(doc, *exports, key.as_str())
                        : subpath.is_empty() ? exports
                                             : nullptr;
        if (selected) {
            auto target = rstd_try(export_target(doc, *selected));
            if (target)
                return Ok(target.unwrap());
        }
        return Err(rstd::format("'{}' is not exported for import", key));
    }
    if (!subpath.is_empty())
        return Ok(String::make(subpath));
    for (auto key : {"module"_str, "main"_str}) {
        if (auto value = field(doc, root, key)) {
            auto path = rstd_try(text(*value));
            if (!package_path(path.as_str().strip_prefix("./"_str).unwrap_or(path.as_str())))
                return Err(rstd::format("invalid package entry '{}'", path));
            return Ok(rstd::move(path));
        }
    }
    return Ok("index.js"_Str);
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
        if (!path || path->ends_with(".cjs"_str))
            return Err(rstd::format("unsupported ESM module path '{}'", relative));
        return Ok(target.unwrap());
    }

  public:
    static auto open(ref<Path> manifest_path, Option<ref<Path>> project_root = {})
        -> Result<PnpResolver, String> {
        auto path = rstd::fs::canonicalize(manifest_path);
        if (!path || !path->as_path().parent())
            return Err(rstd::format("cannot locate PnP manifest '{}'", manifest_path));
        auto base = path->as_path().parent().unwrap();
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
            if (package.name.is_empty())
                continue;
            auto descriptor =
                rstd_try(resolver.file(package, package.root.as_path(), "package.json"_str));
            auto document = rstd_try(pnp::read_document(descriptor.as_path()));
            auto name = pnp::field(document, document.node(document.root()), "name"_str);
            if (!name || name->kind != json::Kind::String ||
                name->string != JsString::from_utf8(package.name.as_str()))
                return Err(rstd::format("PnP package name mismatch for '{}'", package.name));
            package.manifest = Some(rstd::move(document));
        }
        return Ok(rstd::move(resolver));
    }

    auto resolve(ref<Path> importer, ref<str> specifier) const -> Result<PathBuf, String> {
        if (!pnp::path_syntax(specifier))
            return Err(rstd::format("invalid module request '{}'", specifier));
        auto path = rstd::fs::canonicalize(importer);
        auto package = path ? owner(path->as_path()) : nullptr;
        if (!package || !path->as_path().parent())
            return Err(rstd::format("unknown PnP importer '{}'", importer));
        if (specifier.starts_with("./"_str) || specifier.starts_with("../"_str))
            return file(*package, path->as_path().parent().unwrap(), specifier);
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
            auto entry = pnp::entry(*target->manifest, subpath);
            if (!entry)
                return Err(rstd::format("{}: {}", specifier, entry.unwrap_err()));
            return file(*target, target->root.as_path(), entry->as_str());
        }
        return Err(rstd::format("'{}' is not listed as a dependency of '{}'", specifier, importer));
    }

    auto resolver() const & -> ModuleResolver {
        return {this, [](const void *context, ref<Path> importer, ref<str> specifier) {
                    return static_cast<const PnpResolver *>(context)->resolve(importer, specifier);
                }};
    }
    auto resolver() const && -> ModuleResolver = delete;
};
} // namespace vecjs::host
