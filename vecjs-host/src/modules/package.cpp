module;
#include <rstd/macro.hpp>

module vecjs.host;

import :modules.package;
import :modules.commonjs;
import licrypto;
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
constexpr usize max_name{4096};
constexpr usize max_requests{65536};
constexpr usize max_code{4 * 1024 * 1024};
constexpr usize max_package{64 * 1024 * 1024};
constexpr auto snapshot_magic = "VJS2"_bytes;
constexpr usize header_bytes{8};

auto index_value(usize index) -> Json {
    return Json::Number(rstd::json::Number::from_u64(u64(index.to_primitive())));
}

auto encode_map(SourceMap map) -> Json {
    rstd::json::Array sources, contents;
    sources.push(Json::String(rstd::move(map.source)));
    contents.push(Json::String(rstd::move(map.content)));
    Json object;
    object["version"_str] = index_value(usize(3));
    object["sources"_str] = Json::Array(rstd::move(sources));
    object["sourcesContent"_str] = Json::Array(rstd::move(contents));
    object["names"_str] = Json::Array(rstd::json::Array{});
    object["mappings"_str] = Json::String(rstd::move(map.mappings));
    return object;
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
        detail::CommonJsUnit cjs{};
        Option<PreparedModule> prepared{};
        Vec<JsString> used{};
        bool keep_all{};
        detail::CommonJsRole role{};
    };

    BuildOptions options_;
    Vec<u8> *payload_{};
    detail::CommonJsCompiler cjs_;
    ModuleGraph graph_;
    Vec<File> files_;
    rstd::collections::HashMap<String, usize> indices_[6];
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
            auto target = requested_path(from, specifier, options_.inputs);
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

    auto add(JsString path, bool json, detail::CommonJsRole role = {}, bool main = false)
        -> Result<usize, String> {
        auto file = path.to_utf8_lossy();
        auto &index = indices_[static_cast<unsigned>(role) * 2 + json];
        if (auto known = index.get(file))
            return Ok(usize(**known));
        if (files_.len() >= max_modules)
            return Err("module package file count limit exceeded"_Str);
        auto native = ref<Path>(file.as_str());
        if (is_module_package(native))
            return Err(rstd::format("{}: nested module packages are unsupported", file));
        if (options_.inputs && role != detail::CommonJsRole::Runtime)
            options_.inputs->track(native);
        File unit{rstd::move(path), {}, {}, json};
        unit.role = role;
        if (!json)
            unit.cjs = rstd_try(cjs_.prepare(unit.path, role, main));
        auto read = [&]() -> Result<Source, String> {
            if (unit.cjs.esm)
                return Ok(unit.cjs.esm->script().source().clone());
            if (unit.cjs)
                return Ok(Source(JsString::from_utf8(unit.cjs.code.as_str()), file.clone()));
            auto loaded = detail::read_source(native);
            if (!loaded)
                return Err(rstd::format("{}: {}", file, loaded.unwrap_err().message));
            return Ok(loaded.unwrap());
        };
        auto source = rstd_try(read());
        if (json) {
            auto added = graph_.add_json(source);
            if (!added)
                return Err(diagnostic(source, added.unwrap_err()));
            unit.id = added.unwrap();
            unit.code = source.text().to_utf8_lossy();
        } else {
            auto syntax =
                unit.cjs ? ParseOptions{} : file_parse_options(source.name(), options_.jsx_runtime);
            auto prepared =
                unit.cjs.esm ? Result<PreparedModule, Diagnostic>(Ok(unit.cjs.esm.take().unwrap()))
                             : prepare_module(source.clone(), syntax);
            if (!prepared)
                return Err(diagnostic(source, prepared.unwrap_err()));
            if (auto error = dynamic_import_error(prepared->script()))
                return Err(diagnostic(source, *error));
            unit.id = graph_.add(Script(prepared->script())).unwrap();
            unit.prepared = Some(prepared.unwrap());
        }
        auto size =
            unit.prepared ? unit.prepared->script().source().text().length() : unit.code.len();
        if (size > max_code || size > max_package - bytes_)
            return Err(rstd::format("{}: module package size limit exceeded", file));
        bytes_ += size;
        unit.keep_all = main || bool(unit.cjs);
        auto slot = files_.len();
        (void)index.insert(rstd::move(file), usize(slot));
        files_.push(rstd::move(unit));
        return Ok(slot);
    }

    auto emit(usize index, Json &record) -> Result<rstd::empty, String> {
        auto &unit = files_[index];
        auto logical = name(unit.path, index);
        if (unit.prepared) {
            TransformOptions options{.minify = options_.minify,
                                     .tree_shaking = options_.tree_shaking && !unit.cjs,
                                     .sourcemap = options_.sourcemap && !unit.cjs,
                                     .source_name = logical.as_str()};
            if (options.tree_shaking && !unit.keep_all)
                options.used_exports = Some(unit.used.as_slice());
            auto output = unit.prepared->emit(options);
            if (!output.code.is_well_formed())
                return Err(rstd::format("{}: generated code is not well-formed Unicode", logical));
            unit.code = output.code.to_utf8_lossy();
            if (output.sourcemap) {
                auto map = output.sourcemap.unwrap();
                auto size = map.content.len() + map.mappings.len();
                if (size > max_package - bytes_)
                    return Err("module package size limit exceeded"_Str);
                bytes_ += size;
                record["sourceMap"_str] = encode_map(rstd::move(map));
            }
        }
        if (unit.code.len() > max_code || unit.code.len() > max_package - bytes_)
            return Err(rstd::format("{}: module package size limit exceeded", logical));
        bytes_ += unit.code.len();
        if (payload_) {
            record["sourceBytes"_str] = index_value(unit.code.len());
            payload_->extend_from_slice(unit.code.as_str().as_bytes());
        }
        if ((payload_ || options_.precompile) && !unit.json) {
            auto script = graph_.script(unit.id).unwrap();
            auto generated = JsString::from_utf8(unit.code.as_str());
            // Persist offsets and function ids from the exact JavaScript the loader will parse.
            if (script.source().text() != generated) {
                Source source(rstd::move(generated), logical.clone());
                auto parsed = parse_module(source.clone());
                if (!parsed)
                    return Err(diagnostic(source, parsed.unwrap_err()));
                script = parsed.unwrap();
            }
            auto image =
                payload_ ? bytecode::serialize_indexed(script) : bytecode::serialize(script);
            if (!image)
                return Err(diagnostic(script.source(), image.unwrap_err()));
            if (payload_) {
                auto syntax = serialize_script(script);
                if (!syntax)
                    return Err(diagnostic(script.source(), syntax.unwrap_err()));
                if (syntax->len() > max_package - bytes_ ||
                    image->len() > max_package - bytes_ - syntax->len())
                    return Err("module package size limit exceeded"_Str);
                bytes_ += syntax->len() + image->len();
                record["scriptBytes"_str] = index_value(syntax->len());
                record["bytecodeBytes"_str] = index_value(image->len());
                payload_->extend_from_slice(syntax->as_slice());
                payload_->extend_from_slice(image->as_slice());
            } else {
                auto encoded = licrypto::base64_encode(image->as_slice());
                if (encoded.len() > max_package - bytes_)
                    return Err("module package size limit exceeded"_Str);
                bytes_ += encoded.len();
                record["bytecode"_str] = Json::String(rstd::move(encoded));
            }
        }
        if (unit.role == detail::CommonJsRole::Factory)
            logical.push_str(".factory.js"_str);
        if (logical.len() > max_name)
            return Err("module name exceeds package limit"_Str);
        record["name"_str] = Json::String(rstd::move(logical));
        if (!payload_)
            record["source"_str] = Json::String(rstd::move(unit.code));
        return Ok(rstd::empty{});
    }

    auto collect(usize index) -> Result<Json, String> {
        // Adding a dependency can grow files_, so keep no references into it.
        auto path = files_[index].path;
        auto id = files_[index].id;
        Json record;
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
        Vec<Option<usize>> targets;
        for (usize i{}; i < dependencies.len(); ++i) {
            const auto &request = dependencies[i];
            auto fail = [&](ref<str> message) {
                auto detail = rstd::format("{} ({})", message, request.specifier.to_utf8_lossy());
                return diagnostic(script.source(), request.span, detail.as_str());
            };
            if (!request.specifier.is_well_formed())
                return Err(fail("invalid module specifier"_str));
            auto specifier = request.specifier.to_utf8_lossy();
            const bool synthetic = bool(files_[index].cjs);
            auto edge =
                synthetic ? files_[index].cjs.edge(request.specifier) : detail::CommonJsEdge{};
            bool external = edge.external;
            for (const auto &item : options_.external)
                external |= item == request.specifier;
            if (external) {
                if (!request.attributes.is_empty())
                    return Err(fail("builtin module attributes are not supported"_str));
                imports[specifier.as_str()] = Json::String("external"_Str);
                has_external_ = true;
                targets.push(None<usize>());
                continue;
            }
            auto json = request_is_json(request.attributes.as_slice());
            if (!json)
                return Err(fail(json.unwrap_err().message));
            if (!synthetic) {
                auto resolved = resolve(path, request.specifier);
                if (!resolved)
                    return Err(fail(resolved.unwrap_err().as_str()));
                edge.path = resolved.unwrap();
                edge.json = *json;
            }
            auto target = rstd_try(add(rstd::move(edge.path), edge.json, edge.role));
            targets.push(Some(usize(target)));
            graph_.connect(id, i, files_[target].id).unwrap();
            auto &value = (*json ? json_imports : imports)[specifier.as_str()];
            if (edge.deferred) {
                auto deferred = graph_.defer(id, i);
                if (!deferred)
                    return Err(fail(deferred.unwrap_err().message));
                value["deferred"_str] = index_value(target);
            } else
                value = index_value(target);
        }
        if (options_.tree_shaking) {
            for (const auto &binding : script.import_entries()) {
                if (auto target = targets[binding.request]) {
                    auto &imported = files_[*target];
                    if (binding.kind == ImportNameKind::Namespace || files_[index].cjs)
                        imported.keep_all = true;
                    else
                        imported.used.push(JsString(binding.import_name));
                }
            }
            for (const auto &binding : script.export_entries())
                if (binding.request && targets[*binding.request])
                    files_[*targets[*binding.request]].keep_all = true;
        }
        record["imports"_str] = rstd::move(imports);
        record["jsonImports"_str] = rstd::move(json_imports);
        return Ok(rstd::move(record));
    }

  public:
    PackageBuilder(JsString root, BuildOptions options, Vec<u8> *payload = nullptr)
        : ModulePaths(rstd::move(root)), options_(options), payload_(payload),
          cjs_(root_, options.resolver, options.external, true, options.require_targets,
               options.inputs) {}

    auto build(ref<Path> entry) -> Result<String, String> {
        auto path = canonical(entry);
        if (!path || !inside_root(*path))
            return Err(rstd::format("{}: entry is missing or outside the module root",
                                    entry.as_os_str().display()));
        for (const auto &external : options_.external)
            if (auto result = validate_builtin_name(external); !result)
                return Err(String::make(result.unwrap_err().message));
        auto first = rstd_try(add(rstd::move(*path), false, {}, true));
        rstd::json::Array modules;
        for (usize i{}; i < files_.len(); ++i)
            modules.push(rstd_try(collect(i)));
        auto root = files_[first].id;
        auto validation =
            has_external_ ? graph_.validate_available_bindings() : graph_.validate(root);
        if (!validation)
            return Err(diagnostic(graph_.script(root).unwrap().source(), validation.unwrap_err()));
        bytes_ = {};
        for (usize i{}; i < files_.len(); ++i)
            rstd_try(emit(i, modules[i]));
        Json package;
        package["format"_str] = Json::String("vecjs"_Str);
        package["version"_str] = index_value(usize(payload_ ? 2 : 1));
        package["entry"_str] = index_value(first);
        package["modules"_str] = Json::Array(rstd::move(modules));
        auto output = rstd::json::to_string(package);
        if (output.len() > max_package ||
            (payload_ && payload_->len() > max_package - output.len()))
            return Err("module package size limit exceeded"_Str);
        return Ok(rstd::move(output));
    }
};
} // namespace

