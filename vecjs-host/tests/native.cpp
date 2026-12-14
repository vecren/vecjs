#include <rstd/test/gtest.hpp>

import vecjs;
import vecjs.host;
import rstd.test;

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
