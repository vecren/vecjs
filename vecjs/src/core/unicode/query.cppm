export module vecjs:core.unicode.query;
import :core.unicode.data;
import rstd;

using namespace rstd::prelude;

namespace {
using namespace vecjs::unicode_data;

struct Mapping {
    unsigned long long key{};
    unsigned size{};
    unsigned values[32]{};
};

auto byte(unsigned &position) -> unsigned { return static_cast<unsigned char>(Data[position++]); }

auto integer(unsigned &position) -> unsigned long long {
    unsigned long long value{};
    for (unsigned shift{};; shift += 7) {
        auto part = byte(position);
        value |= static_cast<unsigned long long>(part & 127) << shift;
        if (part < 128)
            return value;
    }
}

auto mapping(unsigned table_id, unsigned long long target, bool exact = true) -> Mapping {
    const auto &table = Tables[table_id];
    unsigned first = table.index, last = first + table.count;
    while (first < last) {
        auto middle = first + (last - first) / 2;
        if (Checkpoints[middle].key <= target)
            first = middle + 1;
        else
            last = middle;
    }
    if (first == table.index)
        return {};
    auto position = Checkpoints[first - 1].offset;
    unsigned long long key{};
    Mapping result;
    for (unsigned row{}; row < 32 && position < table.end; ++row) {
        // The first key in each indexed block is absolute; the rest are deltas.
        auto delta = integer(position);
        key = row ? key + delta : delta;
        if (key > target)
            break;
        Mapping current;
        current.key = key;
        current.size = table.width ? table.width : byte(position);
        for (unsigned i{}; i < current.size; ++i)
            current.values[i] = static_cast<unsigned>(integer(position));
        if (key == target)
            return current;
        if (!exact)
            result = current;
    }
    return result;
}

auto contains(unsigned table, unsigned cp) -> bool {
    if (cp > 0x10ffff)
        return false;
    auto entry = mapping(table, cp, false);
    return entry.size && cp - entry.key <= entry.values[0];
}

auto scalar(unsigned table, unsigned cp, unsigned fallback) -> unsigned {
    auto entry = mapping(table, cp);
    return entry.size ? entry.values[0] : fallback;
}

auto compare(slice<u16> text, const char *ascii) -> int {
    rstd::size_t index{};
    while (index < text.len().to_primitive() && ascii[index] &&
           text[usize(index)].to_primitive() == static_cast<unsigned char>(ascii[index]))
        ++index;
    if (index == text.len().to_primitive())
        return ascii[index] ? -1 : 0;
    if (!ascii[index])
        return 1;
    return text[usize(index)].to_primitive() < static_cast<unsigned char>(ascii[index]) ? -1 : 1;
}

template <rstd::size_t N>
auto alias(const Alias (&aliases)[N], slice<u16> name) -> Option<unsigned> {
    rstd::size_t first{}, last = N;
    while (first < last) {
        auto middle = first + (last - first) / 2;
        auto order = compare(name, Names + aliases[middle].name);
        if (order < 0)
            last = middle;
        else if (order > 0)
            first = middle + 1;
        else
            return Some(unsigned(aliases[middle].property));
    }
    return None<unsigned>();
}
} // namespace

