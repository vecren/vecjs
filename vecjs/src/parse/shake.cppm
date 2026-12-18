module vecjs:parse.shake;
import :parse.ast;
import rstd;

using namespace rstd::prelude;
using namespace rstd::literals;

namespace vecjs {

class ModuleShaker {
    struct Candidate {
        Span span;
        Vec<usize> dependencies;
        bool live{};
    };
    using Item = PreparedModule::Item;

    static auto pure(const Script &script, ExpressionId id) -> bool {
        const auto &data = script.expression(id).data;
        if (data.is_Parenthesized())
            return pure(script, data.as_Parenthesized().inner);
        if (data.is_Array()) {
            for (const auto &entry : data.as_Array().elements)
                if (entry && (entry->spread || !pure(script, entry->expression)))
                    return false;
            return true;
        }
        if (data.is_Object()) {
            for (const auto &entry : data.as_Object().entries) {
                if (!entry.is_Property())
                    return false;
                const auto &property = entry.as_Property();
                if (property.computed || !pure(script, property.value))
                    return false;
            }
            return true;
        }
        return data.is_Literal() || data.is_RegExp() || data.is_Function() ||
               (data.is_Template() && data.as_Template().substitutions.is_empty());
    }
    static auto binding(const Script &script, const StatementData &statement) -> const JsString * {
        if (statement.is_Function()) {
            const auto &fn = script.function(statement.as_Function().function);
            return fn.name ? &*fn.name : nullptr;
        }
        if (!statement.is_Variable())
            return nullptr;
        const auto &decl = statement.as_Variable();
        if (decl.kind == DeclarationKind::Var || is_resource_binding(decl.kind) ||
            decl.declarations.len() != usize(1))
            return nullptr;
        const auto &entry = decl.declarations[usize()];
        if (entry.initializer && !pure(script, *entry.initializer))
            return nullptr;
        return script.binding_identifier(entry.pattern);
    }

  public:
    static auto removed(const Script &script, slice<Item> items, Option<slice<JsString>> used)
        -> Vec<Span> {
        rstd::collections::HashMap<String, usize> declarations;
        rstd::collections::HashSet<String> requested;
        if (used)
            for (const auto &name : *used)
                requested.insert(name.to_utf8_lossy());
        Vec<Candidate> candidates;
        Vec<Option<usize>> owners;
        auto exports = script.export_entries();
        auto statements = script.statements();
        for (usize i{}; i + usize(1) < items.len(); ++i) {
            const auto &item = items[i];
            const auto &end = items[i + usize(1)];
            owners.push(None<usize>());
            if (item.statements == end.statements)
                continue;
            if (item.exports != end.exports &&
                (!used || requested.contains(exports[item.exports].export_name.to_utf8_lossy())))
                continue;
            const auto &stmt = script.statement(statements[item.statements]);
            auto *name = binding(script, stmt.data);
            if (!name)
                continue;
            auto index = candidates.len();
            owners[i] = Some(usize(index));
            (void)declarations.insert(name->to_utf8_lossy(), usize(index));
            candidates.push(Candidate{{item.start, stmt.span.end}, {}});
        }

        Vec<usize> work;
        auto mark = [&](usize index) {
            if (!candidates[index].live) {
                candidates[index].live = true;
                work.push(usize(index));
            }
        };
        // References include nested functions. Shadowing may keep an extra declaration.
        for (usize i{}; i < owners.len(); ++i) {
            const auto &item = items[i];
            const auto &end = items[i + usize(1)];
            if (item.statements == end.statements) {
                for (auto j = item.exports; j < end.exports; ++j)
                    if (exports[j].kind == ExportKind::Local)
                        if (auto target = declarations.get(exports[j].local_name.to_utf8_lossy()))
                            mark(**target);
            }
            for (auto j = item.expressions; j < end.expressions; ++j) {
                auto *name = script.identifier_name(ExpressionId{j});
                if (!name)
                    continue;
                if (name->equals_ascii("eval"_str))
                    return {};
                auto target = declarations.get(name->to_utf8_lossy());
                if (!target)
                    continue;
                if (!owners[i])
                    mark(**target);
                else if (*owners[i] != **target)
                    candidates[*owners[i]].dependencies.push(usize(**target));
            }
        }
        while (auto live = work.pop())
            for (auto dependency : candidates[*live].dependencies)
                mark(dependency);

        Vec<Span> spans;
        for (const auto &candidate : candidates)
            if (!candidate.live)
                spans.push(Span(candidate.span));
        return spans;
    }
};
} // namespace vecjs
