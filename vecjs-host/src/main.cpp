#if defined(__EXCEPTIONS) || defined(__GXX_RTTI)
#error vecjs requires exceptions and RTTI to be disabled
#endif

import vecjs;
import licrypto;
import vecjs.host;
import rstd.argparse;

using namespace rstd::prelude;
using namespace rstd::literals;
using namespace vecjs;
using rstd::argparse::Arg;
using rstd::argparse::ArgGroup;
using rstd::argparse::Command;
using rstd::argparse::os_string_parser;
using rstd::argparse::OutputTarget;
using rstd::argparse::ParseError;
using ArgumentParser = rstd::argparse::Parser;
using rstd::argparse::string_parser;
using rstd::ffi::OsString;
using rstd::path::Path;
using vecjs::host::display;
using vecjs::host::file_parse_options;
using vecjs::host::FileModuleLoader;
using vecjs::host::ImportHostState;
using vecjs::host::load_phase_import;
using vecjs::host::load_source;
using vecjs::host::report;

static int thrown(Runtime &runtime, const Value &value) {
    auto error = rstd::io::stderr();
    if (value.is_Object()) {
        auto id = value.as_Object().id;
        auto name = runtime.heap().get(id, JsString::from_utf8("name"_str));
        auto message = runtime.heap().get(id, JsString::from_utf8("message"_str));
        if (name.is_ok() && message.is_ok()) {
            display(error, name.unwrap());
            rstd::io::eprint(": ");
            display(error, message.unwrap());
        } else {
            display(error, value);
        }
    } else
        display(error, value);
    rstd::io::eprintln("");
    return 1;
}

static int argument_error(const ArgumentParser &parser, const ParseError &error) {
    if (error.is_MissingValue()) {
        const auto &id = error.as_MissingValue().id;
        if (id == "module-root"_str) {
            rstd::io::eprintln("--module-root requires a directory");
            return 64;
        }
        if (id == "source"_str) {
            rstd::io::eprintln("-e requires one source argument");
            return 64;
        }
    }
    if (error.is_InvalidUtf8Value() && error.as_InvalidUtf8Value().id == "source"_str) {
        rstd::io::eprintln("source must be valid UTF-8");
        return 2;
    }
    rstd::io::eprint("{}", parser.render_error(error).text());
    return 64;
}

static auto parse_arguments(Command command, Vec<OsString> args)
    -> Result<rstd::argparse::Matches, int> {
    auto parser = rstd::move(command).build().unwrap();
    auto parsed = parser.parse_from(rstd::move(args));
    if (parsed.is_err())
        return Err(argument_error(parser, parsed.unwrap_err()));
    auto outcome = parsed.unwrap();
    if (outcome.is_Display()) {
        const auto &request = outcome.as_Display().request;
        if (request.target() == OutputTarget::Tag::Stdout)
            rstd::io::print("{}", request.text());
        else
            rstd::io::eprint("{}", request.text());
        return Err(request.exit_code().to_primitive());
    }
    return Ok(rstd::move(outcome).as_Parsed().value);
}

static bool overwrites_entry(ref<Path> entry, ref<Path> output) {
    auto existing = FileModuleLoader::canonical_path(output);
    if (!existing || existing != FileModuleLoader::canonical_path(entry))
        return false;
    rstd::io::eprintln("refusing to overwrite entry module {}", entry);
    return true;
}

static int write_output(Option<ref<Path>> output, slice<u8> contents) {
    if (!output) {
        auto stream = rstd::io::stdout();
        auto written = rstd::io::write_all(stream, contents);
        if (written.is_err()) {
            rstd::io::eprintln("could not write output: {}", written.unwrap_err());
            return 74;
        }
        return 0;
    }
    auto path = *output;
    auto written = rstd::fs::write_atomic_if_changed(path, contents);
    if (written.is_err()) {
        rstd::io::eprintln("{}: {}", path, written.unwrap_err());
        return 74;
    }
    return 0;
}