export namespace vecjs::unicode {
inline constexpr unsigned version_major = 17;
inline constexpr unsigned version_minor = 0;
inline constexpr unsigned version_patch = 0;

struct CaseMapping {
    unsigned first, second, third, size;
};

struct Decomposition {
    unsigned points[18]{};
    unsigned length{};
};

auto identifier_start(unsigned cp) -> bool {
    return cp == '$' || cp == '_' || contains(ID_StartTable, cp);
}
auto identifier_continue(unsigned cp) -> bool {
    return cp == '$' || cp == '_' || cp == 0x200c || cp == 0x200d || contains(ID_ContinueTable, cp);
}
auto simple_case_fold(unsigned cp) -> unsigned { return scalar(FoldTable, cp, cp); }
auto uppercase_single_unit(unsigned cp) -> unsigned { return scalar(UpperSingleTable, cp, cp); }
auto cased(unsigned cp) -> bool { return contains(CasedTable, cp); }
auto case_ignorable(unsigned cp) -> bool { return contains(Case_IgnorableTable, cp); }

auto lowercase(unsigned cp) -> CaseMapping {
    auto entry = mapping(LowercaseTable, cp);
    return entry.size ? CaseMapping{entry.values[0], entry.values[1], entry.values[2], entry.size}
                      : CaseMapping{cp, 0, 0, 1};
}
auto uppercase(unsigned cp) -> CaseMapping {
    auto entry = mapping(UppercaseTable, cp);
    return entry.size ? CaseMapping{entry.values[0], entry.values[1], entry.values[2], entry.size}
                      : CaseMapping{cp, 0, 0, 1};
}
auto combining_class(unsigned cp) -> unsigned { return scalar(CombiningTable, cp, 0); }

auto decomposition(unsigned cp, bool compatibility) -> Decomposition {
    auto entry = mapping(DecompositionTable, cp);
    Decomposition result;
    if (entry.size && (!entry.values[0] || compatibility)) {
        result.length = entry.size - 1;
        for (unsigned i{}; i < result.length; ++i)
            result.points[i] = entry.values[i + 1];
    }
    return result;
}

auto composition(unsigned first, unsigned second) -> unsigned {
    if (first > 0x10ffff || second > 0x10ffff)
        return 0;
    auto key = (static_cast<unsigned long long>(first) << 21) | second;
    auto entry = mapping(CompositionTable, key);
    return entry.size ? entry.values[0] : 0;
}

struct RegExpProperty {
    unsigned index{};
    bool strings{};
    bool fold_in_v{};
};

auto regexp_property(slice<u16> name, slice<u16> value, bool explicit_value)
    -> Option<RegExpProperty> {
    Option<unsigned> index;
    if (!explicit_value) {
        index = alias(BinaryAliases, name);
        if (index.is_some())
            return Some(RegExpProperty{*index, false, true});
        index = alias(CategoryAliases, name);
        if (index.is_some())
            return Some(RegExpProperty{*index, false, false});
        index = alias(StringAliases, name);
        if (index.is_some())
            return Some(RegExpProperty{*index, true, true});
    } else if (!compare(name, "General_Category") || !compare(name, "gc")) {
        index = alias(CategoryAliases, value);
    } else if (!compare(name, "Script") || !compare(name, "sc")) {
        index = alias(ScriptAliases, value);
    } else if (!compare(name, "Script_Extensions") || !compare(name, "scx")) {
        index = alias(ExtensionAliases, value);
    }
    return index.is_some() ? Some(RegExpProperty{*index, false, true}) : None<RegExpProperty>();
}

auto regexp_property_contains(RegExpProperty property, unsigned cp) -> bool {
    return !property.strings && contains(property.index, cp);
}

auto regexp_property_contains_folded(RegExpProperty property, unsigned cp,
                                     bool complement_before_folding) -> bool {
    auto target = simple_case_fold(cp);
    if (regexp_property_contains(property, target) != complement_before_folding)
        return true;
    auto sources = mapping(FoldSourcesTable, target);
    for (unsigned i{}; i < sources.size; ++i)
        if (regexp_property_contains(property, sources.values[i]) != complement_before_folding)
            return true;
    return false;
}

auto regexp_fold_candidate(unsigned cp, unsigned index) -> Option<unsigned> {
    auto target = simple_case_fold(cp);
    if (!index)
        return Some(target);
    auto sources = mapping(FoldSourcesTable, target);
    return index <= sources.size ? Some(unsigned(sources.values[index - 1])) : None<unsigned>();
}

auto regexp_property_maximum_length(RegExpProperty property) -> unsigned {
    return property.strings ? StringLengths[property.index] : 1;
}

auto regexp_string_property_contains(RegExpProperty property, slice<u32> codepoints,
                                     bool ignore_case) -> bool {
    if (!property.strings)
        return false;
    auto node = StringRoots[ignore_case];
    for (auto point : codepoints) {
        auto cp = point.to_primitive();
        if (cp > 0x10ffff)
            return false;
        if (ignore_case)
            cp = simple_case_fold(cp);
        auto key = (static_cast<unsigned long long>(node) << 21) | cp;
        auto child = mapping(StringEdgesTable, key);
        if (!child.size)
            return false;
        node = child.values[0];
    }
    return (StringMasks[node] & (1u << property.index)) != 0;
}
} // namespace vecjs::unicode
