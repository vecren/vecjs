module;
#include <rstd/macro.hpp>

module vecjs.host;

import :modules.package;
import :modules.loader;
import :modules.paths;
import :io;
import vecjs;
import rstd.json;

using namespace rstd::prelude;
using namespace rstd::literals;
using rstd::path::Path;

namespace vecjs::host {
namespace {
using Json = rstd::json::Value;
constexpr usize max_modules{4096};
constexpr usize max_requests{65536};
constexpr usize max_code{4 * 1024 * 1024};
constexpr usize max_package{64 * 1024 * 1024};

auto index_value(usize index) -> Json {
    return Json::Number(rstd::json::Number::from_u64(u64(index.to_primitive())));
}

auto index_in(const Json &value, usize count) -> Option<usize> {
    auto index = value.as_u64();
    if (!index || *index >= u64(count.to_primitive()))
        return None<usize>();
    return Some(usize(index->to_primitive()));
}

auto diagnostic(const Source &source, Span span, ref<str> message) -> String {
    auto pos = source.position(span.begin);
    return rstd::format("{}:{}:{}: {}", source.name(), pos.line, pos.column, message);
}

auto diagnostic(const Source &fallback, const Diagnostic &error) -> String {
    return diagnostic(error.source ? *error.source : fallback, error.span, error.message);
}

auto dynamic_import_error(const Script &script) -> Option<Diagnostic> {
    auto span = script.first_dynamic_import();
    if (!span)
        return None<Diagnostic>();
    Diagnostic error{DiagnosticKind::UnsupportedFeature, *span,
                     "dynamic import is unavailable in module packages"_str};
    error.set_source(script.source());
    return Some(rstd::move(error));
}

class PackageBuilder : private detail::ModulePaths {
    struct File {
        JsString path;
        ModuleId id;
        String code;
        bool json;
    };

    BuildOptions options_;
    ModuleGraph graph_;
    Vec<File> files_;
    rstd::collections::HashMap<String, usize> indices_[2];
    bool has_external_{};
    usize requests_{}, bytes_{};

    auto name(const JsString &path, usize index) const -> String {
        auto root = root_.to_utf8_lossy();
        auto file = path.to_utf8_lossy();
        auto native = ref<Path>(file.as_str());
        if (auto relative = native.strip_prefix(ref<Path>(root.as_str())))
            return String::make(relative->to_str().unwrap());
        return rstd::format("dependency/{}/{}", index, native.file_name().unwrap().display());
    }

    auto resolve(const JsString &from, const JsString &specifier) const
        -> Result<JsString, String> {
        if (!options_.resolver.resolve) {
            auto target = requested_path(from, specifier);
            if (!target)
                return Err(String::make(target.unwrap_err().message));
            return Ok(target.unwrap());
        }
        auto importer = from.to_utf8_lossy();
        auto request = specifier.to_utf8_lossy();
        auto target = rstd_try(options_.resolver.resolve(
            options_.resolver.context, ref<Path>(importer.as_str()), request.as_str()));
        if (!target.as_path().is_absolute())
            return Err("resolver returned a relative module path"_Str);
        auto resolved = canonical(target.as_path());
        if (!resolved)
            return Err("resolver returned an invalid module path"_Str);
        return Ok(rstd::move(*resolved));
    }

    auto add(JsString path, bool json) -> Result<usize, String> {
        auto file = path.to_utf8_lossy();
        auto &index = indices_[json];
        if (auto known = index.get(file))
            return Ok(usize(**known));
        if (files_.len() >= max_modules)
            return Err("module package file count limit exceeded"_Str);
        auto native = ref<Path>(file.as_str());
        if (is_module_package(native))
            return Err(rstd::format("{}: nested module packages are unsupported", file));
        auto loaded = detail::read_source(native);
        if (!loaded)
            return Err(rstd::format("{}: {}", file, loaded.unwrap_err().message));
        auto source = loaded.unwrap();
        String code;
        ModuleId id{};
        if (json) {
            auto added = graph_.add_json(source);
            if (!added)
                return Err(diagnostic(source, added.unwrap_err()));
            id = added.unwrap();
            code = source.text().to_utf8_lossy();
        } else {
            auto syntax = file_parse_options(source.name(), options_.jsx_runtime);
            auto transformed = transform_module(source.clone(), syntax);
            if (!transformed)
                return Err(diagnostic(source, transformed.unwrap_err()));
            if (auto error = dynamic_import_error(transformed->script))
                return Err(diagnostic(source, *error));
            if (!transformed->code.is_well_formed())
                return Err(rstd::format("{}: generated code is not well-formed Unicode", file));
            code = transformed->code.to_utf8_lossy();
            id = graph_.add(rstd::move(transformed->script)).unwrap();
        }
        if (code.len() > max_code || code.len() > max_package - bytes_)
            return Err(rstd::format("{}: module package size limit exceeded", file));
        bytes_ += code.len();
        auto slot = files_.len();
        (void)index.insert(rstd::move(file), usize(slot));
        files_.push(File{rstd::move(path), id, rstd::move(code), json});
        return Ok(slot);
    }

