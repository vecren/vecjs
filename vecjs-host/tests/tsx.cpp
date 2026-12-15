#include <rstd/test/gtest.hpp>

import vecjs;
import rstd.test;

using namespace rstd::prelude;
using namespace rstd::literals;
using namespace vecjs;

namespace {

constexpr ParseOptions tsx{.syntax = SourceSyntax::TSX};
constexpr ParseOptions ts{.syntax = SourceSyntax::TypeScript};

void expect_number(ref<str> source, ParseOptions options, double value) {
    auto script = parse_script(source, options);
    ASSERT_TRUE(script.is_ok());
    auto parsed = script.unwrap();
    const bool modes[] = {false, true};
    for (bool bytecode : modes) {
        Runtime runtime;
        auto result = runtime.run(parsed, {.bytecode = bytecode});
        ASSERT_TRUE(result.is_ok());
        auto evaluation = result.unwrap();
        ASSERT_TRUE(!evaluation.completion().abrupt());
        ASSERT_TRUE(evaluation.completion().value().is_some());
        EXPECT_TRUE(same_value(*evaluation.completion().value(), Value::Number(value)));
    }
}

TEST(VecjsTSX, DefaultBytecodeAndInterpreterOverride) {
    auto script = parse_script("const n: number = 41; () => n + 1"_str, tsx).unwrap();
    Runtime runtime;
    auto result = runtime.run(script).unwrap();
    ASSERT_TRUE(!result.completion().abrupt());
    auto stats = runtime.bytecode_stats();
    EXPECT_TRUE(stats.script_calls > 0);
    auto called = runtime.call(*result.completion().value(), {}, {}).unwrap();
    EXPECT_TRUE(same_value(*called.completion().value(), Value::Number(42)));
    EXPECT_TRUE(runtime.bytecode_stats().calls > stats.calls);

    Runtime interpreter;
    RunOptions options{.bytecode = false};
    auto closure = interpreter.run(script, options).unwrap();
    ASSERT_TRUE(!closure.completion().abrupt());
    auto interpreted = interpreter.call(*closure.completion().value(), {}, {}, options).unwrap();
    EXPECT_TRUE(same_value(*interpreted.completion().value(), Value::Number(42)));
    EXPECT_TRUE(interpreter.bytecode_stats().instructions == 0);
}

TEST(VecjsTSX, TypedComponentAndCallbacks) {
    expect_number(R"(
        interface Base { readonly initial: number }
        interface Props extends Base { onClick?: (n: number) => void }
        type State<T> = { value: T }
        function state<T>(value: T): State<T> { return { value } }
        function jsx(component: any, props: any) { return component(props) }
        function Text({ children }: { children: number }): number { return children }
        function Counter({ initial, onClick }: Props): number {
            const count: State<number> = state<number>(initial)
            onClick?.(++count.value)
            return <Text>{count.value}</Text>
        }
        let clicked: number = 0
        const add = (n: number): void => { clicked += n }
        const result: number = <Counter initial={2} onClick={add} />
        clicked + result
    )"_str,
                  tsx, 6);
}

TEST(VecjsTSX, NestedArgumentsAndAmbiguousExpressions) {
    expect_number(R"(
        type Todo = { id: number, label?: string }
        function first<T>(items: T[]): T { return items[0] }
        const todos: Array<Todo>=[{id: 7}]
        const result = first<Array<Todo>>([todos])
        const getId = ({ id }: Todo, offset: number = 1) => id + offset
        const type = (result[0] as Todo)!
        1 < 2 && 2 > 0 ? (getId(type)) : (4 >> 1)
    )"_str,
                  ts, 8);
    expect_number("const a = 2, b = 5; (a < b ? (b) : a) + (a < b > 0)"_str, tsx, 6);
}

TEST(VecjsTSX, TypeOnlyDependencies) {
    auto parsed = parse_module(R"(
        import type { State } from "./types"
        import { type Props, Text } from "vui"
        export interface Count { value: number }
        export type Label = State<number>
        export type { Other } from "./other"
        export default function Counter({ count }: Props) {
            return <Text>{count.value}</Text>
        }
    )"_str,
                               {.syntax = SourceSyntax::TSX, .jsx_runtime = "vui/jsx-runtime"_str});
    ASSERT_TRUE(parsed.is_ok());
    auto module = parsed.unwrap();
    EXPECT_TRUE(module.module_requests().len() == usize(2));
    EXPECT_TRUE(module.import_entries().len() == usize(2));
    EXPECT_TRUE(module.export_entries().len() == usize(1));
    for (const auto &request : module.module_requests())
        EXPECT_TRUE(request.specifier == JsString::from_utf8("vui"_str) ||
                    request.specifier == JsString::from_utf8("vui/jsx-runtime"_str));
}

TEST(VecjsTSX, GenericTagsAndOptionalParameters) {
    expect_number(R"(
        const jsx = (type: any, props: any) => type(props)
        function Value<T>({ children }: { children: T }): T { return children }
        const render = (index?: number) => <Value<number>>{index ?? 5}</Value>
        render(2) + render()
    )"_str,
                  tsx, 7);
    EXPECT_TRUE(parse_script("<Value<number>/>"_str, {.syntax = SourceSyntax::JSX}).is_err());
}

TEST(VecjsTSX, IsolationAndDiagnostics) {
    auto typed = "function App({title}: {title: string}) { return <Text>{title}</Text> }"_str;
    EXPECT_TRUE(parse_script(typed).is_err());
    EXPECT_TRUE(parse_script(typed, {.syntax = SourceSyntax::JSX}).is_err());
    EXPECT_TRUE(parse_script(typed, ts).is_err());
    EXPECT_TRUE(parse_script(typed, tsx).is_ok());
    EXPECT_TRUE(parse_module("enum Mode { First, Second }"_str, tsx).is_err());
    EXPECT_TRUE(parse_script("interface Bad { value: }"_str, tsx).is_err());
    EXPECT_TRUE(parse_script("const x = (v: number)"_str, tsx).is_err());
    EXPECT_TRUE(parse_script("type T = string | ;"_str, tsx).is_err());
    auto failure = parse_script("type T = number; const x: = 1"_str, tsx);
    ASSERT_TRUE(failure.is_err());
    auto diagnostic = failure.unwrap_err();
    EXPECT_TRUE(diagnostic.kind == DiagnosticKind::SyntaxError);
    EXPECT_TRUE(diagnostic.span.begin == usize(26));
    auto depth =
        parse_script("type T = A<B<C<D<E>>>>"_str, {.max_depth = 3, .syntax = SourceSyntax::TSX});
    ASSERT_TRUE(depth.is_err());
    EXPECT_TRUE(depth.unwrap_err().kind == DiagnosticKind::ResourceLimit);
}

} // namespace
