#include <rstd/test/gtest.hpp>
import vecjs;
import vecjs.host;
import rstd.test;

using namespace rstd::prelude;
using namespace rstd::literals;
using namespace vecjs;

auto text(ref<str> value) -> JsString { return JsString::from_utf8(value); }
auto evaluate(Runtime &runtime, ref<str> source) -> Execution {
    return runtime.run(parse_script(source).unwrap()).unwrap();
}

TEST(HostInterop, Tasks) {
    Runtime runtime;
    Vec<HostTaskId> pending;
    auto start = runtime.make_host_function("start"_str, 2,
        [&pending](HostContext context, Value, slice<Value> args, slice<Value>)
            -> Result<Completion, Diagnostic> {
            pending.push(context->start_task(args[usize()], args[usize(1)]).unwrap());
            context->collect();
            return Ok(Completion::normal(Value{}));
        }).unwrap();
    runtime.heap().define_data_property(runtime.global_object().as_Object().id,
        {text("start"_str), start.value()}).unwrap();
    evaluate(runtime, "var answer=0;new Promise((r,j)=>start(r,j)).then(x=>answer=x)"_str);
    runtime.heap().collect();
    ASSERT_TRUE(runtime.has_host_tasks());
    ASSERT_TRUE(runtime.complete_host_task(pending[usize()], Value::Number(42)).unwrap().is_some());
    ASSERT_TRUE(!runtime.run_jobs().unwrap().completion().abrupt());
    ASSERT_TRUE(evaluate(runtime, "answer"_str).completion().value()->as_Number().value == 42);
    ASSERT_TRUE(runtime.complete_host_task(pending[usize()], Value{}).unwrap().is_none());
    evaluate(runtime, "new Promise((r,j)=>start(r,j)).catch(x=>answer=x)"_str);
    ASSERT_TRUE(runtime.complete_host_task(pending[usize(1)], Value::Number(99), true).unwrap().is_some());
    runtime.run_jobs().unwrap();
    ASSERT_TRUE(evaluate(runtime, "answer"_str).completion().value()->as_Number().value == 99);
    evaluate(runtime, "new Promise((r,j)=>start(r,j))"_str);
    ASSERT_TRUE(runtime.discard_host_task(pending[usize(2)]));
    runtime.heap().collect();
    ASSERT_TRUE(runtime.complete_host_task(pending[usize(2)], Value{}).unwrap().is_none());
    ASSERT_TRUE(!runtime.has_host_tasks());
}

TEST(HostInterop, TaskLimitsAndIsolation) {
    Runtime runtime(SymbolRegistry{}, AgentOptions{true, None<AgentControl>(), usize(1)});
    auto callback = runtime.make_host_function("callback"_str, 1,
        [](HostContext, Value, slice<Value>, slice<Value>) -> Result<Completion, Diagnostic> {
            return Ok(Completion::normal(Value{}));
        }).unwrap();
    auto first = runtime.start_host_task(callback.value(), callback.value()).unwrap();
    ASSERT_TRUE(runtime.start_host_task(callback.value(), callback.value()).is_err());
    ASSERT_TRUE(runtime.discard_host_task(first));
    auto second = runtime.start_host_task(callback.value(), callback.value()).unwrap();
    ASSERT_TRUE(second != first);
    Runtime foreign;
    ASSERT_TRUE(foreign.complete_host_task(second, Value{}).unwrap().is_none());
    ASSERT_TRUE(foreign.start_host_task(callback.value(), callback.value()).is_err());
    ASSERT_TRUE(runtime.complete_host_task(second, Value{}).unwrap().is_some());
    ASSERT_TRUE(runtime.start_host_task(Value{}, callback.value()).is_err());
}

TEST(HostInterop, BuiltinModules) {
    Runtime runtime;
    host::FileModuleLoader loader(text("/controlled"_str));
    Vec<HostModuleExport> exports;
    exports.push({text("native"_str), runtime.make_host_function("native"_str, 0,
        [](HostContext context, Value, slice<Value>, slice<Value>) -> Result<Completion, Diagnostic> {
            context->collect();
            return Ok(Completion::normal(Value::Number(41)));
        }).unwrap()});
    loader.register_builtin(text("host:test"_str), rstd::move(exports)).unwrap();
    loader.register_builtin(text("node:test"_str),
        parse_module("import {native} from 'host:test';export const value=()=>native()+1"_str).unwrap()).unwrap();
    ASSERT_TRUE(loader.register_builtin(text("node:test"_str), parse_module("export {}"_str).unwrap()).is_err());
    auto script = parse_module("import {value} from 'node:test';export const answer=value()"_str).unwrap();
    auto root = loader.load(text("/controlled/main.js"_str), Script(script)).unwrap();
    runtime.heap().collect();
    auto linked = runtime.link_module_graph(loader.graph(), root).unwrap();
    ASSERT_TRUE(!runtime.evaluate_module_graph(linked).unwrap().completion().abrupt());
    auto answer = runtime.read_module_graph_export(linked, text("answer"_str)).unwrap();
    ASSERT_TRUE(answer.completion().value()->as_Number().value == 42);
    ASSERT_TRUE(loader.load_request(script, text("node:missing"_str), {}).is_err());
    Runtime foreign;
    ASSERT_TRUE(foreign.link_module_graph(loader.graph(), root).is_err());
}