static int write_transform(ref<Path> entry, Option<ref<Path>> output, TransformedModule module) {
    auto code = module.code.to_utf8_lossy();
    if (!module.sourcemap)
        return write_output(output, code.as_str().as_bytes());
    auto sourcemap = host::source_map_json(module.sourcemap.unwrap());
    code.push_str("\n//# sourceMappingURL="_str);
    if (output) {
        auto destination = output->to_str();
        if (!destination || !output->file_name())
            return 64;
        auto map = rstd::format("{}.map", *destination);
        auto path = ref<Path>(map.as_str());
        if (overwrites_entry(entry, path))
            return 64;
        if (auto result = write_output(Some(path), sourcemap.as_str().as_bytes()))
            return result;
        auto filename = path.file_name().unwrap().to_str().unwrap();
        constexpr auto hex = "0123456789ABCDEF"_bytes;
        for (auto byte : filename.as_bytes()) {
            auto c = byte.to_primitive();
            if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                c == '.' || c == '_' || c == '-')
                code.push_ascii(static_cast<char>(c));
            else {
                code.push_ascii('%');
                code.push_ascii(static_cast<char>(hex[usize(c >> 4)].to_primitive()));
                code.push_ascii(static_cast<char>(hex[usize(c & 15)].to_primitive()));
            }
        }
    } else {
        code.push_str("data:application/json;base64,"_str);
        code.push_str(licrypto::base64_encode(sourcemap.as_str()).as_str());
    }
    code.push_ascii('\n');
    return write_output(output, code.as_str().as_bytes());
}

