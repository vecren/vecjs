#include <rstd/test/gtest.hpp>

import vecjs;
import vecjs.host;
import rstd.test;
#if defined(LITO_FEAT_SERDE)
import rstd.serde;
#endif

using namespace rstd::prelude;
using namespace rstd::literals;
using namespace vecjs;

namespace {
int calls = 0;

auto repeat(String text, i32 count, bool enabled) -> String {
    ++calls;
    if (!enabled)
        return {};
    return rstd::format("{}:{}", text.as_str(), count);
}

enum class Mode { Full, Mini };
struct Item {
    String name;
    Mode mode;
    Vec<Option<u32>> values;
    Option<bool> active;
};
struct Tree {
    i32 value;
    Vec<Tree> children;
};
struct Types {
    static constexpr auto describe(Item *) {
        using namespace vecjs::host;
        return NativeRecord<NativeMember<&Item::name, "name">, NativeMember<&Item::mode, "mode">,
                            NativeMember<&Item::values, "values">, NativeMember<&Item::active, "active">>{};
    }
    static constexpr auto describe(Mode *) {
        using namespace vecjs::host;
        return NativeEnum<NativeCase<Mode::Full, "Full">, NativeCase<Mode::Mini, "Mini">>{};
    }
    static constexpr auto describe(Tree *) {
        using namespace vecjs::host;
        return NativeRecord<NativeMember<&Tree::value, "value">, NativeMember<&Tree::children, "children">>{};
    }
};

auto echo(Item item) -> Item {
    ++calls;
    return item;
}
auto tree(Tree value) -> Tree { return value; }
auto count(u32 value) -> u32 { return value; }

void check_module(slice<host::NativeFunction> functions, ref<str> source) {
    Runtime runtime;
    auto root = JsString::from_utf8("/"_str);
    host::FileModuleLoader loader(root);
    host::NativeModule module{"app/test"_str, functions};
    ASSERT_TRUE(module.install(runtime, loader).is_ok());
    auto collect = runtime.make_host_function("collect"_str, 0, [](
        HostContext context, Value, slice<Value>, slice<Value>) -> Result<Completion, Diagnostic> {
        context->collect();
        return Ok(Completion::normal(Value{}));
    });
    ASSERT_TRUE(collect.is_ok());
    Vec<HostModuleExport> exports;
    exports.push({JsString::from_utf8("collect"_str), collect.unwrap()});
    ASSERT_TRUE(loader.register_builtin(JsString::from_utf8("app/gc"_str), rstd::move(exports)).is_ok());
    auto script = parse_module(source);
    ASSERT_TRUE(script.is_ok());
    auto entry = loader.load(host::FileModuleLoader::inline_path(root), script.unwrap()).unwrap();
    auto graph = runtime.link_module_graph(loader.graph(), entry).unwrap();
    auto result = runtime.evaluate_module_graph(graph);
    ASSERT_TRUE(result.is_ok());
    ASSERT_FALSE(result->completion().abrupt());
}

TEST(VecjsNative, RecordsEnumsAndContainers) {
    const host::NativeFunction functions[]{host::NativeFunction::typed<&echo, Types>("echo"_str),
                                           host::NativeFunction::typed<&tree, Types>("tree"_str),
                                           host::NativeFunction::typed<&count>("count"_str)};
    calls = 0;
    check_module(slice<host::NativeFunction>::from_array(functions), R"(
        import { echo, tree, count } from "app/test"
        import { collect } from "app/gc"
        let reads = 0
        const value = echo({get name() { ++reads; return "hi" }, mode:"Full", values:[0, null, 4294967295], active:false})
        if (reads !== 1 || value.name !== "hi" || value.mode !== "Full" || value.active !== false) throw 1
        if (!Array.isArray(value.values) || value.values[1] !== null || value.values[2] !== 4294967295) throw 2
        if (count(4294967295) !== 4294967295) throw 3
        const child = {value:1,children:[]}
        if (tree({value:0, children:[child,child]}).children[1].value !== 1) throw 4
        function rejects(fn) {
            try { fn() } catch(e) { if (e instanceof TypeError) return; throw e }
            throw 5
        }
        rejects(() => echo({name:"hi", mode:"Full", values:[]}))
        rejects(() => echo({...value, mode:"invalid"}))
        rejects(() => echo({...value, values:[-1]}))
        rejects(() => echo({...value, values:{length:0}}))
        rejects(() => echo({...value, values:new Array(100001)}))
        rejects(() => echo({...value, active:undefined}))
        rejects(() => count(4294967296))
        rejects(() => count(0.5))
        const cycle = {value:0, children:[]}
        cycle.children.push(cycle)
        rejects(() => tree(cycle))
        const error = {}
        try { echo({get name() { throw error } }); throw 6 }
        catch(e) { if (e !== error) throw 7 }
        const fresh = tree({value:1, get children() {
            return [{get value() { collect(); return 2 }, children:[]}]
        }})
        if (fresh.children[0].value !== 2) throw 8
        let deep = child
        for (let i = 0; i < 32; ++i) deep = {value:i, children:[deep]}
        rejects(() => tree(deep))
    )"_str);
    EXPECT_EQ(calls, 1);
}

#if defined(LITO_FEAT_SERDE)
constexpr auto rstd_serde_definition(Mode *) {
    using namespace rstd::serde;
    return EnumDefinition<Mode, "Mode", Direction::Both, Variant<Mode::Full, "full">,
                          Variant<Mode::Mini, "small">>{};
}
constexpr auto rstd_serde_definition(Item *) {
    using namespace rstd::serde;
    return RecordDefinition<Item, "Item", Direction::Both, UnknownFieldPolicy::Reject,
                            Member<&Item::name, "label", FieldPolicy::Required, "name">,
                            Member<&Item::mode, "mode">, Member<&Item::values, "values">,
                            Member<&Item::active, "active", FieldPolicy::Defaulted>>{};
}
constexpr auto rstd_serde_definition(Tree *) {
    using namespace rstd::serde;
    return RecordDefinition<Tree, "Tree", Direction::Both, UnknownFieldPolicy::Reject,
                            Member<&Tree::value, "value">, Member<&Tree::children, "children">>{};
}

TEST(VecjsNative, SerdeUsesModelDefinitions) {
    const host::NativeFunction functions[]{host::NativeFunction::typed<&echo, host::Serde>("echo"_str),
                                           host::NativeFunction::typed<&tree, host::Serde>("tree"_str)};
    calls = 0;
    check_module(slice<host::NativeFunction>::from_array(functions), R"(
        import { echo, tree } from "app/test"
        import { collect } from "app/gc"
        let reads = 0
        const item = echo({get name(){ ++reads; collect(); return "one" }, mode:"small", values:[null, 4294967295]})
        if (reads !== 1 || item.label !== "one" || "name" in item || item.active !== null) throw 1
        if (item.mode !== "small" || item.values[0] !== null || item.values[1] !== 4294967295) throw 2
        const child = {value:1, children:[]}
        if (tree({value:0, children:[child,child]}).children[1].value !== 1) throw 3
        function rejects(fn) {
            try { fn() } catch(e) { if (e instanceof TypeError) return; throw e }
            throw 4
        }
        rejects(() => echo({...item, name:"duplicate"}))
        rejects(() => echo({...item, unknown:0}))
        rejects(() => echo({...item, mode:"Mini"}))
        rejects(() => echo({...item, values:[1.5]}))
        rejects(() => echo({...item, values:[4294967296]}))
        rejects(() => echo({...item, active:undefined}))
        let nested = child
        for (let i = 0; i < 7; ++i) nested = {value:i, children:[nested]}
        if (tree(nested).value !== 6) throw 9
        rejects(() => tree({value:7, children:[nested]}))
        child.children.push(child)
        rejects(() => tree(child))
        const error = {}
        try { echo({...item, get values() { throw error } }); throw 5 }
        catch(e) { if (e !== error) throw 6 }
        try { echo(new Proxy(item, {ownKeys(){ throw error }})); throw 7 }
        catch(e) { if (e !== error) throw 8 }
    )"_str);
    EXPECT_EQ(calls, 1);
}
#endif

TEST(VecjsNative, InstallAndValidatePerRuntime) {
    static const host::NativeFunction functions[]{host::NativeFunction::typed<&repeat>("repeat"_str)};
    const host::NativeModule module{"app/test"_str, slice<host::NativeFunction>::from_array(functions)};
    calls = 0;
    for (int i = 0; i < 2; ++i) {
        Runtime runtime;
        auto root = JsString::from_utf8("/"_str);
        host::FileModuleLoader loader(root);
        ASSERT_TRUE(module.install(runtime, loader).is_ok());
        ASSERT_TRUE(module.install(runtime, loader).is_err());
        auto script = parse_module(R"(
            import { repeat } from "app/test"
            if (repeat.length !== 3 || repeat("abc", -3, true) !== "abc:-3") throw 1
            for (const args of [["x", 3.5, true], ["x", 2, 0], ["\ud800", 2, true], []]) {
                try {
                    repeat(...args)
                    throw 2
                } catch (e) {
                    if (!(e instanceof TypeError)) throw e
                }
            }
        )"_str);
        ASSERT_TRUE(script.is_ok());
        auto entry = loader.load(host::FileModuleLoader::inline_path(root), script.unwrap()).unwrap();
        auto graph = runtime.link_module_graph(loader.graph(), entry).unwrap();
        ASSERT_TRUE(!runtime.evaluate_module_graph(graph).unwrap().completion().abrupt());
        EXPECT_EQ(calls, i + 1);
    }
}
}

int main(int argc, char **argv) {
    rstd::env::args_init(argc, argv);
    return rstd::test::run_registered().to_primitive();
}