    auto collect(usize index) -> Result<Json, String> {
        // Adding a dependency can grow files_, so keep no references into it.
        auto path = files_[index].path;
        auto id = files_[index].id;
        Json record;
        record["name"_str] = Json::String(name(path, index));
        record["source"_str] = Json::String(rstd::move(files_[index].code));
        record["type"_str] = Json::String(files_[index].json ? "json"_Str : "js"_Str);
        if (files_[index].json)
            return Ok(rstd::move(record));

        auto script = graph_.script(id).unwrap();
        auto dependencies = script.module_requests();
        if (dependencies.len() > max_requests - requests_)
            return Err("module package request count limit exceeded"_Str);
        requests_ += dependencies.len();
        // Request indices can change when a transform emits a synthetic import.
        Json imports = Json::Object(rstd::json::Map::make());
        Json json_imports = Json::Object(rstd::json::Map::make());
        for (usize i{}; i < dependencies.len(); ++i) {
            const auto &request = dependencies[i];
            auto fail = [&](ref<str> message) {
                auto detail = rstd::format("{} ({})", message, request.specifier.to_utf8_lossy());
                return diagnostic(script.source(), request.span, detail.as_str());
            };
            if (!request.specifier.is_well_formed())
                return Err(fail("invalid module specifier"_str));
            auto specifier = request.specifier.to_utf8_lossy();
            bool external = false;
            for (const auto &item : options_.external)
                external |= item == request.specifier;
            if (external) {
                if (!request.attributes.is_empty())
                    return Err(fail("builtin module attributes are not supported"_str));
                imports[specifier.as_str()] = Json::String("external"_Str);
                has_external_ = true;
                continue;
            }
            auto json = request_is_json(request.attributes.as_slice());
            if (!json)
                return Err(fail(json.unwrap_err().message));
            auto resolved = resolve(path, request.specifier);
            if (!resolved)
                return Err(fail(resolved.unwrap_err().as_str()));
            auto target = rstd_try(add(resolved.unwrap(), *json));
            graph_.connect(id, i, files_[target].id).unwrap();
            (*json ? json_imports : imports)[specifier.as_str()] = index_value(target);
        }
        record["imports"_str] = rstd::move(imports);
        record["jsonImports"_str] = rstd::move(json_imports);
        return Ok(rstd::move(record));
    }

  public:
    PackageBuilder(JsString root, BuildOptions options)
        : ModulePaths(rstd::move(root)), options_(options) {}

