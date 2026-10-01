module;
#include <rstd/macro.hpp>

export module vecjs:builtins.symbol;
import :builtins.common;
import rstd;
using namespace rstd::prelude;
using namespace rstd::literals;

export namespace vecjs::builtins::symbol {
inline auto handles(NativeFunction function) -> bool {
    return function >= NativeFunction::Symbol && function <= NativeFunction::SymbolToPrimitive;
}
template <class Context>
auto invoke(Context &context, NativeFunction function, Value receiver, slice<Value> args,
            Value new_target, Span span) -> Result<Completion, Diagnostic> {
    if (function == NativeFunction::Symbol && !new_target.is_Undefined())
        return Ok(context.type_error("Symbol cannot be constructed"_str));
    auto first = argument(args, 0);
    if (function == NativeFunction::Symbol || function == NativeFunction::SymbolFor) {
        Option<JsString> description;
        if (function == NativeFunction::SymbolFor || !first.is_Undefined()) {
            auto value = rstd_try(coercion::to_string(context, first, span));
            if (value.abrupt())
                return Ok(rstd::move(value));
            description = Some(JsString(value.value()->as_String().value));
        }
        return normal(Value::Symbol(function == NativeFunction::SymbolFor
                                        ? context.symbols().for_key(*description)
                                        : JsSymbol::create(rstd::move(description))));
    }
    if (function == NativeFunction::SymbolKeyFor) {
        if (!first.is_Symbol())
            return Ok(context.type_error("Symbol.keyFor requires a Symbol"_str));
        auto key = context.symbols().key_for(first.as_Symbol().value);
        return normal(key.is_some() ? Value::String(*key) : Value{});
    }
    if (receiver.is_Object()) {
        auto primitive = context.heap().primitive_value(receiver.as_Object().id).unwrap();
        if (primitive.is_some())
            receiver = *primitive;
    }
    if (!receiver.is_Symbol())
        return Ok(context.type_error("incompatible Symbol receiver"_str));
    const auto &value = receiver.as_Symbol().value;
    if (function == NativeFunction::SymbolDescription)
        return normal(value.description().is_some() ? Value::String(*value.description())
                                                    : Value{});
    if (function == NativeFunction::SymbolToString)
        return normal(Value::String(value.descriptive_string()));
    return normal(receiver);
}
template <class Context> void initialize(Context &context, ObjectId global) {
    auto &heap = context.heap();
    auto prototype = context.intrinsics().symbol_prototype;
    auto constructor = context.make_function(NativeFunction::Symbol, "Symbol"_str, 0);
    auto id = constructor.value().as_Object().id;
    data(heap, global, "Symbol"_str, constructor.value());
    data(heap, prototype, "constructor"_str, constructor.value());
    (void)heap
        .define_data_property(
            id, {text("prototype"_str), Value::Object(prototype), false, false, false})
        .unwrap();
    method(context, id, NativeFunction::SymbolFor, "for"_str, 1);
    method(context, id, NativeFunction::SymbolKeyFor, "keyFor"_str, 1);
    method(context, prototype, NativeFunction::SymbolToString, "toString"_str, 0);
    method(context, prototype, NativeFunction::SymbolValueOf, "valueOf"_str, 0);
    auto description =
        context.make_function(NativeFunction::SymbolDescription, "get description"_str, 0);
    (void)heap
        .define_accessor_property(
            prototype, {text("description"_str), description.value(), Value{}, false, true})
        .unwrap();
    auto primitive =
        context.make_function(NativeFunction::SymbolToPrimitive, "[Symbol.toPrimitive]"_str, 1);
    (void)heap
        .define_data_property(prototype,
                              {context.symbols().well_known(WellKnownSymbol::ToPrimitive),
                               primitive.value(), false, false, true})
        .unwrap();
    (void)heap
        .define_data_property(prototype,
                              {context.symbols().well_known(WellKnownSymbol::ToStringTag),
                               Value::String(text("Symbol"_str)), false, false, true})
        .unwrap();
    for (unsigned i = 0; i < static_cast<unsigned>(WellKnownSymbol::Count); ++i) {
        auto known = static_cast<WellKnownSymbol>(i);
        (void)heap
            .define_data_property(id, {text(symbol_name(known)),
                                       Value::Symbol(context.symbols().well_known(known)), false,
                                       false, false})
            .unwrap();
    }
}
} // namespace vecjs::builtins::symbol
