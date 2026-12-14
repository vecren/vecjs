export module vecjs:core.unicode.query;
import liunicode;
using namespace rstd::prelude;
namespace {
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

} // namespace

export namespace vecjs::unicode {
using liunicode::CaseMapping;
using liunicode::Decomposition;
using liunicode::simple_case_fold;
using liunicode::version_major;
using liunicode::version_minor;
using liunicode::version_patch;
auto uppercase_single_unit(unsigned cp) -> unsigned {
    auto mapped = liunicode::uppercase(cp);
    return cp <= 0xffff && mapped.size == 1 && mapped.first <= 0xffff ? mapped.first : cp;
}
using liunicode::case_ignorable;
using liunicode::cased;
using liunicode::combining_class;
using liunicode::composition;
using liunicode::decomposition;
using liunicode::lowercase;
using liunicode::uppercase;
auto identifier_start(unsigned cp) -> bool {
    if (cp < 128)
        return cp == '$' || cp == '_' || rstd::ascii::is_alpha(u8(cp));
    return liunicode::id_start(cp);
}
auto identifier_continue(unsigned cp) -> bool {
    if (cp < 128)
        return identifier_start(cp) || rstd::ascii::is_digit(u8(cp));
    return cp == 0x200c || cp == 0x200d || liunicode::id_continue(cp);
}
struct RegExpProperty {
    liunicode::Property value{};
    bool strings{};
    bool fold_in_v{};
};
auto regexp_property(slice<u16> name, slice<u16> value, bool explicit_value)
    -> Option<RegExpProperty> {
    using G = liunicode::PropertyGroup;
    Option<liunicode::Property> found;
    if (!explicit_value) {
        if (!compare(name, "WSpace"))
            return None<RegExpProperty>();
        found = liunicode::property(G::Binary, name);
        if (found.is_some())
            return Some(RegExpProperty{*found, false, true});
        found = liunicode::property(G::GeneralCategory, name);
        if (found.is_some())
            return Some(RegExpProperty{*found, false, false});
        found = liunicode::property(G::Strings, name);
        if (found.is_some())
            return Some(RegExpProperty{*found, true, true});
    } else if (!compare(name, "General_Category") || !compare(name, "gc")) {
        found = liunicode::property(G::GeneralCategory, value);
    } else if (!compare(name, "Script") || !compare(name, "sc")) {
        found = liunicode::property(G::Script, value);
    } else if (!compare(name, "Script_Extensions") || !compare(name, "scx")) {
        found = liunicode::property(G::ScriptExtensions, value);
    }
    return found.is_some() ? Some(RegExpProperty{*found, false, true}) : None<RegExpProperty>();
}
auto regexp_property_contains(RegExpProperty property, unsigned cp) -> bool {
    return property.value.contains(cp);
}
auto regexp_fold_candidate(unsigned cp, unsigned index) -> Option<unsigned> {
    return liunicode::fold_candidate(cp, index);
}
auto regexp_property_contains_folded(RegExpProperty property, unsigned cp,
                                     bool complement_before_folding) -> bool {
    for (unsigned index{};; ++index) {
        auto candidate = liunicode::fold_candidate(cp, index);
        if (candidate.is_none())
            return false;
        if (property.value.contains(*candidate) != complement_before_folding)
            return true;
    }
}
auto regexp_property_maximum_length(RegExpProperty property) -> unsigned {
    return property.value.maximum_length();
}
auto regexp_string_property_contains(RegExpProperty property, slice<u32> codepoints,
                                     bool ignore_case) -> bool {
    return property.value.contains_sequence(codepoints, ignore_case);
}
} // namespace vecjs::unicode
