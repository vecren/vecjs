module;
#include <rstd/macro.hpp>

export module vecjs.host:modules.commonjs_paths;

import vecjs;
import :modules.package;

using namespace rstd::prelude;
using namespace rstd::literals;
using rstd::path::Path;
using rstd::path::PathBuf;

namespace vecjs::host::detail::packages {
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

auto export_target(const Document &doc, const Node &node, bool require, bool imports = false,
                   Option<ref<str>> capture = {}) -> Result<Option<String>, String> {
    if (node.kind == Kind::Null)
        return Err("package mapping is disabled"_Str);
    if (node.kind == Kind::String) {
        auto target = rstd_try(text(node));
        if (capture) {
            String replacement;
            auto tail = target.as_str();
            while (auto pair = tail.split_once("*"_str)) {
                if (replacement.len() + pair->get<0>().len() + capture->len() > usize(4096))
                    return Err("package mapping target is too long"_Str);
                replacement.push_str(pair->get<0>());
                replacement.push_str(*capture);
                tail = pair->get<1>();
            }
            replacement.push_str(tail);
            target = rstd::move(replacement);
        }
        auto path = target.as_str().strip_prefix("./"_str);
        if (path ? !package_path(*path) : !imports || !package_path(target.as_str()))
            return Err(rstd::format("invalid package mapping target '{}'", target));
        return Ok(Some(rstd::move(target)));
    }
    if (node.kind == Kind::Array) {
        if (node.elements.is_empty())
            return Err("package mapping is disabled"_Str);
        Option<String> rejected;
        for (auto id : node.elements) {
            auto choice = export_target(doc, doc.node(id), require, imports, capture);
            if (!choice)
                rejected = Some(choice.unwrap_err());
            else if (*choice)
                return Ok(choice.unwrap());
        }
        if (rejected)
            return Err(rejected.unwrap());
        return Ok(None<String>());
    }
    if (node.kind != Kind::Object)
        return Err("expected a string, array or condition object in package mapping"_Str);
    for (const auto &member : node.members) {
        auto condition = member.name.to_utf8_lossy();
        if (condition.as_str() == (require ? "require"_str : "import"_str) ||
            condition.as_str() == "default"_str) {
            auto selected =
                rstd_try(export_target(doc, doc.node(member.value), require, imports, capture));
            if (selected)
                return Ok(rstd::move(selected));
        }
    }
    return Ok(None<String>());
}

auto mapping(const Document &doc, const Node &map, ref<str> key, bool require, bool imports)
    -> Result<Option<String>, String> {
    if (auto exact = field(doc, map, key))
        return export_target(doc, *exact, require, imports);
    const Node *selected{};
    Option<ref<str>> capture;
    usize prefix{}, length{};
    for (const auto &member : map.members) {
        auto name = member.name.to_utf8_lossy();
        auto parts = name.as_str().split_once("*"_str);
        if (!parts || parts->get<1>().contains("*"_str))
            continue;
        auto left = parts->get<0>(), right = parts->get<1>();
        if (selected && (left.len() < prefix || (left.len() == prefix && name.len() <= length)))
            continue;
        auto tail = key.strip_prefix(left);
        if (!tail)
            continue;
        auto match = tail->strip_suffix(right);
        if (!match || match->is_empty())
            continue;
        prefix = left.len();
        length = name.len();
        selected = &doc.node(member.value);
        capture = match;
    }
    if (!selected)
        return Ok(None<String>());
    return export_target(doc, *selected, require, imports, capture);
}

auto entry(const Document &doc, ref<str> subpath, bool require) -> Result<String, String> {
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
        if (paths || subpath.is_empty()) {
            auto target = rstd_try(paths ? mapping(doc, *exports, key.as_str(), require, false)
                                         : export_target(doc, *exports, require));
            if (target)
                return Ok(target.unwrap());
        }
        return Err(rstd::format("'{}' is not exported for {}", key,
                                require ? "require"_str : "import"_str));
    }
    if (!subpath.is_empty())
        return Ok(String::make(subpath));
    for (auto key : {"module"_str, "main"_str}) {
        if (require && key == "module"_str)
            continue;
        if (auto value = field(doc, root, key)) {
            auto path = rstd_try(text(*value));
            if (!package_path(path.as_str().strip_prefix("./"_str).unwrap_or(path.as_str())))
                return Err(rstd::format("invalid package entry '{}'", path));
            return Ok(rstd::move(path));
        }
    }
    return Ok("index.js"_Str);
}

auto has_exports(const Document &doc) -> bool {
    return field(doc, doc.node(doc.root()), "exports"_str) != nullptr;
}