TEST(HostInterop, OwnedByteViews) {
    Runtime runtime;
    auto value = evaluate(runtime, "var bytes=new Uint8Array([1,2,3,4]);bytes.subarray(1,3)"_str);
    auto id = value.completion().value()->as_Object().id;
    auto copied = runtime.heap().copy_bytes(id, usize(2)).unwrap().unwrap();
    ASSERT_TRUE(copied.len() == usize(2) && copied[usize()] == u8(2) && copied[usize(1)] == u8(3));
    evaluate(runtime, "bytes[1]=8"_str);
    ASSERT_TRUE(copied[usize()] == u8(2));
    ASSERT_TRUE(runtime.heap().copy_bytes(id, usize(1)).is_err());
    auto view = evaluate(runtime, "new DataView(bytes.buffer,2,1)"_str);
    auto data = runtime.heap().copy_bytes(view.completion().value()->as_Object().id, usize(1)).unwrap().unwrap();
    ASSERT_TRUE(data[usize()] == u8(3));
    auto buffer = evaluate(runtime, "bytes.buffer"_str);
    runtime.heap().detach_array_buffer(buffer.completion().value()->as_Object().id).unwrap();
    ASSERT_TRUE(runtime.heap().copy_bytes(id, usize(4)).is_err());
}

#if defined(LITO_FEAT_HTTP)
TEST(HostInterop, NodeFacade) {
    auto configured = rstd::env::var("NCREQUEST_TEST_HTTP_BASE_URL"_str);
    if (configured.is_err()) GTEST_SKIP();
    auto base = configured.unwrap();
    Runtime runtime;
    host::HttpPolicy policy;
    policy.origins.push(String::make(base.as_str()));
    auto client = host::HttpClientHost::make(rstd::move(policy)).unwrap();
    host::FileModuleLoader loader(text("/controlled"_str));
    client.install(runtime, loader).unwrap();
    host::HttpClientHost::install_standard_library(loader, ref<rstd::path::Path>("vecjs-host/stdlib"_str)).unwrap();
    Vec<HostModuleExport> settings;
    settings.push({text("base"_str), runtime.heap().root(Value::String(text(base.as_str()))).unwrap()});
    loader.register_builtin(text("test:settings"_str), rstd::move(settings)).unwrap();
    auto script = parse_module(
        "import {get,request} from 'node:http';import {Buffer} from 'node:buffer';import {createHash} from 'node:crypto';import {URLSearchParams} from 'node:url';import {base} from 'test:settings';"
        "export let stage='initial';"
        "function fetch(url,body){return new Promise((resolve,reject)=>{let req=request(url,{method:body?'POST':'GET'},head=>{if(body)stage='post callback';resolve(head)});req.on('error',reject);req.end(body)})}"
        "export async function run(){"
        "stage='encoding';"
        "if(createHash('md5').update('abc').digest('hex')!=='900150983cd24fb0d6963f7d28e17f72')return 'digest';"
        "let form=new URLSearchParams({name:'中文 +'});if(new URLSearchParams(form.toString()).get('name')!=='中文 +')return 'query';"
        "let encoded=Buffer.from('中文');if(encoded.toString()!=='中文')return 'utf8 encode';if(Buffer.from(new Uint8Array([255])).toString()!=='\ufffd')return 'utf8 replacement';"
        "stage='cancel';let aborted=get(base+'/delay');let closed=new Promise(resolve=>aborted.on('close',resolve));aborted.destroy();await closed;stage='download head';"
        "let response=await fetch(base+'/download.bin');stage='download body';let count=0;for await(const part of response){if(!Buffer.isBuffer(part))return 'buffer brand';count+=part.length}"
        "if(count!==262144||!response.complete)return 'download completion';"
        "stage='post head';let posted=await fetch(base+'/echo',encoded);stage='post body';let chunks=[];for await(const part of posted)chunks.push(part);"
        "return posted.statusCode===200&&Buffer.concat(chunks).toString()==='中文'||'post echo'}"_str).unwrap();
    auto loaded = loader.load(text("/controlled/main.js"_str), rstd::move(script));
    ASSERT_TRUE(loaded.is_ok());
    auto linked = runtime.link_module_graph(loader.graph(), loaded.unwrap()).unwrap();
    auto evaluated = runtime.evaluate_module_graph(linked);
    ASSERT_TRUE(evaluated.is_ok() && !evaluated.unwrap().completion().abrupt());
    auto function = runtime.read_module_graph_export(linked, text("run"_str)).unwrap();
    auto returned = runtime.call(*function.completion().value(), Value{}, {}).unwrap();
    auto promise = returned.completion().value()->as_Object().id;
    auto started = rstd::time::Instant::now();
    while (runtime.heap().promise_snapshot(promise).unwrap().state == PromiseState::Pending &&
           started.elapsed() < rstd::time::Duration::from_secs(u64(30))) {
        auto delivered = client.poll(runtime);
        ASSERT_TRUE(delivered.is_ok());
        ASSERT_TRUE(!runtime.run_jobs().unwrap().completion().abrupt());
        if (delivered.unwrap() > usize()) runtime.heap().collect();
        else client.wait_for(rstd::time::Duration::from_millis(u64(20)));
    }
    auto result = runtime.heap().promise_snapshot(promise).unwrap();
    if (result.state == PromiseState::Pending) rstd::io::eprintln("pending native tasks: {}", runtime.has_host_tasks());
    client.close(runtime);
    if (!result.result.is_Boolean()) {
        auto error = rstd::io::stderr();
        host::display(error, result.result);
        auto stage = runtime.read_module_graph_export(linked, text("stage"_str)).unwrap();
        host::display(error, *stage.completion().value());
    }
    ASSERT_TRUE(result.state == PromiseState::Fulfilled && result.result.is_Boolean() && result.result.as_Boolean().value);
}