auto source_map_json(SourceMap map) -> String {
    return rstd::json::to_string(encode_map(rstd::move(map)));
}

auto build_package(ref<Path> entry, ref<Path> root, BuildOptions options)
    -> Result<String, String> {
    auto directory = FileModuleLoader::canonical_directory(root);
    if (!directory)
        return Err("invalid module root"_Str);
    return PackageBuilder(rstd::move(*directory), options).build(entry);
}

auto build_snapshot(ref<Path> entry, ref<Path> root, BuildOptions options)
    -> Result<Vec<u8>, String> {
    auto directory = FileModuleLoader::canonical_directory(root);
    if (!directory)
        return Err("invalid module root"_Str);
    Vec<u8> bytes;
    bytes.extend_from_slice(snapshot_magic);
    for (unsigned i = 0; i < 4; ++i)
        bytes.push(u8{});
    auto manifest = rstd_try(PackageBuilder(rstd::move(*directory), options, &bytes).build(entry));
    // The little-endian manifest offset lets the builder append binary sections in one pass.
    auto offset = bytes.len().to_primitive();
    for (unsigned i = 0; i < 4; ++i)
        bytes[usize(4 + i)] = u8((offset >> (8 * i)) & 255);
    bytes.extend_from_slice(manifest.as_str().as_bytes());
    return Ok(rstd::move(bytes));
}