static int compile_entry(Vec<OsString> args, bool package, bool watch) {
    using rstd::argparse::ArgKey;
    auto command = Command::make(watch     ? "vecjs watch"_str
                                 : package ? "vecjs build"_str
                                           : "vecjs transform"_str);
    command.about(watch ? "Run a module graph and reload changes in process"_str
                  : package
                      ? "Build a self-contained .vjs module package with optional host imports"_str
                      : "Transform a single JS, JSX, TS or TSX module to JavaScript"_str);
    auto file_key = command.add_arg(
        Arg<OsString>::value("entry"_str, os_string_parser()).value_name("FILE"_str).required());
    auto out_key = command.add_arg(Arg<OsString>::value("outfile"_str, os_string_parser())
                                       .long_name("outfile"_str)
                                       .short_name(u8('o'))
                                       .value_name("PATH"_str)
                                       .help("Write to PATH instead of stdout"_str));
    auto jsx_key = command.add_arg(Arg<String>::value("jsx-runtime"_str, string_parser())
                                       .long_name("jsx-runtime"_str)
                                       .value_name("MODULE"_str)
                                       .help("Import jsx(type, props, site) from MODULE"_str));
    command.add_arg(Arg<bool>::flag("minify"_str)
                        .long_name("minify"_str)
                        .help("Remove comments and redundant whitespace"_str));
    command.add_arg(Arg<bool>::flag("tree-shaking"_str)
                        .long_name("tree-shaking"_str)
                        .help("Remove unused pure declarations"_str));
    command.add_arg(Arg<bool>::flag("sourcemap"_str)
                        .long_name("sourcemap"_str)
                        .help("Emit source maps with original source content"_str));
    Option<ArgKey<OsString>> root_key, pnp_key;
    Option<ArgKey<String>> external_key, targets_key;
    if (package) {
        if (!watch)
            command.add_arg(
                Arg<bool>::flag("watch"_str)
                    .long_name("watch"_str)
                    .help("Rebuild the output package on input changes without executing it"_str));
        command.add_arg(
            Arg<bool>::flag("snapshot"_str)
                .long_name("snapshot"_str)
                .help("Build a binary .vjs with Script metadata, bytecode and source"_str));
        command.add_arg(Arg<bool>::flag("precompile"_str)
                            .long_name("precompile"_str)
                            .help("Include portable bytecode caches in the package"_str));
        targets_key =
            Some(command.add_arg(Arg<String>::value("require-target"_str, string_parser())
                                     .long_name("require-target"_str)
                                     .value_name("MODULE"_str)
                                     .append()
                                     .help("Include a dynamic CommonJS target (repeatable)"_str)));
        root_key = Some(command.add_arg(
            Arg<OsString>::value("module-root"_str, os_string_parser())
                .long_name("module-root"_str)
                .value_name("DIR"_str)
                .help("Limit local modules to DIR (default: entry directory)"_str)));
        pnp_key = Some(command.add_arg(Arg<OsString>::value("pnp"_str, os_string_parser())
                                           .long_name("pnp"_str)
                                           .value_name("FILE"_str)
                                           .help("Resolve packages with a PnP data file"_str)));
        external_key = Some(
            command.add_arg(Arg<String>::value("external"_str, string_parser())
                                .long_name("external"_str)
                                .value_name("MODULE"_str)
                                .append()
                                .help("Leave an exact host import for runtime (repeatable)"_str)));
    }
    auto parsed = parse_arguments(rstd::move(command), rstd::move(args));
    if (parsed.is_err())
        return parsed.unwrap_err();
    auto matches = parsed.unwrap();
    auto file = matches.get_one(file_key).unwrap();
    auto entry = ref<Path>((**file).as_os_str());
    auto outfile = matches.get_one(out_key).unwrap();
    auto output = outfile ? Some(ref<Path>((**outfile).as_os_str())) : None<ref<Path>>();
    if (output && overwrites_entry(entry, *output))
        return 64;
    bool rebuild = package && !watch && matches.contains("watch"_str);
    if (rebuild && !output) {
        rstd::io::eprintln("build --watch requires --outfile");
        return 64;
    }
    auto minify = matches.contains("minify"_str);
    auto shake = matches.contains("tree-shaking"_str);
    auto map = matches.contains("sourcemap"_str);
    auto runtime = matches.get_one(jsx_key).unwrap();
    auto factory = runtime ? (**runtime).as_str() : ""_str;
    if (!package) {
        auto input = load_source(entry);
        if (input.is_err())
            return input.unwrap_err();
        auto source = input.unwrap();
        auto transformed = transform_module(
            source.clone(), file_parse_options(source.name(), factory),
            {.minify = minify,
             .tree_shaking = shake,
             .sourcemap = map,
             .source_name = entry.file_name().unwrap().to_str().unwrap_or("<input>"_str)});
        if (transformed.is_err())
            return report(source, transformed.unwrap_err());
        return write_transform(entry, output, transformed.unwrap());
    }

    auto base = matches.get_one(*root_key).unwrap();
    auto root =
        base ? ref<Path>((**base).as_os_str()) : entry.parent().unwrap_or(ref<Path>("."_str));
    if (root.as_os_str().is_empty())
        root = ref<Path>("."_str);
    Vec<JsString> external;
    if (auto values = matches.get_many(*external_key).unwrap())
        while (auto name = values->next())
            external.push(JsString::from_utf8((**name).as_str()));
    Vec<JsString> targets;
    if (auto values = matches.get_many(*targets_key).unwrap())
        while (auto value = values->next())
            targets.push(JsString::from_utf8((**value).as_str()));
    auto path = matches.get_one(*pnp_key).unwrap();
    const bool snapshot = matches.contains("snapshot"_str);
    auto build = [&](host::BuildInputs *inputs) -> Result<Vec<u8>, String> {
        host::BuildOptions options{.jsx_runtime = factory,
                                   .external = external.as_slice(),
                                   .minify = minify,
                                   .tree_shaking = shake,
                                   .sourcemap = map,
                                   .precompile = matches.contains("precompile"_str),
                                   .require_targets = targets.as_slice(),
                                   .inputs = inputs};
        Option<host::PnpResolver> resolver;
        if (path) {
            auto config = ref<Path>((**path).as_os_str());
            if (inputs)
                inputs->track(config);
            auto pnp = host::PnpResolver::open(config, Some(root), inputs);
            if (!pnp)
                return Err(rstd::format("{}: {}", config, pnp.unwrap_err()));
            resolver = Some(pnp.unwrap());
            options.resolver = resolver->resolver();
        }
        if (snapshot)
            return host::build_snapshot(entry, root, options);
        auto built = host::build_package(entry, root, options);
        if (!built)
            return Err(built.unwrap_err());
        return Ok(built.unwrap().into_bytes());
    };
    host::HotSession session;
    String last_error;
    const bool watching = watch || rebuild;
    for (;;) {
        host::BuildInputs inputs;
        auto built = build(watching ? &inputs : nullptr);
        if (!built) {
            auto error = built.unwrap_err();
            if (last_error != error)
                rstd::io::eprintln("{}", error);
            if (!watching)
                return 5;
            last_error = rstd::move(error);
            rstd::thread::sleep(rstd::time::Duration::from_millis(u64(400)));
            continue;
        }
        if (!watching)
            return write_output(output, built->as_slice());
        if (output && inputs.contains(*output)) {
            rstd::io::eprintln("refusing to overwrite a build input {}", *output);
            return 64;
        }
        last_error = {};
        auto update = watch ? session.update(built->as_slice()) : Result<bool, String>(Ok(true));
        if (!update)
            rstd::io::eprintln("update rejected: {}", update.unwrap_err());
        else if (*update) {
            if (output)
                if (auto error = write_output(output, built->as_slice()))
                    return error;
            if (watch)
                rstd::io::eprintln("vecjs watch: revision {}", session.revision());
            else
                rstd::io::eprintln("vecjs build: wrote {}", *output);
        }
        do {
            rstd::thread::sleep(rstd::time::Duration::from_millis(u64(120)));
        } while (!inputs.changed());
    }
}

