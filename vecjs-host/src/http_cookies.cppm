export module vecjs.host:http_cookies;
export import lihttpto;
using namespace rstd::prelude;
using namespace rstd::literals;
export namespace vecjs::host {
struct CookieDomains {
    Vec<String> domains;
    auto is_public_suffix(ref<str> domain) const -> bool {
        for (const auto& allowed : domains)
            if (domain == allowed.as_str() || domain.ends_with(rstd::format(".{}", allowed).as_str())) return false;
        return true;
    }
};
}
export namespace rstd {
template<> struct Impl<lihttpto::PublicSuffixPolicy, vecjs::host::CookieDomains>
    : ImplBase<vecjs::host::CookieDomains> {
    auto is_public_suffix(ref<str> domain) const -> bool { return this->self().is_public_suffix(domain); }
};
}