auto FileModuleLoader::load_package_file(JsString path, bool trusted)
    -> Result<ModuleId, ModuleLoadFailure> {
    auto name = path.to_utf8_lossy();
    if (inputs_)
        inputs_->track(ref<Path>(name.as_str()));
    auto file = detail::read_bytes(ref<Path>(name.as_str()), max_package);
    if (!file)
        return Err(ModuleLoadFailure{host_error("module package could not be read"_str)});
    return decode_package(file->as_slice(), rstd::move(path), trusted);
}

auto FileModuleLoader::load_package(slice<u8> bytes, bool trusted)
    -> Result<ModuleId, ModuleLoadFailure> {
    return decode_package(bytes, {}, trusted);
}

auto FileModuleLoader::decode_package(slice<u8> bytes, JsString path, bool trusted)
    -> Result<ModuleId, ModuleLoadFailure> {
    auto fail = [](ref<str> message) { return ModuleLoadFailure{host_error(message)}; };
    if (bytes.len() > max_package)
        return Err(fail("module package size limit exceeded"_str));
    const bool snapshot =
        bytes.len() >= header_bytes && bytes.subslice(usize(), usize(4)) == snapshot_magic;
    slice<u8> payload{};
    if (snapshot) {
        unsigned start{};
        for (unsigned i = 0; i < 4; ++i)
            start |= static_cast<unsigned>(bytes[usize(4 + i)].to_primitive()) << (8 * i);
        auto offset = usize(start);
        if (offset < header_bytes || offset > bytes.len())
            return Err(fail("invalid module package manifest offset"_str));
        payload = bytes.subslice(header_bytes, offset - header_bytes);
        bytes = bytes.subslice(offset, bytes.len() - offset);
    }
    auto manifest = rstd::str_::from_utf8(bytes);
    if (!manifest)
        return Err(fail("module package must be valid UTF-8"_str));
    auto section = [&](const Json &length) -> Result<slice<u8>, ModuleLoadFailure> {
        auto size = index_in(length, payload.len() + usize(1));
        if (!size)
            return Err(fail("invalid module package section"_str));
        auto data = payload.subslice(usize(), *size);
        payload = payload.subslice(*size, payload.len() - *size);
        return Ok(data);
    };
    if (package_)
        return Err(fail("module package is already loaded"_str));
    if (script_root_)
        return Err(fail("module package needs a fresh loader"_str));
    for (const auto &file : files_)
        if (!builtin(file.path))
            return Err(fail("module package needs a fresh loader"_str));
    rstd_try(expand());
    auto parsed = rstd::json::from_str(
        *manifest,
        {.reject_duplicate_keys = true, .reject_integer_overflow = true, .max_depth = usize(8)});
    if (!parsed)
        return Err(fail("invalid module package JSON"_str));
    const auto &package = *parsed;
    if (!(package["format"_str] == "vecjs"_str) ||
        package["version"_str].as_u64() != Some(u64(snapshot ? 2 : 1)))
        return Err(fail("unsupported module package format or version"_str));
    auto records = package["modules"_str].as_array();
    if (!records || (*records)->len() > max_modules)
        return Err(fail("invalid module package files"_str));
    auto entry = index_in(package["entry"_str], (*records)->len());
    if (!entry)
        return Err(fail("invalid module package entry"_str));

    // Register every source before connecting edges so cycles keep standard ESM semantics.
    rstd::collections::HashMap<usize, CodeImage> images;
    PackageStats stats;
    auto ids = Vec<ModuleId>::with_capacity((*records)->len());
    for (const auto &record : **records) {
        auto name = record["name"_str].as_str();
        auto source = record["source"_str].as_str();
        if (snapshot) {
            auto contents = rstd_try(section(record["sourceBytes"_str]));
            auto utf8 = rstd::str_::from_utf8(contents);
            if (!utf8 || source || record.get("bytecode"_str))
                return Err(fail("invalid module snapshot source"_str));
            source = Some(*utf8);
        }
        if (!name || name->is_empty() || name->len() > max_name ||
            !ref<Path>(*name).is_safe_relative() || !source || source->len() > max_code)
            return Err(fail("invalid module package source"_str));
        Source text(JsString::from_utf8(*source), String::make(*name));
        if (record["type"_str] == "json"_str) {
            if (record.get("imports"_str) || record.get("jsonImports"_str) ||
                (snapshot && (record.get("scriptBytes"_str) || record.get("bytecodeBytes"_str))))
                return Err(fail("JSON module cannot have requests"_str));
            auto added = graph_.add_json(text);
            if (!added)
                return Err(ModuleLoadFailure{added.unwrap_err()});
            ids.push(added.unwrap());
        } else if (record["type"_str] == "js"_str) {
            slice<u8> syntax{}, code{};
            if (snapshot) {
                syntax = rstd_try(section(record["scriptBytes"_str]));
                code = rstd_try(section(record["bytecodeBytes"_str]));
            }
            auto load = [&]() -> Result<Script, Diagnostic> {
                if (trusted && !syntax.is_empty()) {
                    auto restored = restore_trusted_script(text, syntax);
                    if (restored) {
                        ++stats.restored_scripts;
                        return restored;
                    }
                }
                ++stats.parsed_scripts;
                return parse_module(rstd::move(text));
            };
            auto script = load();
            if (!script)
                return Err(ModuleLoadFailure{script.unwrap_err()});
            if (auto error = dynamic_import_error(*script))
                return Err(ModuleLoadFailure{rstd::move(*error)});
            auto id = graph_.add(script.unwrap()).unwrap();
            ids.push(ModuleId(id));
            if (!code.is_empty()) {
                Vec<u8> owned;
                owned.extend_from_slice(code);
                (void)images.insert(usize(id.index),
                                    CodeImage{{}, rstd::rc::make_rc<Vec<u8>>(rstd::move(owned))});
            } else if (auto encoded = record["bytecode"_str].as_str())
                (void)images.insert(usize(id.index), CodeImage{String::make(*encoded), {}});
        } else {
            return Err(fail("invalid module package source type"_str));
        }
    }
    if (!payload.is_empty())
        return Err(fail("unexpected trailing module data"_str));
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
                bool deferred =
                    !*json && target.is_object() && target.as_Object().value.len() == usize(1);
                auto index = index_in(deferred ? target["deferred"_str] : target, ids.len());
                if (!index || graph_.is_json(ids[*index]).unwrap() != *json)
                    return Err(fail("invalid module package dependency"_str));
                if (deferred) {
                    auto result = graph_.defer(id, j);
                    if (!result)
                        return Err(ModuleLoadFailure{result.unwrap_err()});
                }
                destination = ids[*index];
            }
            auto connected = graph_.connect(id, j, destination);
            if (!connected)
                return Err(ModuleLoadFailure{connected.unwrap_err()});
        }
    }
    package_stats_ = stats;
    images_ = rstd::move(images);
    package_ = Some(File{rstd::move(path), ids[*entry], false});
    return Ok(ModuleId(ids[*entry]));
}

auto FileModuleLoader::restore_bytecode(Runtime &runtime, LinkedModuleGraph &graph,
                                        bool trusted) const -> usize {
    usize restored{};
    if (images_.is_empty())
        return restored;
    for (usize i{}; i < graph.size(); ++i) {
        auto id = graph.id_at(i);
        if (id.graph != &graph_)
            continue;
        auto image = images_.get(id.index);
        if (!image)
            continue;
        const auto &stored = (**image).bytes;
        if (trusted && stored) {
            auto installed = runtime.install_trusted_module_index(graph, i, stored);
            if (installed)
                restored += *installed;
            continue;
        }
        slice<u8> bytes{};
        Vec<u8> decoded;
        if (stored)
            bytes = stored->as_slice();
        else {
            auto data = licrypto::base64_decode((**image).encoded.as_str());
            if (!data)
                continue;
            decoded = data.unwrap();
            bytes = decoded.as_slice();
        }
        auto result = runtime.install_module_bytecode(graph, i, bytes, trusted);
        if (result)
            restored += *result;
    }
    return restored;
}
} // namespace vecjs::host