auto manifest(ref<Path> root, ref<Path> directory, BuildInputs *inputs)
    -> Result<Option<Document>, String> {
    auto path = PathBuf::from(directory).join("package.json"_str);
    if (inputs)
        inputs->track(path.as_path());
    auto file = rstd::fs::canonicalize(path.as_path());
    if (!file)
        return Ok(None<Document>());
    if (!file->as_path().starts_with(root))
        return Err("package manifest leaves the module root"_Str);
    return Ok(Some(rstd_try(read_document(file->as_path()))));
}

struct PackageScope {
    PathBuf root;
    Option<Document> local;
    const Document *owner{};
    auto doc() const -> const Document & { return owner ? *owner : *local; }
};

auto nearest(ref<Path> root, ref<Path> file, const Document *owner, BuildInputs *inputs)
    -> Result<Option<PackageScope>, String> {
    for (auto directory = file.parent(); directory && directory->starts_with(root);
         directory = directory->parent()) {
        if (*directory == root && owner)
            return Ok(Some(PackageScope{PathBuf::from(*directory), {}, owner}));
        auto local = rstd_try(manifest(root, *directory, inputs));
        if (local)
            return Ok(Some(PackageScope{PathBuf::from(*directory), rstd::move(local)}));
        if (auto name = directory->file_name();
            name && name->to_str() && *name->to_str() == "node_modules"_str)
            break;
    }
    return Ok(None<PackageScope>());
}

auto package_type(ref<Path> root, ref<Path> file, const Document *owner = nullptr,
                  BuildInputs *inputs = nullptr) -> Result<Option<bool>, String> {
    auto scope = rstd_try(nearest(root, file, owner, inputs));
    if (!scope)
        return Ok(None<bool>());
    const auto &doc = scope->doc();
    auto type = field(doc, doc.node(doc.root()), "type"_str);
    if (type && type->kind == Kind::String) {
        if (type->string == JsString::from_utf8("commonjs"_str))
            return Ok(Some(true));
        if (type->string == JsString::from_utf8("module"_str))
            return Ok(Some(false));
    }
    return Ok(None<bool>());
}

auto regular_file(ref<Path> root, ref<Path> file) -> Option<PathBuf> {
    auto canonical = rstd::fs::canonicalize(file);
    if (!canonical || !canonical->as_path().starts_with(root) || !canonical->as_path().to_str())
        return None<PathBuf>();
    auto stat = rstd::fs::metadata(canonical->as_path());
    if (!stat || !stat->is_file())
        return None<PathBuf>();
    return Some(canonical.unwrap());
}

struct Reference {
    Option<PathBuf> local;
    String external;
};

auto reference(ref<Path> root, ref<Path> importer, ref<str> specifier, bool require,
               const Document *owner = nullptr, BuildInputs *inputs = nullptr)
    -> Result<Reference, String> {
    bool alias = specifier.starts_with("#"_str);
    auto scope = rstd_try(nearest(root, importer, owner, inputs));
    if (!scope) {
        if (alias)
            return Err("package import has no package scope"_Str);
        return Ok(Reference{});
    }
    const auto &doc = scope->doc();
    const auto &metadata = doc.node(doc.root());
    String target;
    if (alias) {
        auto imports = field(doc, metadata, "imports"_str);
        if (!imports || imports->kind != Kind::Object ||
            !package_path(specifier.strip_prefix("#"_str).unwrap()))
            return Err(rstd::format("invalid package import '{}'", specifier));
        auto resolved = rstd_try(mapping(doc, *imports, specifier, require, true));
        if (!resolved)
            return Err(rstd::format("undefined package import '{}'", specifier));
        target = resolved.unwrap();
        if (!target.as_str().starts_with("./"_str))
            specifier = target.as_str();
    }
    if (!alias || !target.as_str().starts_with("./"_str)) {
        auto name = field(doc, metadata, "name"_str);
        if (!name || name->kind != Kind::String || !has_exports(doc))
            return Ok(Reference{{}, rstd::move(target)});
        auto package = name->string.to_utf8_lossy();
        auto tail = specifier.strip_prefix(package.as_str());
        if (!tail || (!tail->is_empty() && !tail->starts_with("/"_str)))
            return Ok(Reference{{}, rstd::move(target)});
        if (!package_name(package.as_str()) || !package_path(specifier))
            return Err("invalid package self-reference"_Str);
        target = rstd_try(entry(doc, tail->strip_prefix("/"_str).unwrap_or(""_str), require));
    }
    auto base = scope->root.as_path();
    auto path = regular_file(base, PathBuf::from(base).join(target.as_str()).as_path());
    if (!path)
        return Err("package mapping is missing or outside its package"_Str);
    return Ok(Reference{rstd::move(path), {}});
}