TEST(HostInterop, HttpPullAndCancel) {
    auto configured = rstd::env::var("NCREQUEST_TEST_HTTP_BASE_URL"_str);
    if (configured.is_err()) GTEST_SKIP();
    auto base = configured.unwrap();
    Runtime runtime;
    host::HttpPolicy policy;
    policy.origins.push(String::make(base.as_str()));
    auto client = host::HttpClientHost::make(rstd::move(policy)).unwrap();
    host::FileModuleLoader loader(text("/controlled"_str));
    client.install(runtime, loader).unwrap();
    Vec<HostModuleExport> settings;
    settings.push({text("base"_str), runtime.heap().root(Value::String(text(base.as_str()))).unwrap()});
    loader.register_builtin(text("test:settings"_str), rstd::move(settings)).unwrap();
    auto script = parse_module(
        "import {begin,next,cancel,release} from 'host:http';import {base} from 'test:settings';"
        "export async function run(){"
        "let canceledId;let canceled=new Promise((r,j)=>{canceledId=begin(base+'/delay','GET',[],null,r,j)});"
        "cancel(canceledId);try{await canceled;return false}catch(e){if(e!=='ABORT_ERR')return false}release(canceledId);"
        "let id;let head=await new Promise((r,j)=>{id=begin(base+'/download.bin','GET',[],null,r,j)});"
        "if(head.statusCode!==200||!Array.isArray(head.rawHeaders)||!head.rawHeaders.includes('Content-Length'))return false;"
        "let count=0,chunks=0;for(;;){let part=await new Promise((r,j)=>next(id,r,j));if(part.eof)break;"
        "let bytes=new Uint8Array(part);if(bytes.length>65536)return false;count+=bytes.length;chunks++}release(id);"
        "if(count!==262144||chunks<=1)return false;"
        "let postedId;let posted=await new Promise((r,j)=>{postedId=begin(base+'/echo','POST',[],new Uint8Array([1,2,3]),r,j)});"
        "if(posted.statusCode!==200)return false;let content=await new Promise((r,j)=>next(postedId,r,j));"
        "let last=await new Promise((r,j)=>next(postedId,r,j));release(postedId);return new Uint8Array(content).length===3&&last.eof}"
        ""_str).unwrap();
    auto root = loader.load(text("/controlled/main.js"_str), rstd::move(script)).unwrap();
    auto linked = runtime.link_module_graph(loader.graph(), root).unwrap();
    runtime.evaluate_module_graph(linked).unwrap();
    auto function = runtime.read_module_graph_export(linked, text("run"_str)).unwrap();
    auto returned = runtime.call(*function.completion().value(), Value{}, {}).unwrap();
    auto promise = returned.completion().value()->as_Object().id;
    auto started = rstd::time::Instant::now();
    while (runtime.heap().promise_snapshot(promise).unwrap().state == PromiseState::Pending &&
           started.elapsed() < rstd::time::Duration::from_secs(u64(10))) {
        auto delivered = client.poll(runtime);
        ASSERT_TRUE(delivered.is_ok());
        ASSERT_TRUE(!runtime.run_jobs().unwrap().completion().abrupt());
        if (delivered.unwrap() > usize()) runtime.heap().collect();
        else client.wait_for(rstd::time::Duration::from_millis(u64(20)));
    }
    auto result = runtime.heap().promise_snapshot(promise).unwrap();
    client.close(runtime);
    ASSERT_TRUE(result.state == PromiseState::Fulfilled && result.result.is_Boolean() && result.result.as_Boolean().value);
    ASSERT_TRUE(!runtime.has_host_tasks());
}
#endif

int main(int argc, char **argv) {
    rstd::env::args_init(argc, argv);
    return rstd::test::run_registered().to_primitive();
}
