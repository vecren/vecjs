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

int main(int argc, char **argv) {
    rstd::env::args_init(argc, argv);
    auto command = Command::make("vecjs"_str);
    command.about("Run JavaScript scripts and modules"_str);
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
    auto parser = rstd::move(command).build().unwrap();
    auto parsed_arguments = parser.parse_env();
    if (parsed_arguments.is_err())
        return argument_error(parser, parsed_arguments.unwrap_err());
    auto outcome = parsed_arguments.unwrap();
    if (outcome.is_Display()) {
        const auto &request = outcome.as_Display().request;
        if (request.target() == OutputTarget::Tag::Stdout)
            rstd::io::print("{}", request.text());
        else
            rstd::io::eprint("{}", request.text());
        return request.exit_code().to_primitive();
    }
    auto matches = rstd::move(outcome).as_Parsed().value;
    auto check = matches.contains("check"_str);
    auto module = matches.contains("module"_str);
    auto module_root = matches.get_one(root_key).unwrap();
    auto input_source = matches.get_one(source_key).unwrap();
    auto file_path = matches.get_one(file_key).unwrap();
    auto inline_source = input_source.is_some();
    Option<Source> input;
    if (inline_source)
        input = Some(Source(JsString::from_utf8((**input_source).as_str())));
    else {
        auto loaded = load_source(ref<Path>((**file_path).as_os_str()));
        if (loaded.is_err())
            return loaded.unwrap_err();
        input = Some(loaded.unwrap());
    }
    auto source = input.unwrap();
    auto syntax = file_parse_options(source.name());
    auto parsed =
        module ? parse_module(source.clone(), syntax) : parse_script(source.clone(), syntax);
    if (parsed.is_err())
        return report(source, parsed.unwrap_err());
    if (check)
        return 0;
    auto script = parsed.unwrap();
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
    if (module) {
        auto loaded = loader.load(rstd::move(*path), Script(script));
        if (loaded.is_err())
            return report(source, loaded.unwrap_err().diagnostic);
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
        loader.set_script_root(rstd::move(*path), Script(script));
        auto result = runtime.run(script, options);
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
