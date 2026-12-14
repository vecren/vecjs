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
                            NativeMember<&Item::values, "values">,
                            NativeMember<&Item::active, "active">>{};
    }
    static constexpr auto describe(Mode *) {
        using namespace vecjs::host;
        return NativeEnum<NativeCase<Mode::Full, "Full">, NativeCase<Mode::Mini, "Mini">>{};
    }
    static constexpr auto describe(Tree *) {
        using namespace vecjs::host;
        return NativeRecord<NativeMember<&Tree::value, "value">,
                            NativeMember<&Tree::children, "children">>{};
    }
};

auto echo(Item item) -> Item {
    ++calls;
    return item;
}
auto tree(Tree value) -> Tree { return value; }
auto count(u32 value) -> u32 { return value; }

auto collector(Runtime &runtime) {
    return runtime.make_host_function("collect"_str, 0,
                                      [](HostContext context, Value, slice<Value>,
                                         slice<Value>) -> Result<Completion, Diagnostic> {
                                          context->collect();
                                          return Ok(Completion::normal(Value{}));
                                      });
}

void check_module(slice<host::NativeFunction> functions, ref<str> source) {
    Runtime runtime;
    auto root = JsString::from_utf8("/"_str);
    host::FileModuleLoader loader(root);
    host::NativeModule module{"app/test"_str, functions};
    ASSERT_TRUE(module.install(runtime, loader).is_ok());
    auto collect = collector(runtime);
    ASSERT_TRUE(collect.is_ok());
    Vec<HostModuleExport> exports;
    exports.push({JsString::from_utf8("collect"_str), collect.unwrap()});
    ASSERT_TRUE(
        loader.register_builtin(JsString::from_utf8("app/gc"_str), rstd::move(exports)).is_ok());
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

struct UserId {
    u16 value;
};
struct NamedId {
    UserId id;
};
struct Query {
    Option<NamedId> owner;
    Vec<NamedId> entries;
    float width;
    f32 height;
    double x;
    f64 y;
    i8 signed8;
    u8 unsigned8;
    i16 signed16;
    u16 unsigned16;
    unsigned key;
};

auto user(u16 value) -> Result<UserId, String> {
    if (!value.to_primitive())
        return Err(String::make("zero id"_str));
    return Ok(UserId{value});
}
auto number_from_id(const UserId &id) -> Result<u16, String> {
    if (id.value == u16(13))
        return Err(String::make("reserved id"_str));
    return Ok(u16(id.value));
}
auto named(UserId value) -> NamedId { return {value}; }
auto unnamed(NamedId value) -> UserId { return value.id; }
auto query(Query value) -> Query {
    ++calls;
    return value;
}
auto accept_id(UserId value) -> u16 { return value.value; }
auto create_id(u16 value) -> UserId { return {value}; }

using host::NativeConversion;
using host::NativeMember;
using host::NativeRecord;

struct QueryTypes {
    static constexpr auto describe(UserId *) {
        return NativeConversion<u16, &user, &number_from_id>{};
    }
    static constexpr auto describe(NamedId *) {
        return NativeConversion<UserId, &named, &unnamed>{};
    }
    static constexpr auto describe(Query *) {
        return NativeRecord<
            NativeMember<&Query::owner, "owner">, NativeMember<&Query::entries, "entries">,
            NativeMember<&Query::width, "width">, NativeMember<&Query::height, "height">,
            NativeMember<&Query::x, "x">, NativeMember<&Query::y, "y">,
            NativeMember<&Query::signed8, "signed8">, NativeMember<&Query::unsigned8, "unsigned8">,
            NativeMember<&Query::signed16, "signed16">,
            NativeMember<&Query::unsigned16, "unsigned16">, NativeMember<&Query::key, "key">>{};
    }
    static constexpr auto path(unsigned i) -> ref<str> {
        return i == 0 ? "test.query(value)"_str : "test.query(result)"_str;
    }
};
struct ReadId {
    static constexpr auto describe(UserId *) { return NativeConversion<u16, &user, nullptr>{}; }
};
struct WriteId {
    static constexpr auto describe(UserId *) {
        return NativeConversion<u16, nullptr, &number_from_id>{};
    }
};

struct Ids {
    Vec<u16> items;
};
struct Batch {
    Vec<Option<Ids>> groups;
};
auto read_ids(Vec<u16> items) -> Ids { return {rstd::move(items)}; }
auto write_ids(Ids ids) -> Vec<u16> { return rstd::move(ids.items); }
auto batch(Batch input) -> Batch { return input; }
struct BatchTypes {
    static constexpr auto describe(Ids *) {
        return NativeConversion<Vec<u16>, &read_ids, &write_ids>{};
    }
    static constexpr auto describe(Batch *) {
        return NativeRecord<NativeMember<&Batch::groups, "groups">>{};
    }
};

TEST(VecjsNative, CustomConversionsAndNumberBounds) {
    const host::NativeFunction functions[]{
        host::NativeFunction::typed<&query, QueryTypes>("query"_str),
        host::NativeFunction::typed<&accept_id, ReadId>("accept"_str),
        host::NativeFunction::typed<&batch, BatchTypes>("batch"_str),
        host::NativeFunction::typed<&create_id, WriteId>("create"_str)};
    calls = 0;
    check_module(slice<host::NativeFunction>::from_array(functions), R"(
        import { query, accept, batch, create } from "app/test"
        const q = {owner: null, entries:[1,2], width:1.25, height:-0.5, x:1.e200, y:-2.5,
            signed8:-128, unsigned8:255, signed16:-32768, unsigned16:65535, key:4294967295}
        const out = query({...q, owner: 9})
        if (out.owner !== 9 || out.entries[1] !== 2 || out.height !== -0.5 || out.x !== q.x ||
            out.y !== -2.5 || out.key !== q.key || out.signed8 !== -128 || out.signed16 !== -32768) throw 1
        if (accept(4) !== 4 || create(2) !== 2) throw 2
        const groups = batch({groups: [[1,2], null, [65535]]}).groups
        if (groups[0][1] !== 2 || groups[1] !== null || groups[2][0] !== 65535) throw 6
        function reject(value, text) {
            try { query({...q,...value}) }
            catch(e) { if (e instanceof TypeError && String(e).includes(text)) return; throw e }
            throw 3
        }
        reject({entries:[1,0]}, "test.query(value).entries[1]: zero id")
        reject({entries:[13]}, "test.query(result).entries[0]: reserved id")
        reject({owner:0}, "test.query(value).owner: zero id")
        reject({signed8:128}, ".signed8")
        reject({unsigned8:-1}, ".unsigned8")
        reject({signed16:32768}, ".signed16")
        reject({unsigned16:3.5}, ".unsigned16")
        reject({key:4294967296}, ".key")
        reject({width:1.e40}, ".width")
        reject({height:Infinity}, ".height")
        reject({x:NaN}, ".x")
        reject({y:-Infinity}, ".y")
        const thrown = {}
        try { query({...q, get owner(){ throw thrown } }); throw 4 } catch(e) { if(e !== thrown) throw 5 }
    )"_str);
    EXPECT_EQ(calls, 2);
}

auto signed64(i64 value) -> i64 { return value; }
auto unsigned64(u64 value) -> u64 { return value; }
auto too_small() -> i64 { return i64(-9007199254740992LL); }
auto too_large() -> u64 { return u64(9007199254740992ULL); }

TEST(VecjsNative, SafeIntegerNumbers) {
    const host::NativeFunction functions[]{
        host::NativeFunction::typed<&signed64>("signed64"_str),
        host::NativeFunction::typed<&unsigned64>("unsigned64"_str),
        host::NativeFunction::typed<&too_small>("tooSmall"_str),
        host::NativeFunction::typed<&too_large>("tooLarge"_str)};
    check_module(slice<host::NativeFunction>::from_array(functions), R"(
        import { signed64, unsigned64, tooSmall, tooLarge } from "app/test"
        const max = 9007199254740991
        if (signed64(-max) !== -max || signed64(max) !== max ||
            unsigned64(max) !== max || unsigned64(0) !== 0) throw 1
        function reject(fn) {
            try { fn() }
            catch(e) { if (e instanceof TypeError && String(e).includes("safe JavaScript integer")) return; throw e }
            throw 2
        }
        reject(() => signed64(max + 1))
        reject(() => signed64(-max - 1))
        reject(() => signed64(0.25))
        reject(() => unsigned64(-1))
        reject(() => unsigned64(max + 1))
        reject(tooSmall)
        reject(tooLarge)
    )"_str);
}

TEST(VecjsNative, DecodeOutsideHostFunction) {
    Runtime runtime;
    auto collect = collector(runtime).unwrap();
    Value args[]{collect.value()};
    auto make = runtime
                    .run(parse_script(R"(
        (function(collect) {
            let reads = 0;
            return {
                get data() {
                    ++reads;
                    return {value: 2, get children() {
                        return [{get value() {collect(); return 3}, children: []}]
                    }}
                },
                get invalid() {return {get value() {throw "getter failed"}, children: []}},
                get count() {return reads}
            }
        })
    )"_str)
                             .unwrap())
                    .unwrap();
    auto object =
        runtime.call(*make.completion().value(), {}, slice<Value>::from_array(args)).unwrap();
    auto props = *object.completion().value();
    auto data = runtime.get(props, JsString::from_utf8("data"_str)).unwrap();
    auto node =
        host::decode_native<Tree, Types>(runtime, *data.completion().value(), "item.data"_str);
    ASSERT_TRUE(node.is_ok() && node->value == i32(2) && node->children.len() == usize(1));
    EXPECT_TRUE(node->children[usize()].value == i32(3));
    auto reads = runtime.get(props, JsString::from_utf8("count"_str)).unwrap();
    EXPECT_EQ(reads.completion().value()->as_Number().value, 1.);
    auto failed = runtime.get(props, JsString::from_utf8("invalid"_str)).unwrap();
    auto failure =
        host::decode_native<Tree, Types>(runtime, *failed.completion().value(), "item.invalid"_str);
    EXPECT_TRUE(failure.is_err() && failure.unwrap_err().as_str() == "getter failed"_str);
    auto numeric = host::decode_native<UserId, ReadId>(runtime, Value::Number(8), "item.id"_str);
    EXPECT_TRUE(numeric.is_ok() && numeric->value == u16(8));
    auto invalid = host::decode_native<UserId, ReadId>(runtime, Value::Number(0), "item.id"_str);
    EXPECT_TRUE(invalid.is_err() && invalid.unwrap_err().as_str() == "item.id: zero id"_str);
    auto value = runtime.get(props, JsString::from_utf8("missing"_str));
    EXPECT_TRUE(value.is_ok() && value->completion().value()->is_Undefined());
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
    const host::NativeFunction functions[]{
        host::NativeFunction::typed<&echo, host::Serde>("echo"_str),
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
    static const host::NativeFunction functions[]{
        host::NativeFunction::typed<&repeat>("repeat"_str)};
    const host::NativeModule module{"app/test"_str,
                                    slice<host::NativeFunction>::from_array(functions)};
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
        auto entry =
            loader.load(host::FileModuleLoader::inline_path(root), script.unwrap()).unwrap();
        auto graph = runtime.link_module_graph(loader.graph(), entry).unwrap();
        ASSERT_TRUE(!runtime.evaluate_module_graph(graph).unwrap().completion().abrupt());
        EXPECT_EQ(calls, i + 1);
    }
}
} // namespace

int main(int argc, char **argv) {
    rstd::env::args_init(argc, argv);
    return rstd::test::run_registered().to_primitive();
}