auto lookup_paths(ref<Path> root, ref<Path> importer) -> Vec<PathBuf> {
    Vec<PathBuf> paths;
    for (auto dir = importer.parent(); dir && dir->starts_with(root); dir = dir->parent()) {
        auto name = dir->file_name();
        if (name && name->to_str() && *name->to_str() == "node_modules"_str)
            continue;
        paths.push(PathBuf::from(*dir).join("node_modules"_str));
    }
    return paths;
}

auto probe(ref<Path> root, ref<Path> candidate) -> Option<PathBuf> {
    if (auto path = regular_file(root, candidate))
        return path;
    if (auto name = candidate.to_str())
        for (auto extension : {".js"_str, ".json"_str}) {
            auto extended = rstd::format("{}{}", *name, extension);
            if (auto path = regular_file(root, ref<Path>(extended.as_str())))
                return path;
        }
    return None<PathBuf>();
}

auto require_path(ref<Path> root, ref<Path> candidate, BuildInputs *inputs = nullptr)
    -> Result<PathBuf, String> {
    if (auto target = probe(root, candidate))
        return Ok(target.unwrap());
    auto dir = rstd::fs::canonicalize(candidate);
    if (!dir || !dir->as_path().starts_with(root))
        return Err(rstd::format("cannot resolve '{}'", candidate));
    auto base = dir->as_path();
    auto package = rstd_try(manifest(root, base, inputs));
    if (package) {
        if (auto main = field(*package, package->node(package->root()), "main"_str)) {
            auto specifier = rstd_try(text(*main));
            auto path = PathBuf::from(base).join(specifier.as_str());
            if (auto target = probe(root, path.as_path()))
                return Ok(target.unwrap());
            if (auto target = probe(root, path.join("index"_str).as_path()))
                return Ok(target.unwrap());
        }
    }
    if (auto target = probe(root, PathBuf::from(base).join("index"_str).as_path()))
        return Ok(target.unwrap());
    return Err(rstd::format("cannot resolve '{}'", candidate));
}

auto resolve_require(ref<Path> root, ref<Path> importer, ref<str> specifier, BuildInputs *inputs)
    -> Result<PathBuf, String> {
    if (specifier.is_empty() || specifier.contains("\0"_str) || !importer.parent())
        return Err("invalid CommonJS module request"_Str);
    auto base = importer.parent().unwrap();
    if (specifier.starts_with("./"_str) || specifier.starts_with("../"_str) ||
        specifier == "."_str || specifier == ".."_str || ref<Path>(specifier).is_absolute())
        return require_path(root, PathBuf::from(base).join(specifier).as_path(), inputs);
    auto ref = rstd_try(reference(root, importer, specifier, true, nullptr, inputs));
    if (ref.local)
        return Ok(ref.local.unwrap());
    if (!ref.external.is_empty())
        specifier = ref.external.as_str();
    if (!package_path(specifier))
        return Err("invalid CommonJS package request"_Str);
    auto split = specifier.split_once("/"_str);
    auto name = split ? split->get<0>() : specifier;
    auto subpath = split ? split->get<1>() : ""_str;
    if (name.starts_with("@"_str)) {
        auto rest = subpath.split_once("/"_str);
        subpath = rest ? rest->get<1>() : ""_str;
        if (rest) {
            auto prefix = specifier.strip_suffix(subpath).unwrap();
            name = prefix.strip_suffix("/"_str).unwrap();
        } else
            name = specifier;
    }
    if (!package_name(name))
        return Err("invalid CommonJS package name"_Str);
    for (const auto &dir : lookup_paths(root, importer)) {
        auto path = dir.join(name);
        auto package = rstd::fs::canonicalize(path.as_path());
        if (!package || !package->as_path().starts_with(root))
            continue;
        auto target = package->as_path();
        auto doc = rstd_try(manifest(root, target, inputs));
        if (doc && has_exports(*doc)) {
            auto selected = rstd_try(entry(*doc, subpath, true));
            auto file =
                regular_file(target, PathBuf::from(target).join(selected.as_str()).as_path());
            if (!file)
                return Err("package export is missing"_Str);
            return Ok(file.unwrap());
        }
        if (subpath.is_empty())
            return require_path(root, target, inputs);
        return require_path(root, PathBuf::from(target).join(subpath).as_path(), inputs);
    }
    return Err(rstd::format("cannot resolve package '{}'", specifier));
}
} // namespace vecjs::host::detail::packages
