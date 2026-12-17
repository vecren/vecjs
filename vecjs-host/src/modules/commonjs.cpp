module;
#include <rstd/macro.hpp>

module vecjs.host;

import :modules.commonjs;
import :modules.commonjs_paths;
import :modules.package;
import :io;
import vecjs;
import rstd.json;

using namespace rstd::prelude;
using namespace rstd::literals;
using rstd::path::Path;

namespace vecjs::host {
auto entry_format(ref<Path> path, ref<Path> root) -> EntryFormat {
    auto name = path.to_str();
    if (name && name->ends_with(".cjs"_str))
        return EntryFormat::CommonJs;
    if (name && name->ends_with(".mjs"_str))
        return EntryFormat::Module;
    if (!name || !name->ends_with(".js"_str))
        return EntryFormat::Script;
    auto file = rstd::fs::canonicalize(path);
    auto directory = rstd::fs::canonicalize(root);
    if (!file || !directory)
        return EntryFormat::Script;
    auto type = detail::packages::package_type(directory->as_path(), file->as_path());
    if (!type || !*type)
        return EntryFormat::Detect;
    return **type ? EntryFormat::CommonJs : EntryFormat::Module;
}
} // namespace vecjs::host

namespace vecjs::host::detail {
namespace {
auto quoted(const JsString &value) -> String {
    return JsString::from_units(rstd::json::quote_string(value.units())).to_utf8_lossy();
}

void insert(Vec<JsString> &items, const JsString &value) {
    for (const auto &item : items)
        if (item == value)
            return;
    items.push(JsString(value));
}

auto body_text(const Source &source, bool json) -> JsString {
    auto text = source.text().to_utf8_lossy();
    auto body = text.as_str().strip_prefix("\xef\xbb\xbf"_str).unwrap_or(text.as_str());
    if (!json && body.starts_with("#!"_str)) {
        auto split = body.split_once("\n"_str);
        return split ? JsString::from_utf8("\n"_str).concat(JsString::from_utf8(split->get<1>()))
                     : JsString{};
    }
    return JsString::from_utf8(body);
}

auto read_body(const JsString &path, bool json) -> Result<JsString, String> {
    auto name = path.to_utf8_lossy();
    auto source = read_source(ref<Path>(name.as_str()));
    if (!source)
        return Err(rstd::format("{}: {}", name, source.unwrap_err().message));
    return Ok(body_text(*source, json));
}

struct Analyzer {
    struct Shadow {
        Span span;
        JsString name;
    };
    const Script &script;
    Vec<Shadow> shadows;

