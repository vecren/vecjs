#include <rstd/test/gtest.hpp>

import vecjs;
import vecjs.host;
import rstd.test;

using namespace rstd::prelude;
using namespace rstd::literals;
using namespace vecjs;

namespace {
constexpr ParseOptions jsx_options{.syntax = SourceSyntax::JSX};

TEST(VecjsJSX, EvaluationOrderAndDeferredCalls) {
    auto parsed = parse_script(R"(
        const calls = [];
        function jsx(type, props, site) {
            calls.push('jsx');
            return {type, props, site};
        }
        function Counter() { throw 'called early' }
        const UI = { get Counter() { calls.push('tag'); return Counter } };
        function mark(x) { calls.push(x); return x }
        let count = 0;
        let parent = (
            <UI.Counter title={mark('a')} {...{key: mark('b'), title: 'c'}}
                        checked data-test="keep\nme" onClick={() => ++count}>
                {mark('d')}
                <text>{mark('e')}</text>
                {/* not a child */}
            </UI.Counter>
        );
        const {type, props, site} = parent;
        const [first, child] = props.children;
        calls.join(',') === 'tag,a,b,d,e,jsx,jsx' &&
            type === Counter && props.key === 'b' && props.title === 'c' &&
            props.checked === true && props['data-test'] === 'keep\\nme' &&
            first === 'd' && child.type === 'text' && child.props.children === 'e' &&
            site > 0 && child.site > site && count === 0 && props.onClick() === 1
    )"_str,
                               jsx_options);
    ASSERT_TRUE(parsed.is_ok());
    auto script = parsed.unwrap();
    for (unsigned mode = 0; mode < 2; ++mode) {
        Runtime runtime;
        auto result = runtime.run(script, {.bytecode = mode != 0}).unwrap();
        ASSERT_TRUE(!result.completion().abrupt());
        ASSERT_TRUE(result.completion().value()->as_Boolean().value);
    }
}

TEST(VecjsJSX, TextFragmentsAndExpressionBoundaries) {
    auto script = parse_script(R"(
        const jsx = (type, props) => ({type, props});
        const item = <><x-y aria-label="a&amp;b" n={2 > 1}>
            A &lt; B
            &#x1f642; &#38; C
        </x-y>  <item />{1 < 2 ? <b>{/a/.test('a')}</b> : null}</>;
        const [a, space, b, c] = item.props.children;
        item.type === null && a.type === 'x-y' && a.props.n && a.props['aria-label'] === 'a&b'
          && a.props.children === 'A < B 🙂 & C' && space === '  '
          && b.type === 'item' && !('children' in b.props)
          && c.type === 'b' && c.props.children && 4 >> 1 === 2
    )"_str,
                               jsx_options)
                      .unwrap();
    Runtime runtime;
    auto result = runtime.run(script).unwrap();
    ASSERT_TRUE(!result.completion().abrupt());
    ASSERT_TRUE(result.completion().value()->as_Boolean().value);
}

TEST(VecjsJSX, RuntimeImportAndSourceLocation) {
    auto options = host::file_parse_options("page.jsx"_str, "ui/jsx-runtime"_str);
    ASSERT_TRUE(options.jsx() && !options.typescript());
    auto parsed = parse_module(R"(const marker = "🙂";
        function render(jsx) { return <box><x />{jsx}</box> }
        export default render(42)
    )"_str,
                               options)
                      .unwrap();
    ASSERT_EQ(parsed.import_entries().len(), usize(1));
    ASSERT_EQ(parsed.module_requests().len(), usize(1));
    ASSERT_TRUE(parsed.module_requests()[usize()].specifier ==
                JsString::from_utf8("ui/jsx-runtime"_str));
    auto position =
        parsed.source().text().index_of(JsString::from_utf8("<box>"_str), usize()).unwrap();
    ModuleGraph graph;
    auto root = graph.add(rstd::move(parsed)).unwrap();
    auto factory = graph
                       .add(parse_module(R"(
        export function jsx(type, props, site) {
            return type === 'x' ? 1 : site + props.children[0] + props.children[1];
        }
    )"_str)
                                .unwrap())
                       .unwrap();
    graph.connect(root, usize(), factory).unwrap();
    Runtime runtime;
    auto linked = runtime.link_module_graph(graph, root).unwrap();
    ASSERT_TRUE(!runtime.evaluate_module_graph(linked).unwrap().completion().abrupt());
    auto result =
        runtime.read_module_graph_export(linked, JsString::from_utf8("default"_str)).unwrap();
    ASSERT_TRUE(result.completion().value()->as_Number().value == position.to_primitive() + 43);
    ASSERT_TRUE(
        parse_module("export default 1"_str, options).unwrap().module_requests().is_empty());
}