    auto build(ref<Path> entry) -> Result<String, String> {
        auto path = canonical(entry);
        if (!path || !inside_root(*path))
            return Err(rstd::format("{}: entry is missing or outside the module root",
                                    entry.as_os_str().display()));
        for (const auto &external : options_.external)
            if (auto result = validate_builtin_name(external); !result)
                return Err(String::make(result.unwrap_err().message));
        auto first = rstd_try(add(rstd::move(*path), false));
        rstd::json::Array modules;
        for (usize i{}; i < files_.len(); ++i)
            modules.push(rstd_try(collect(i)));
        auto root = files_[first].id;
        auto validation =
            has_external_ ? graph_.validate_available_bindings() : graph_.validate(root);
        if (!validation)
            return Err(diagnostic(graph_.script(root).unwrap().source(), validation.unwrap_err()));
        Json package;
        package["format"_str] = Json::String("vecjs"_Str);
        package["version"_str] = index_value(usize(1));
        package["entry"_str] = index_value(first);
        package["modules"_str] = Json::Array(rstd::move(modules));
        auto output = rstd::json::to_string(package);
        if (output.len() > max_package)
            return Err("module package size limit exceeded"_Str);
        return Ok(rstd::move(output));
    }
};
} // namespace

auto build_package(ref<Path> entry, ref<Path> root, BuildOptions options)
    -> Result<String, String> {
    auto directory = FileModuleLoader::canonical_directory(root);
    if (!directory)
        return Err("invalid module root"_Str);
    return PackageBuilder(rstd::move(*directory), options).build(entry);
}

auto FileModuleLoader::load_package_file(JsString path) -> Result<ModuleId, ModuleLoadFailure> {
    auto name = path.to_utf8_lossy();
    auto file = detail::read_utf8(ref<Path>(name.as_str()), max_package);
    if (!file)
        return Err(ModuleLoadFailure{host_error("module package could not be read"_str)});
    return decode_package(file->as_str(), rstd::move(path));
}

auto FileModuleLoader::load_package(slice<u8> bytes) -> Result<ModuleId, ModuleLoadFailure> {
    if (bytes.len() > max_package)
        return Err(ModuleLoadFailure{host_error("module package size limit exceeded"_str)});
    auto text = rstd::str_::from_utf8(bytes);
    if (!text)
        return Err(ModuleLoadFailure{host_error("module package must be valid UTF-8"_str)});
    return decode_package(*text, {});
}

auto FileModuleLoader::decode_package(ref<str> text, JsString path)
    -> Result<ModuleId, ModuleLoadFailure> {
    auto fail = [](ref<str> message) { return ModuleLoadFailure{host_error(message)}; };
    if (package_)
        return Err(fail("module package is already loaded"_str));
    if (script_root_)
        return Err(fail("module package needs a fresh loader"_str));
    for (const auto &file : files_)
        if (!builtin(file.path))
            return Err(fail("module package needs a fresh loader"_str));
    rstd_try(expand());
    auto parsed = rstd::json::from_str(
        text,
        {.reject_duplicate_keys = true, .reject_integer_overflow = true, .max_depth = usize(8)});
    if (!parsed)
        return Err(fail("invalid module package JSON"_str));
    const auto &package = *parsed;
    if (!(package["format"_str] == "vecjs"_str) || package["version"_str].as_u64() != Some(u64(1)))
        return Err(fail("unsupported module package format or version"_str));
    auto records = package["modules"_str].as_array();
    if (!records || (*records)->len() > max_modules)
        return Err(fail("invalid module package files"_str));
    auto entry = index_in(package["entry"_str], (*records)->len());
    if (!entry)
        return Err(fail("invalid module package entry"_str));

    // Register every source before connecting edges so cycles keep standard ESM semantics.
    auto ids = Vec<ModuleId>::with_capacity((*records)->len());
    for (const auto &record : **records) {
        auto name = record["name"_str].as_str();
        auto source = record["source"_str].as_str();
        if (!name || name->is_empty() || !ref<Path>(*name).is_safe_relative() || !source ||
            source->len() > max_code)
            return Err(fail("invalid module package source"_str));
        Source text(JsString::from_utf8(*source), String::make(*name));
        if (record["type"_str] == "json"_str) {
            if (record.get("imports"_str) || record.get("jsonImports"_str))
                return Err(fail("JSON module cannot have requests"_str));
            auto added = graph_.add_json(text);
            if (!added)
                return Err(ModuleLoadFailure{added.unwrap_err()});
            ids.push(added.unwrap());
        } else if (record["type"_str] == "js"_str) {
            auto script = parse_module(rstd::move(text));
            if (!script)
                return Err(ModuleLoadFailure{script.unwrap_err()});
            if (auto error = dynamic_import_error(*script))
                return Err(ModuleLoadFailure{rstd::move(*error)});
            ids.push(graph_.add(script.unwrap()).unwrap());
        } else {
            return Err(fail("invalid module package source type"_str));
        }
    }
    if (graph_.is_json(ids[*entry]).unwrap())
        return Err(fail("module package entry must be JavaScript"_str));

    usize requests{};
    for (usize i{}; i < ids.len(); ++i) {
        auto id = ids[i];
        if (graph_.is_json(id).unwrap())
            continue;
        const auto &record = (**records)[i];
        const auto &imports = record["imports"_str];
        const auto &json_imports = record["jsonImports"_str];
        auto script = graph_.script(id).unwrap();
        auto dependencies = script.module_requests();
        if (!imports.is_object() || !json_imports.is_object() ||
            imports.as_Object().value.len() + json_imports.as_Object().value.len() !=
                dependencies.len() ||
            dependencies.len() > max_requests - requests)
            return Err(fail("invalid module package requests"_str));
        requests += dependencies.len();
        for (usize j{}; j < dependencies.len(); ++j) {
            const auto &request = dependencies[j];
            auto json = request_is_json(request.attributes.as_slice());
            if (!json || !request.specifier.is_well_formed())
                return Err(fail("invalid module package import"_str));
            auto specifier = request.specifier.to_utf8_lossy();
            const auto &target = (*json ? json_imports : imports)[specifier.as_str()];
            ModuleId destination{};
            if (!*json && target == "external"_str) {
                auto external = builtin(request.specifier);
                if (!external) {
                    Diagnostic error{DiagnosticKind::HostError, request.span,
                                     "external module is not registered"_str};
                    error.set_source(script.source());
                    return Err(ModuleLoadFailure{rstd::move(error)});
                }
                destination = *external;
            } else {
                auto index = index_in(target, ids.len());
                if (!index || graph_.is_json(ids[*index]).unwrap() != *json)
                    return Err(fail("invalid module package dependency"_str));
                destination = ids[*index];
            }
            auto connected = graph_.connect(id, j, destination);
            if (!connected)
                return Err(ModuleLoadFailure{connected.unwrap_err()});
        }
    }
    package_ = Some(File{rstd::move(path), ids[*entry], false});
    return Ok(ModuleId(ids[*entry]));
}
} // namespace vecjs::host