    explicit Analyzer(const Script &input, Option<FunctionId> wrapper = {}) : script(input) {
        if (!wrapper) {
            auto entire = Span{usize{}, input.source().text().length()};
            for (const auto &name : input.global_scope().lexical_names)
                shadows.push({entire, name.name});
            for (const auto &name : input.global_scope().var_names)
                shadows.push({entire, name.name});
        }
        for (usize i{}; i < script.function_count(); ++i) {
            if (wrapper && i == wrapper->index)
                continue;
            const auto &function = script.function({i});
            auto remember = [&](const JsString &name) {
                if (name == JsString::from_utf8("require"_str) ||
                    name == JsString::from_utf8("exports"_str) ||
                    name == JsString::from_utf8("module"_str))
                    shadows.push({function.span, name});
            };
            for (const auto &parameter : function.parameter_names)
                remember(parameter.name);
            const auto &scope = script.scope(function.scope);
            for (const auto &local : scope.lexical_names)
                remember(local.name);
            for (const auto &local : scope.var_names)
                remember(local.name);
        }
    }
    auto expression(ExpressionId id) const -> const ExpressionData & {
        while (script.expression(id).data.is_Parenthesized())
            id = script.expression(id).data.as_Parenthesized().inner;
        return script.expression(id).data;
    }
    auto identifier(ExpressionId id, ref<str> name) const -> bool {
        const auto &data = expression(id);
        if (!data.is_Identifier() || data.as_Identifier().name != JsString::from_utf8(name))
            return false;
        auto span = script.expression(id).span;
        for (const auto &shadow : shadows)
            if (shadow.span.begin <= span.begin && span.end <= shadow.span.end &&
                shadow.name == data.as_Identifier().name)
                return false;
        return true;
    }
    auto literal(ExpressionId id) const -> const JsString * {
        const auto &data = expression(id);
        if (data.is_Literal() && data.as_Literal().value.is_String())
            return &data.as_Literal().value.as_String().value;
        if (data.is_Template() && data.as_Template().substitutions.is_empty() &&
            data.as_Template().parts[usize()].cooked)
            return &*data.as_Template().parts[usize()].cooked;
        return nullptr;
    }
    auto property(ExpressionId id, ref<str> base, ref<str> key) const -> bool {
        const auto &data = expression(id);
        if (!data.is_Member() || !identifier(data.as_Member().base, base))
            return false;
        auto name = literal(data.as_Member().key);
        return name && *name == JsString::from_utf8(key);
    }
    auto exports(ExpressionId id) const -> bool {
        return identifier(id, "exports"_str) || property(id, "module"_str, "exports"_str);
    }
    auto require(ExpressionId id) const -> bool {
        return identifier(id, "require"_str) || property(id, "module"_str, "require"_str);
    }
    auto scan(Vec<JsString> &names, Vec<JsString> &requests, Vec<JsString> &reexports,
              bool &dynamic) const -> bool {
        bool commonjs{};
        auto add = [&](ExpressionId id) {
            auto name = literal(id);
            if (name && name->is_well_formed() && *name != JsString::from_utf8("default"_str) &&
                *name != JsString::from_utf8("module.exports"_str))
                insert(names, *name);
        };
        for (usize i{}; script.has_expression({i}); ++i) {
            const auto &data = script.expression({i}).data;
            if (data.is_ImportMeta())
                return false;
            if (data.is_Member() && (property({i}, "module"_str, "exports"_str) ||
                                     identifier(data.as_Member().base, "exports"_str)))
                commonjs = true;
            if (data.is_Call()) {
                auto &call = data.as_Call();
                auto &args = call.arguments;
                if (require(call.callee) || property(call.callee, "require"_str, "resolve"_str)) {
                    auto request = args.is_empty() || args[usize()].spread
                                       ? nullptr
                                       : literal(args[usize()].expression);
                    if (request)
                        insert(requests, *request);
                    else
                        dynamic = true;
                }
                if (property(call.callee, "Object"_str, "defineProperty"_str) &&
                    args.len() >= usize(2) && exports(args[usize()].expression))
                    add(args[usize(1)].expression);
            }
            if (!data.is_Assignment())
                continue;
            auto &assignment = data.as_Assignment();
            auto &target = expression(assignment.target);
            if (target.is_Member() && exports(target.as_Member().base))
                add(target.as_Member().key);
            if (!property(assignment.target, "module"_str, "exports"_str))
                continue;
            auto &value = expression(assignment.value);
            if (value.is_Object())
                for (const auto &entry : value.as_Object().entries)
                    if (entry.is_Property())
                        add(entry.as_Property().key);
            if (value.is_Call() && require(value.as_Call().callee) &&
                !value.as_Call().arguments.is_empty())
                if (auto request = literal(value.as_Call().arguments[usize()].expression))
                    insert(reexports, *request);
        }
        return commonjs || dynamic || !requests.is_empty() || !names.is_empty();
    }
};
} // namespace

auto CommonJsUnit::edge(const JsString &specifier) const -> CommonJsEdge {
    for (const auto &request : requests)
        if (request.specifier == specifier)
            return request.target;
    rstd::panic("generated CommonJS import has no target");
}
void CommonJsUnit::add_import(ref<str> bindings, JsString specifier, CommonJsEdge target) {
    auto suffix = target.json ? " with {type:'json'}"_str : ""_str;
    code.push_str(
        rstd::format("import {} from {}{};\n", bindings, quoted(specifier), suffix).as_str());
    requests.push({rstd::move(specifier), rstd::move(target)});
}

auto CommonJsCompiler::format(const JsString &path) const -> Result<Option<bool>, String> {
    auto file = path.to_utf8_lossy();
    auto name = file.as_str();
    if (name.ends_with(".cjs"_str))
        return Ok(Some(true));
    if (!name.ends_with(".js"_str))
        return Ok(Some(false));
    auto root = root_.to_utf8_lossy();
    return resolver_.commonjs ? resolver_.commonjs(resolver_.context, ref<Path>(name))
                              : packages::package_type(ref<Path>(root.as_str()), ref<Path>(name),
                                                       nullptr, inputs_);
}

auto CommonJsCompiler::resolve(const JsString &path, const JsString &specifier) const
    -> Result<CommonJsEdge, String> {
    if (!specifier.is_well_formed())
        return Err("invalid CommonJS module specifier"_Str);
    for (const auto &name : external_)
        if (name == specifier)
            return Ok(CommonJsEdge{specifier, {}, false, true});
    for (const auto &name : builtins_)
        if (name == specifier)
            return Ok(CommonJsEdge{specifier, {}, false, true});
    auto root = root_.to_utf8_lossy();
    auto file = path.to_utf8_lossy();
    auto request = specifier.to_utf8_lossy();
    auto importer = ref<Path>(file.as_str());
    auto resolve = resolver_.resolve_require ? resolver_.resolve_require : resolver_.resolve;
    auto target = rstd_try(resolve ? resolve(resolver_.context, importer, request.as_str())
                                   : packages::resolve_require(ref<Path>(root.as_str()), importer,
                                                               request.as_str(), inputs_));
    if (!target.as_path().is_absolute())
        return Err("relative CommonJS resolver result"_Str);
    auto full = rstd::fs::canonicalize(target.as_path());
    if (!full || !full->as_path().to_str())
        return Err("invalid CommonJS resolver result"_Str);
    auto name = full->as_path().to_str().unwrap();
    if (name.ends_with(".node"_str) || name.ends_with(".vjs"_str))
        return Err("unsupported require target"_Str);
    auto resolved = JsString::from_utf8(name);
    auto role =
        rstd_try(format(resolved)).unwrap_or(true) ? CommonJsRole::Factory : CommonJsRole::Module;
    return Ok(CommonJsEdge{rstd::move(resolved), role, name.ends_with(".json"_str)});
}

auto CommonJsCompiler::search_paths(const JsString &path) const -> String {
    if (resolver_.resolve || resolver_.resolve_require)
        return "[]"_Str;
    auto root = portable_ ? "/app"_Str : root_.to_utf8_lossy();
    auto file = path.to_utf8_lossy();
    auto dirs = packages::lookup_paths(ref<Path>(root.as_str()), ref<Path>(file.as_str()));
    rstd::json::Array paths;
    for (const auto &dir : dirs)
        paths.push(rstd::json::Value::String(String::make(dir.as_path().to_str().unwrap())));
    return rstd::json::to_string(rstd::json::Value::Array(rstd::move(paths)));
}

auto CommonJsCompiler::open(const JsString &path, const JsString &specifier, bool read) const
    -> Result<Option<JsString>, String> {
    if (root_.length() == usize())
        return Ok(None<JsString>());
    auto target = resolve(path, specifier);
    if (!target || target->external)
        return Ok(None<JsString>());
    auto kind = target->json ? "j"_str : target->role == CommonJsRole::Factory ? "c"_str : "e"_str;
    if (!read)
        return Ok(Some(JsString::from_utf8(kind).concat(target->path)));
    if (kind == "e"_str)
        return Err("dynamic require cannot evaluate an ECMAScript module"_Str);
    return Ok(Some(rstd_try(read_body(target->path, target->json))));
}

auto CommonJsCompiler::logical_name(const JsString &path) -> JsString {
    if (!portable_)
        return path;
    auto root = root_.to_utf8_lossy();
    auto file = path.to_utf8_lossy();
    auto native = ref<Path>(file.as_str());
    if (auto relative = native.strip_prefix(ref<Path>(root.as_str())))
        return JsString::from_utf8(rstd::format("/app/{}", *relative).as_str());
    usize i{};
    for (; i < names_.len() && names_[i] != path; ++i) {
    }
    if (i == names_.len())
        names_.push(JsString(path));
    return JsString::from_utf8(
        rstd::format("/dependency/{}/{}", i, native.file_name().unwrap().display()).as_str());
}

auto CommonJsCompiler::analyze(const JsString &path, const Source *source,
                               Option<Diagnostic> *failure) -> Result<usize, String> {
    for (usize i{}; i < files_.len(); ++i)
        if (files_[i].path == path)
            return Ok(usize(i));
    if (files_.len() >= usize(4096))
        return Err("CommonJS module count limit exceeded"_Str);
    auto name = path.to_utf8_lossy();
    File file{JsString(path),
              source ? body_text(*source, false) : rstd_try(read_body(path, false))};
    Source diagnostic_body(file.body, name.clone());
    auto parsed = parse_dynamic_function(
        JsString::from_utf8("exports,require,module,__filename,__dirname"_str), file.body, {},
        DynamicFunctionKind::Ordinary, &diagnostic_body);
    if (!parsed) {
        auto error = parsed.unwrap_err();
        if (failure)
            *failure = Some(Diagnostic(error));
        auto pos = diagnostic_body.position(error.span.begin);
        return Err(rstd::format("{}:{}:{}: {}", name, pos.line, pos.column, error.message));
    }
    if (portable_ && parsed->script.first_dynamic_import())
        return Err(rstd::format("{}: dynamic import is unavailable in module packages", name));
    Analyzer{parsed->script, Some(FunctionId(parsed->function))}.scan(file.exports, file.requests,
                                                                      file.reexports, file.dynamic);
    auto index = files_.len();
    files_.push(rstd::move(file));
    return Ok(index);
}

auto CommonJsCompiler::infer(const JsString &path, const Script &script)
    -> Result<Option<usize>, String> {
    File file{JsString(path)};
    if (script.module_requests().is_empty() && script.export_entries().is_empty() &&
        !script.has_top_level_await() &&
        Analyzer{script}.scan(file.exports, file.requests, file.reexports, file.dynamic)) {
        if (portable_ && script.first_dynamic_import())
            return Err(rstd::format("{}: dynamic import is unavailable in module packages",
                                    path.to_utf8_lossy()));
        if (files_.len() >= usize(4096))
            return Err("CommonJS module count limit exceeded"_Str);
        auto index = files_.len();
        file.body = body_text(script.source(), false);
        files_.push(rstd::move(file));
        return Ok(Some(usize(index)));
    }
    return Ok(None<usize>());
}

auto CommonJsCompiler::prepare_entry(const JsString &path, const Source &source,
                                     const Option<Script> &script, Option<Diagnostic> &failure)
    -> Result<CommonJsUnit, String> {
    if (!script)
        return detect(path, true, &failure, &source);
    if (auto known = rstd_try(infer(path, *script)))
        return Ok(bridge(*known, true));
    return Ok(CommonJsUnit{});
}

auto CommonJsCompiler::detect(const JsString &path, bool main, Option<Diagnostic> *failure,
                              const Source *input) -> Result<CommonJsUnit, String> {
    for (usize i{}; i < files_.len(); ++i)
        if (files_[i].path == path)
            return Ok(bridge(i, main));
    auto name = path.to_utf8_lossy();
    Option<Source> owned;
    if (!input) {
        auto source = read_source(ref<Path>(name.as_str()));
        if (!source)
            return Err(rstd::format("{}: {}", name, source.unwrap_err().message));
        owned = Some(source.unwrap());
        input = &*owned;
    }
    auto prepared = prepare_module(input->clone());
    if (!prepared) {
        // A CommonJS body permits top-level return and non-strict statements.
        auto fallback = analyze(path, input);
        if (fallback)
            return Ok(bridge(*fallback, main));
        auto error = prepared.unwrap_err();
        if (failure)
            *failure = Some(Diagnostic(error));
        auto pos = input->position(error.span.begin);
        return Err(rstd::format("{}:{}:{}: {}", name, pos.line, pos.column, error.message));
    }
    if (auto known = rstd_try(infer(path, prepared->script())))
        return Ok(bridge(*known, main));
    CommonJsUnit unit;
    unit.esm = Some(prepared.unwrap());
    return Ok(rstd::move(unit));
}

auto CommonJsCompiler::bridge(usize index, bool main) -> CommonJsUnit {
    CommonJsUnit unit;
    unit.add_import("{load}"_str, JsString::from_utf8("/factory"_str),
                    {files_[index].path, CommonJsRole::Factory});
    unit.code.push_str(main ? "const value=load(null,true);\n"_str
                            : "const value=load(null,false);\n"_str);
    unit.code.push_str("export {value as default,value as 'module.exports'};\n"_str);
    Vec<usize> pending;
    Vec<JsString> names;
    pending.push(usize(index));
    for (usize i{}; i < pending.len(); ++i) {
        auto file = pending[i];
        for (const auto &name : files_[file].exports)
            insert(names, name);
        for (usize j{}; j < files_[file].reexports.len(); ++j) {
            auto target = resolve(files_[file].path, files_[file].reexports[j]);
            if (!target || target->role != CommonJsRole::Factory)
                continue;
            auto child = analyze(target->path);
            if (!child)
                continue;
            bool seen{};
            for (auto known : pending)
                seen |= *child == known;
            if (!seen)
                pending.push(usize(*child));
        }
    }
    if (!names.is_empty())
        unit.code.push_str(
            "function snapshot(key){try{if(value!=null&&Object.hasOwn(value,key))return value[key]}catch{}}\n"_str);
    usize n{};
    for (const auto &name : names) {
        auto key = quoted(name);
        unit.code.push_str(
            rstd::format("const n{}=snapshot({});export {{n{} as {}}};\n", n, key, n, key)
                .as_str());
        ++n;
    }
    return unit;
}

auto CommonJsCompiler::factory(usize index) -> Result<CommonJsUnit, String> {
    CommonJsUnit unit;
    const auto &file = files_[index];
    unit.add_import("{execute}"_str, JsString::from_utf8("/runtime"_str),
                    {JsString::from_utf8("/vecjs.cjs.runtime"_str), CommonJsRole::Runtime});
    String cases;
    if (!dynamic_host_ && file.dynamic && targets_.is_empty())
        return Err(
            rstd::format("{}: dynamic require needs {}", file.path.to_utf8_lossy(),
                         portable_ ? "--require-target"_str : "a synchronous require host"_str));
    Vec<JsString> requests;
    for (const auto &request : file.requests)
        insert(requests, request);
    if (file.dynamic)
        for (const auto &request : targets_)
            insert(requests, request);
    usize count{};
    for (const auto &request : requests) {
        auto target = resolve(file.path, request);
        if (!target) {
            bool declared = false;
            for (const auto &item : targets_)
                declared |= item == request;
            if (declared || resolver_.resolve)
                return Err(rstd::format("{}: {} ({})", file.path.to_utf8_lossy(),
                                        target.unwrap_err(), request.to_utf8_lossy()));
            continue;
        }
        auto specifier = target->external
                             ? request
                             : JsString::from_utf8(rstd::format("/require/{}", count).as_str());
        auto filename = target->external ? request : logical_name(target->path);
        auto kind = target->json                            ? "j"_str
                    : target->role == CommonJsRole::Factory ? "c"_str
                                                            : "e"_str;
        auto tag = JsString::from_utf8(kind).concat(filename);
        target->deferred = !target->external && kind == "e"_str;
        auto value = target->deferred ? rstd::format("import.meta.evaluate(d{})", count)
                                      : rstd::format("d{}", count);
        unit.add_import(rstd::format("* as d{}", count).as_str(), rstd::move(specifier),
                        target.unwrap());
        cases.push_str(rstd::format("case {}:case {}:return run?{}:{};\n", quoted(request),
                                    quoted(filename), value, quoted(tag))
                           .as_str());
        ++count;
    }
    unit.code.push_str("function dependency(path,id,run){switch(id){\n"_str);
    unit.code.push_str(cases.as_str());
    unit.code.push_str("}}\nexport function load(parent,main){return execute("_str);
    auto name = logical_name(file.path);
    unit.code.push_str(quoted(name).as_str());
    unit.code.push_str(","_str);
    unit.code.push_str(quoted(file.body).as_str());
    unit.code.push_str(",parent,main,dependency,"_str);
    unit.code.push_str(search_paths(name).as_str());
    unit.code.push_str(");}\n"_str);
    return Ok(rstd::move(unit));
}

auto CommonJsCompiler::runtime() const -> CommonJsUnit {
    CommonJsUnit unit;
    if (dynamic_host_)
        unit.add_import("{open}"_str, JsString::from_utf8("/host"_str),
                        {JsString{}, {}, false, true});
    else
        unit.code.push_str("const open=null;\n"_str);
    rstd::json::Array builtins;
    for (const auto &specifier : builtins_)
        builtins.push(rstd::json::Value::String(specifier.to_utf8_lossy()));
    for (const auto &specifier : external_)
        builtins.push(rstd::json::Value::String(specifier.to_utf8_lossy()));
    unit.code.push_str("const builtins="_str);
    unit.code.push_str(
        rstd::json::to_string(rstd::json::Value::Array(rstd::move(builtins))).as_str());
    unit.code.push_str(R"js(;
const cache=Object.create(null);
const compile=Function;
const namespaces=Object.create(null);
function namespace(path,ns) {
    if ('module.exports' in ns) return ns['module.exports'];
    if (!('default' in ns) || '__esModule' in ns) return ns;
    if (namespaces[path]) return namespaces[path];
    const result=Object.create(null);
    for (const key of Object.keys(ns))
        Object.defineProperty(result,key,{enumerable:true,get:()=>ns[key]});
    Object.defineProperty(result,'__esModule',{enumerable:true,value:true});
    Object.defineProperty(result,Symbol.toStringTag,{value:'Module'});
    namespaces[path]=Object.preventExtensions(result);
    return result;
}
let entry;
function attach(parent,child) {
    if (parent && !parent.children.includes(child)) parent.children.push(child);
}
function fail(code,message) {
    const error=new Error(message);
    error.code=code;
    throw error;
}
function create(path,parent,main) {
    const module={exports:{},filename:path,id:main?'.':path,path:path.slice(0,path.lastIndexOf('/'))||'/',
                  parent,children:[],loaded:false};
    if (main) entry=module;
    cache[path]=module;
    attach(parent,module);
    return module;
}
export function execute(path,body,parent,main,dependency,paths) {
    if (cache[path]) {
        attach(parent,cache[path]);
        return cache[path].exports;
    }
    const module=create(path,parent,main);
    module.paths=paths;

    function request(id,resolveOnly) {
        if (typeof id!=='string') throw new TypeError('require expects a string');
        let get=dependency;
        let tag=get&&get(path,id,false);
        if (!tag && open) {
            get=open;
            tag=open(path,id,false);
        }
        if (!tag) fail('MODULE_NOT_FOUND',"Cannot find module '"+id+"' from "+path);
        const target=tag.slice(1);
        if (resolveOnly) return target;
        if (cache[target]) {
            attach(module,cache[target]);
            return cache[target].exports;
        }
        if (get===open) {
            if (tag[0]==='e') fail('ERR_REQUIRE_ESM','Dynamic require cannot load an ESM module');
            const source=open(path,id,true);
            if (typeof source!=='string') fail('MODULE_NOT_FOUND',"Cannot load module '"+id+"'");
            if (tag[0]==='c') return execute(target,source,module,false,null,JSON.parse(open(target)));
            const data=JSON.parse(source);
            const child=create(target,module,false);
            child.exports=data;
            child.loaded=true;
            return data;
        }
        const ns=get(path,id,true);
        if (!ns) fail('MODULE_NOT_FOUND',"Cannot load module '"+id+"' from "+path);
        if (tag[0]==='c') return ns.load(module,false);
        if (tag[0]==='j') {
            const child=create(target,module,false);
            child.exports=ns.default;
            child.loaded=true;
            return child.exports;
        }
        return namespace(target,ns);
    }
    function require(id) { return request(id,false); }
    require.resolve=function(id) { return request(id,true); };
    require.resolve.paths=function(id) {
        if (typeof id!=='string') throw new TypeError('require.resolve.paths expects a string');
        if (builtins.includes(id) || id.startsWith('node:')) return null;
        if (id==='.' || id==='..' || id.startsWith('./') || id.startsWith('../')) return [module.path];
        return module.paths.slice();
    };
    require.cache=cache;
    require.main=entry;
    module.require=require;
    try {
        const wrapper=compile('exports','require','module','__filename','__dirname',body);
        wrapper.call(module.exports,module.exports,require,module,path,module.path);
        module.loaded=true;
        return module.exports;
    } catch (error) {
        delete cache[path];
        if (parent) {
            const index=parent.children.indexOf(module);
            if (index>=0) parent.children.splice(index,1);
        }
        if (entry===module) entry=undefined;
        throw error;
    }
}
)js"_str);
    return unit;
}

auto CommonJsCompiler::prepare(const JsString &path, CommonJsRole role, bool main,
                               Option<Diagnostic> *failure) -> Result<CommonJsUnit, String> {
    if (role == CommonJsRole::Runtime)
        return Ok(runtime());
    if (role == CommonJsRole::Module) {
        auto type = rstd_try(format(path));
        if (!type)
            return detect(path, main, failure);
        if (!*type)
            return Ok(CommonJsUnit{});
    }
    auto index = rstd_try(analyze(path, nullptr, failure));
    return role == CommonJsRole::Factory ? factory(index) : Ok(bridge(index, main));
}
} // namespace vecjs::host::detail
