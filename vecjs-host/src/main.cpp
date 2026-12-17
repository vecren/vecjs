#if defined(__EXCEPTIONS) || defined(__GXX_RTTI)
#error vecjs requires exceptions and RTTI to be disabled
#endif

import vecjs;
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
using vecjs::host::load_dynamic_import;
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

static int write_output(ref<Path> entry, Option<ref<OsString>> output, ref<str> contents) {
    if (!output) {
        auto stream = rstd::io::stdout();
        auto written = rstd::io::write_all(stream, contents.as_bytes());
        if (written.is_err()) {
            rstd::io::eprintln("could not write output: {}", written.unwrap_err());
            return 74;
        }
        return 0;
    }
    auto path = ref<Path>((**output).as_os_str());
    if (auto existing = FileModuleLoader::canonical_path(path);
        existing && existing == FileModuleLoader::canonical_path(entry)) {
        rstd::io::eprintln("refusing to overwrite entry module {}", entry);
        return 64;
    }
    auto written = rstd::fs::write_atomic_if_changed(path, contents.as_bytes());
    if (written.is_err()) {
        rstd::io::eprintln("{}: {}", path, written.unwrap_err());
        return 74;
    }
    return 0;
}

static int compile_entry(Vec<OsString> args, bool package) {
    using rstd::argparse::ArgKey;
    auto command = Command::make(package ? "vecjs build"_str : "vecjs transform"_str);
    command.about(package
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
    Option<ArgKey<OsString>> root_key, pnp_key;
    Option<ArgKey<String>> external_key;
    if (package) {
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
    auto output = matches.get_one(out_key).unwrap();
    auto runtime = matches.get_one(jsx_key).unwrap();
    auto factory = runtime ? (**runtime).as_str() : ""_str;
    if (!package) {
        auto input = load_source(entry);
        if (input.is_err())
            return input.unwrap_err();
        auto source = input.unwrap();
        auto transformed =
            transform_module(source.clone(), file_parse_options(source.name(), factory));
        if (transformed.is_err())
            return report(source, transformed.unwrap_err());
        return write_output(entry, output, transformed->code.to_utf8_lossy().as_str());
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
    host::BuildOptions options{.jsx_runtime = factory, .external = external.as_slice()};
    Option<host::PnpResolver> resolver;
    if (auto path = matches.get_one(*pnp_key).unwrap()) {
        auto pnp = host::PnpResolver::open(ref<Path>((**path).as_os_str()), Some(root));
        if (pnp.is_err()) {
            rstd::io::eprintln("{}: {}", (**path).as_os_str().display(), pnp.unwrap_err());
            return 5;
        }
        resolver = Some(pnp.unwrap());
        options.resolver = resolver->resolver();
    }
    auto built = host::build_package(entry, root, options);
    if (built.is_err()) {
        rstd::io::eprintln("{}", built.unwrap_err());
        return 5;
    }
    return write_output(entry, output, built->as_str());
}

int main(int argc, char **argv) {
    rstd::env::args_init(argc, argv);
    auto args = rstd::env::args_os().collect<Vec<OsString>>();
    if (args.len() > usize(1)) {
        const auto action = args[usize(1)].as_os_str().to_str();
        if (action && (*action == "build"_str || *action == "transform"_str)) {
            const bool package = *action == "build"_str;
            args.remove(usize());
            return compile_entry(rstd::move(args), package);
        }
    }
    auto command = Command::make("vecjs"_str);
    command.about(
        "Run scripts or modules. Use vecjs transform --help or vecjs build --help to compile"_str);
    command.add_arg(Arg<bool>::flag("check"_str).long_name("check"_str).help("Check syntax"_str));
    command.add_arg(
        Arg<bool>::flag("module"_str).long_name("module"_str).help("Run as a module"_str));
    auto bytecode_key = command.add_arg(
        Arg<bool>::flag("bytecode"_str)
            .long_name("bytecode"_str)
            .help("Use bytecode for supported scripts and functions (default)"_str));
    auto interpreter_key =
        command.add_arg(Arg<bool>::flag("no-bytecode"_str)
                            .long_name("no-bytecode"_str)
                            .help("Use the interpreter instead of bytecode"_str));
    auto unoptimized_key =
        command.add_arg(Arg<bool>::flag("no-bytecode-optimize"_str)
                            .long_name("no-bytecode-optimize"_str)
                            .help("Execute bytecode without compilation optimizations"_str));
    command.conflicts(interpreter_key, bytecode_key);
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
    const bool package = file_path && host::is_module_package(ref<Path>((**file_path).as_os_str()));
    Option<Source> input;
    if (inline_source)
        input = Some(Source(JsString::from_utf8((**input_source).as_str())));
    else if (package)
        input = Some(Source(JsString(), (**file_path).as_os_str().to_string_lossy()));
    else {
        auto loaded = load_source(ref<Path>((**file_path).as_os_str()));
        if (loaded.is_err())
            return loaded.unwrap_err();
        input = Some(loaded.unwrap());
    }
    auto source = input.unwrap();
    Option<Script> script;
    if (!package) {
        auto syntax = file_parse_options(source.name());
        auto parsed =
            module ? parse_module(source.clone(), syntax) : parse_script(source.clone(), syntax);
        if (parsed.is_err())
            return report(source, parsed.unwrap_err());
        if (check)
            return 0;
        script = Some(parsed.unwrap());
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
    if (matches.contains("no-bytecode-optimize"_str))
        options.optimize_bytecode = false;
    ImportHostState imports(loader, options);
    Vec<JsString> attributes;
    attributes.push(JsString::from_utf8("type"_str));
    runtime.set_supported_import_attributes(rstd::move(attributes));
    runtime.set_import_hook(load_dynamic_import, &imports);
    Option<Root> result_value, module_evaluation;
    if (module || package) {
        auto loaded = package ? loader.load_entry(ref<Path>((**file_path).as_os_str()))
                              : loader.load(rstd::move(*path), Script(*script));
        if (loaded.is_err())
            return report(source, loaded.unwrap_err().diagnostic);
        if (check)
            return 0;
        auto graph = runtime.link_module_graph(loader.graph(), loaded.unwrap());
        if (graph.is_err())
            return report(source, graph.unwrap_err());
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
    auto output = rstd::io::stdout();
    display(output, result_value.is_some() ? result_value->value() : Value{});
    rstd::io::println("");
    return 0;
}