int main(int argc, char **argv) {
    rstd::env::args_init(argc, argv);
    auto args = rstd::env::args_os().collect<Vec<OsString>>();
    if (args.len() > usize(1)) {
        const auto action = args[usize(1)].as_os_str().to_str();
        if (action &&
            (*action == "build"_str || *action == "transform"_str || *action == "watch"_str)) {
            const bool watch = *action == "watch"_str;
            const bool package = watch || *action == "build"_str;
            args.remove(usize());
            return compile_entry(rstd::move(args), package, watch);
        }
    }
    auto command = Command::make("vecjs"_str);
    command.about("Run scripts or modules. Use vecjs transform, build or watch with --help"_str);
    command.add_arg(Arg<bool>::flag("check"_str).long_name("check"_str).help("Check syntax"_str));
    command.add_arg(
        Arg<bool>::flag("module"_str).long_name("module"_str).help("Run as a module"_str));
    command.add_arg(
        Arg<bool>::flag("trust-snapshot"_str)
            .long_name("trust-snapshot"_str)
            .help("Restore Script and bytecode only from authenticated .vjs build output"_str));
    command.add_arg(
        Arg<bool>::flag("trust-bytecode"_str)
            .long_name("trust-bytecode"_str)
            .help("Skip re-emission checks only for trusted, authenticated .vjs files"_str));
    command.add_arg(Arg<bool>::flag("bytecode-stats"_str)
                        .long_name("bytecode-stats"_str)
                        .help("Report restored and newly compiled bytecode counts on stderr"_str));
    auto bytecode_key = command.add_arg(
        Arg<bool>::flag("bytecode"_str)
            .long_name("bytecode"_str)
            .help("Use bytecode for supported scripts and functions (default)"_str));
    auto no_fallback_key = command.add_arg(
        Arg<bool>::flag("no-bytecode-fallback"_str)
            .long_name("no-bytecode-fallback"_str)
            .help("Fail when a script or function would fall back to the interpreter"_str));
    auto interpreter_key =
        command.add_arg(Arg<bool>::flag("no-bytecode"_str)
                            .long_name("no-bytecode"_str)
                            .help("Use the interpreter instead of bytecode"_str));
    auto unoptimized_key =
        command.add_arg(Arg<bool>::flag("no-bytecode-optimize"_str)
                            .long_name("no-bytecode-optimize"_str)
                            .help("Execute bytecode without compilation optimizations"_str));
    command.conflicts(interpreter_key, bytecode_key);
    command.conflicts(interpreter_key, no_fallback_key);
    command.conflicts(interpreter_key, unoptimized_key);
    auto root_key = command.add_arg(Arg<OsString>::value("module-root"_str, os_string_parser())
                                        .long_name("module-root"_str)
                                        .value_name("DIR"_str)
                                        .help("Set the module root directory"_str));
    auto source_key = command.add_arg(Arg<String>::value("source"_str, string_parser())
                                          .short_name(u8('e'))
                                          .value_name("SOURCE"_str)
                                          .allow_hyphen_values()
                                          .help("Evaluate JavaScript source"_str));
    auto file_key = command.add_arg(Arg<OsString>::value("file"_str, os_string_parser())
                                        .value_name("FILE"_str)
                                        .help("Read JavaScript from a file"_str));
    command.add_group(
        ArgGroup::make("input"_str).arg(source_key).arg(file_key).required().multiple(false));
    auto parsed_args = parse_arguments(rstd::move(command), rstd::move(args));
    if (parsed_args.is_err())
        return parsed_args.unwrap_err();
    auto matches = parsed_args.unwrap();
    auto check = matches.contains("check"_str);
    auto module = matches.contains("module"_str);
    auto module_root = matches.get_one(root_key).unwrap();
    auto input_source = matches.get_one(source_key).unwrap();
    auto file_path = matches.get_one(file_key).unwrap();
    auto inline_source = input_source.is_some();
    const bool trust_snapshot = matches.contains("trust-snapshot"_str);
    const bool package = file_path && host::is_module_package(ref<Path>((**file_path).as_os_str()));
    auto format = host::EntryFormat::Script;
    if (file_path && !package) {
        auto file = ref<Path>((**file_path).as_os_str());
        auto base = module_root ? ref<Path>((**module_root).as_os_str())
                                : file.parent().unwrap_or(ref<Path>("."_str));
        format = host::entry_format(file, base.as_os_str().is_empty() ? ref<Path>("."_str) : base);
    }
    module |= format == host::EntryFormat::Module;
    const bool load_entry =
        package || format == host::EntryFormat::CommonJs || (module && !inline_source && !check);
    Option<Source> input;
    if (inline_source)
        input = Some(Source(JsString::from_utf8((**input_source).as_str())));
    else if (load_entry)
        input = Some(Source(JsString(), (**file_path).as_os_str().to_string_lossy()));
    else {
        auto loaded = load_source(ref<Path>((**file_path).as_os_str()));
        if (loaded.is_err())
            return loaded.unwrap_err();
        input = Some(loaded.unwrap());
    }
    auto source = input.unwrap();
    Option<Script> script;
    if (!load_entry) {
        auto syntax = file_parse_options(source.name());
        auto parsed =
            module ? parse_module(source.clone(), syntax) : parse_script(source.clone(), syntax);
        if (parsed) {
            if (check)
                return 0;
            script = Some(parsed.unwrap());
        } else if (module || format != host::EntryFormat::Detect)
            return report(source, parsed.unwrap_err());
    }
    auto root = module_root.is_some()
                    ? FileModuleLoader::canonical_directory(ref<Path>((**module_root).as_os_str()))
                : inline_source ? FileModuleLoader::canonical_directory(ref<Path>("."_str))
                                : None<JsString>();
    auto path = inline_source
                    ? None<JsString>()
                    : FileModuleLoader::canonical_path(ref<Path>((**file_path).as_os_str()));
    if ((!inline_source && path.is_none()) ||
        ((inline_source || module_root.is_some()) && root.is_none())) {
        rstd::io::eprintln("module entry or root path could not be resolved");
        return 5;
    }
    if (root.is_none())
        root = Some(FileModuleLoader::parent_directory(*path));
    if (inline_source)
        path = Some(FileModuleLoader::inline_path(*root));
    FileModuleLoader loader(rstd::move(*root));
    Runtime runtime;
    RunOptions options;
    if (matches.contains("no-bytecode"_str))
        options.bytecode = false;
    else if (matches.contains("bytecode"_str))
        options.bytecode = true;
    options.allow_bytecode_fallback = !matches.contains("no-bytecode-fallback"_str);
    if (matches.contains("no-bytecode-optimize"_str))
        options.optimize_bytecode = false;
    ImportHostState imports(loader, options);
    if (!package)
        if (auto installed = imports.install_require(runtime); !installed)
            return report(source, installed.unwrap_err());
    Vec<JsString> attributes;
    attributes.push(JsString::from_utf8("type"_str));
    runtime.set_supported_import_attributes(rstd::move(attributes));
    runtime.set_phase_import_hook(load_phase_import, &imports);
    Option<Root> result_value, module_evaluation;
    Option<ModuleId> detected;
    if (!module && format == host::EntryFormat::Detect) {
        auto loaded = loader.load_ambiguous_script(*path, source, script);
        if (!loaded)
            return loaded.unwrap_err().report(source);
        detected = loaded.unwrap();
    }
    if (module || load_entry || detected) {
        auto loaded = detected ? Result<ModuleId, host::ModuleLoadFailure>(Ok(ModuleId(*detected)))
                      : load_entry
                          ? loader.load_entry(ref<Path>((**file_path).as_os_str()), trust_snapshot)
                          : loader.load(rstd::move(*path), Script(*script));
        if (loaded.is_err())
            return loaded.unwrap_err().report(source);
        if (check)
            return 0;
        auto graph = runtime.link_module_graph(loader.graph(), loaded.unwrap());
        if (graph.is_err())
            return report(source, graph.unwrap_err());
        if (options.bytecode && options.optimize_bytecode && package)
            loader.restore_bytecode(runtime, *graph,
                                    trust_snapshot || matches.contains("trust-bytecode"_str));
        auto registered = imports.add_graph(graph.unwrap());
        if (registered.is_err())
            return report(source, registered.unwrap_err());
        auto result =
            runtime.evaluate_module_graph_async(*imports.graph_for(runtime.realm_id()), options);
        if (result.is_err())
            return report(source, result.unwrap_err());
        auto execution = result.unwrap();
        if (execution.completion().abrupt())
            return thrown(runtime, *execution.completion().value());
        module_evaluation = Some(runtime.heap().root(*execution.completion().value()).unwrap());
    } else {
        loader.set_script_root(rstd::move(*path), Script(*script));
        auto result = runtime.run(*script, options);
        if (result.is_err())
            return report(source, result.unwrap_err());
        auto execution = result.unwrap();
        if (execution.completion().abrupt())
            return thrown(runtime, *execution.completion().value());
        result_value = Some(runtime.heap().root(*execution.completion().value()).unwrap());
    }
    for (;;) {
        auto jobs = runtime.run_job_checkpoint(options);
        if (jobs.is_err())
            return report(source, jobs.unwrap_err());
        auto execution = jobs.unwrap();
        if (execution.completion().abrupt())
            return thrown(runtime, *execution.completion().value());
        if (!runtime.has_pending_atomic_waits())
            break;
        auto waited = runtime.wait_for_jobs();
        if (waited.is_err())
            return report(source, waited.unwrap_err());
    }
    if (module_evaluation.is_some()) {
        auto status =
            runtime.heap().promise_snapshot(module_evaluation->value().as_Object().id).unwrap();
        if (status.state == PromiseState::Rejected)
            return thrown(runtime, status.result);
        if (status.state == PromiseState::Pending)
            return report(
                source, {DiagnosticKind::HostError, {}, "module evaluation did not complete"_str});
    }
    if (matches.contains("bytecode-stats"_str)) {
        if (package) {
            auto loaded = loader.package_stats();
            rstd::io::eprintln("scripts restored={} parsed={}", loaded.restored_scripts,
                               loaded.parsed_scripts);
        }
        auto stats = runtime.bytecode_stats();
        rstd::io::eprintln("bytecode restored={} compiled={} calls={} indexed={}",
                           u64(stats.restored), u64(stats.compiled), u64(stats.calls),
                           u64(stats.indexed));
    }
    auto output = rstd::io::stdout();
    display(output, result_value.is_some() ? result_value->value() : Value{});
    rstd::io::println("");
    return 0;
}
