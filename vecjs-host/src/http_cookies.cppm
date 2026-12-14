export module vecjs.host:http_cookies;
export import lifetchto.http;
using namespace rstd::prelude;
using namespace rstd::literals;
export namespace vecjs::host {
struct CookieDomains {
    Vec<String> domains;
    auto is_public_suffix(ref<str> domain) const -> bool {
        for (const auto &allowed : domains)
            if (domain == allowed.as_str() ||
                domain.ends_with(rstd::format(".{}", allowed).as_str()))
                return false;
        return true;
    }
};
class ScopedCookieJar {
    struct Fields {
        lihttpto::CookieStorage storage;
        bool closed{};
        explicit Fields(lihttpto::CookieOptions options) : storage(rstd::move(options)) {}
    };
    rstd::sync::Arc<rstd::sync::Mutex<Fields>> fields_;
    explicit ScopedCookieJar(rstd::sync::Arc<rstd::sync::Mutex<Fields>> fields)
        : fields_(rstd::move(fields)) {}

  public:
    explicit ScopedCookieJar(lihttpto::CookieOptions options)
        : fields_(rstd::sync::Arc<rstd::sync::Mutex<Fields>>::make(Fields(rstd::move(options)))) {}
    auto clone() const -> ScopedCookieJar { return ScopedCookieJar(fields_.clone()); }
    auto select(const lihttpto::Url &target, i64 now) const
        -> lifetchto::Result<lihttpto::CookieHeader> {
        auto fields = fields_->lock().unwrap();
        if (fields->closed)
            return Err(lifetchto::Error::Closed());
        return Ok(fields->storage.select(target, now));
    }
    auto set(const lihttpto::Url &target, const lihttpto::SetCookie &cookie, i64 now) const
        -> bool {
        auto fields = fields_->lock().unwrap();
        return !fields->closed && fields->storage.store(cookie, target, now);
    }
    auto store(const lihttpto::Url &target, const lihttpto::SetCookie &cookie, i64 now) const
        -> lifetchto::Result<empty> {
        auto fields = fields_->lock().unwrap();
        if (fields->closed)
            return Err(lifetchto::Error::Closed());
        (void)fields->storage.store(cookie, target, now);
        return Ok(empty{});
    }
    void request_close() const { fields_->lock().unwrap()->closed = true; }
    auto close() const -> lifetchto::coro<lifetchto::Result<empty>> {
        request_close();
        co_return Ok(empty{});
    }
};
} // namespace vecjs::host
export namespace rstd {
template <>
struct Impl<lihttpto::PublicSuffixPolicy, vecjs::host::CookieDomains>
    : ImplBase<vecjs::host::CookieDomains> {
    auto is_public_suffix(ref<str> domain) const -> bool {
        return this->self().is_public_suffix(domain);
    }
};
template <>
struct Impl<lifetchto::http::CookieJar, vecjs::host::ScopedCookieJar>
    : ImplBase<vecjs::host::ScopedCookieJar> {
    auto select(const lihttpto::Url &target, i64 now) const {
        return this->self().select(target, now);
    }
    auto store(const lihttpto::Url &target, const lihttpto::SetCookie &cookie, i64 now) const {
        return this->self().store(target, cookie, now);
    }
    void request_close() const { this->self().request_close(); }
    auto close() const { return this->self().close(); }
};
} // namespace rstd
