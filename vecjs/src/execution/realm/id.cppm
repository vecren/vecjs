export module vecjs:execution.realm.id;
import rstd;
using namespace rstd::prelude;
export namespace vecjs {
struct RealmId {
    rstd::uint64_t heap{};
    usize slot{};
    friend auto operator==(const RealmId &, const RealmId &) -> bool = default;
};
} // namespace vecjs