TEST(VecjsJSX, OptInAndDiagnostics) {
    ASSERT_TRUE(parse_script("<Box/>"_str).is_err());
    ASSERT_TRUE(parse_script("a < b && c > d"_str, jsx_options).is_ok());
    ASSERT_TRUE(!host::file_parse_options("plain.js"_str).jsx());
    ASSERT_TRUE(host::file_parse_options("page.tsx"_str).jsx());
    auto mismatch =
        parse_module(Source(JsString::from_utf8("<A></B>"_str), "page.jsx"_Str), jsx_options)
            .unwrap_err();
    ASSERT_TRUE(mismatch.source && mismatch.source->name() == "page.jsx"_str);
    ASSERT_EQ(mismatch.span.begin, usize(5));
    ASSERT_EQ(mismatch.span.end, usize(6));
    const ref<str> invalid[] = {"<X>"_str,          "<X x={}/>"_str,  "<X {x}/>"_str,
                                "<A></>"_str,       "<></X>"_str,     "<X v=1 />"_str,
                                "<A v='x></A>"_str, "<A.B></A.C>"_str};
    for (auto text : invalid)
        ASSERT_TRUE(parse_script(text, jsx_options).is_err());
    auto limited =
        parse_script("<x><y><z /></y></x>"_str, {.max_depth = 4, .syntax = SourceSyntax::JSX});
    ASSERT_EQ(limited.unwrap_err().kind, DiagnosticKind::ResourceLimit);
}

TEST(VecjsJSX, LoaderSharesRuntimeAcrossModules) {
    auto temporary = rstd::test::TempDir::make().unwrap();
    auto directory = rstd::path::PathBuf::from(temporary.path());
    auto entry = directory.join("entry.jsx"_str);
    auto label = directory.join("label.tsx"_str);
    auto app = "import Label from './label.tsx'; export default <Label n={6} />"_str;
    auto component = "export default function Label({n}: {n:number}) { return <x>{n * 7}</x> }"_str;
    ASSERT_TRUE(rstd::fs::write(entry.as_path(), app.as_bytes()).is_ok());
    ASSERT_TRUE(rstd::fs::write(label.as_path(), component.as_bytes()).is_ok());
    auto root = host::FileModuleLoader::canonical_directory(directory.as_path()).unwrap();
    host::FileModuleLoader loader(rstd::move(root), "ui/jsx-runtime"_str);
    auto factory = parse_module(
        "export function jsx(type, props) { return typeof type === 'function' ? type(props) : props.children }"_str);
    loader.register_builtin(JsString::from_utf8("ui/jsx-runtime"_str), factory.unwrap()).unwrap();
    auto module = loader.load_entry(entry.as_path()).unwrap();
    Runtime runtime;
    auto linked = runtime.link_module_graph(loader.graph(), module).unwrap();
    ASSERT_TRUE(!runtime.evaluate_module_graph(linked).unwrap().completion().abrupt());
    auto value =
        runtime.read_module_graph_export(linked, JsString::from_utf8("default"_str)).unwrap();
    ASSERT_TRUE(value.completion().value()->as_Number().value == 42);
}
} // namespace

int main(int argc, char **argv) {
    rstd::env::args_init(argc, argv);
    return rstd::test::run_registered().to_primitive();
}
