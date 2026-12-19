module;
#include <rstd/enum.hpp>
#include <rstd/macro.hpp>

export module vecjs:core.heap.core;
export import :core.value.core;
export import :core.temporal_duration;
export import :core.collection.storage;
export import :core.collection.weak;
export import :core.collection.finalization;
export import :core.heap.error;
export import :core.array.iterator.record;
export import :execution.environment.record;
export import :core.function.core;
export import :core.object;
export import :execution.interpreter.elements;
export import :execution.interpreter.driver;
export import :core.regexp.match;
export import :core.array.buffer;
export import :core.array.shared;
export import :core.array.numeric;
import rstd;
import liintl;
import :core.value.number;
import :execution.bytecode.vm;
import :execution.bytecode.code;
import :execution.context.data;
import :core.heap.symbols;

using ::alloc::boxed::Box;
using rstd::collections::HashMap;
using rstd::mtp::same_as;
using rstd::rc::make_rc;
using rstd::rc::Rc;
using rstd::time::Duration;
using namespace rstd::prelude;
using namespace rstd::literals;

export namespace vecjs {

// Each host interface owns a distinct brand. Copies authorize access to the same objects.
class HostBrand {
    struct Token {};
    Rc<Token> token_{make_rc<Token>()};

  public:
    HostBrand() = default;
    HostBrand(const HostBrand &) = default;
    auto operator=(const HostBrand &) -> HostBrand & = default;
    friend auto operator==(const HostBrand &a, const HostBrand &b) -> bool {
        return a.token_.get() == b.token_.get();
    }
};

struct ProxySnapshot {
    Value target;
    Value handler;
    bool callable{};
    bool constructible{};
    auto revoked() const -> bool { return target.is_Null(); }
};
class CallTarget {
    RSTD_ENUM(CallTarget, (NotCallable), (Proxy, (ProxySnapshot snapshot;)),
              (Native,
               (NativeFunction function; Option<RealmId> realm; Option<NumericBuiltin> numeric;)),
              (Other, (Callable callable;)))
};
class RegExpSearchError {
    RSTD_ENUM(RegExpSearchError, (Storage, (HeapError value;)),
              (Match, (regexp::MatchError value;)))
};

enum class SetIterationKind { Values, Entries };
struct SetIterationResult {
    SetIterationKind kind;
    Option<Value> value;
};
enum class MapIterationKind { Keys, Values, Entries };
struct MapIterationResult {
    MapIterationKind kind;
    Option<collection::Entry> entry;
};
enum class NativeIteratorKind { ArrayKeys, ArrayValues, ArrayEntries, String, RegExpString };
struct NativeIteratorSnapshot {
    NativeIteratorKind kind;
    Value source;
    rstd::uint64_t position{};
    JsString input{};
    bool global{};
    bool unicode{};
};

enum class AsyncGeneratorStatus { SuspendedStart, SuspendedYield, Executing, Draining, Completed };
enum class IteratorHelperKind {
    Map,
    Filter,
    Take,
    Drop,
    FlatMap,
    Chunks,
    Windows,
    Concat,
    Zip,
    ZipKeyed
};
enum class ZipMode { Shortest, Strict, Longest };
struct IteratorSource {
    Value iterable;
    Value method;
};
struct ZipColumn {
    IteratorRecordData record;
    Value key;
    Value padding;
};
struct IteratorHelperSnapshot {
    IteratorHelperKind kind;
    Option<IteratorRecordData> outer{};
    Value callback;
    rstd::uint64_t counter{};
    rstd::uint64_t remaining{};
    bool unlimited{};
    Option<IteratorRecordData> inner;
    bool started{};
    bool allow_partial{};
    Vec<Value> window{};
    Option<Rc<Vec<IteratorSource>>> sources{};
    ZipMode mode{ZipMode::Shortest};
    Vec<ZipColumn> columns{};
    template <class Visit> void trace(Visit &visit) const {
        if (outer)
            outer->trace(visit);
        visit(callback);
        for (const auto &entry : window)
            visit(entry);
        if (inner)
            inner->trace(visit);
        if (sources) {
            for (const auto &item : **sources) {
                visit(item.iterable);
                visit(item.method);
            }
        }
        for (const auto &column : columns) {
            column.record.trace(visit);
            visit(column.key);
            visit(column.padding);
        }
    }
    auto clone() const -> IteratorHelperSnapshot {
        Vec<Value> retained;
        retained.extend_from_slice(window.as_slice());
        Vec<ZipColumn> inputs;
        inputs.extend_from_slice(columns.as_slice());
        return {kind,
                outer ? Some(IteratorRecordData(*outer)) : None(),
                callback,
                counter,
                remaining,
                unlimited,
                inner.is_some() ? Some(IteratorRecordData(*inner)) : None(),
                started,
                allow_partial,
                rstd::move(retained),
                sources ? Some(Rc<Vec<IteratorSource>>(*sources)) : None(),
                mode,
                rstd::move(inputs)};
    }
};

class EnvironmentError {
    RSTD_ENUM(EnvironmentError, (Storage, (HeapError value;)), (Binding, (BindingError value;)))
};

} // namespace vecjs

namespace vecjs {

struct ArgumentMapping {
    JsString key;
    EnvironmentId environment;
    JsString name;
};
enum class NativeIteratorStatus { Suspended, Executing, Completed };
struct SetIteratorData {
    Value source;
    usize position;
    SetIterationKind kind;
};
struct MapIteratorData {
    Value source;
    usize position;
    MapIterationKind kind;
};
struct NativeIteratorData {
    NativeIteratorSnapshot snapshot;
    NativeIteratorStatus status{NativeIteratorStatus::Suspended};
};
enum class IteratorHelperStatus { SuspendedStart, Suspended, Executing, Completed };
struct IteratorHelperData {
    Option<IteratorHelperSnapshot> snapshot;
    IteratorHelperStatus status{IteratorHelperStatus::SuspendedStart};
};
enum class GeneratorStatus { SuspendedStart, SuspendedYield, Executing, Completed };
struct GeneratorEntry {
    Rc<bytecode::Code> code;
    ExecutionContext context;
};
class GeneratorBody {
    RSTD_ENUM(GeneratorBody, (Interpreter, (Box<InterpreterExecution> state;)),
              (Bytecode, (Box<bytecode::Execution> state;)),
              (Start, (Rc<GeneratorEntry> entry; Value argument;)))

  public:
    auto payload_bytes() const -> usize {
        if (is_Start())
            return {};
        return usize(is_Bytecode() ? sizeof(bytecode::Execution) : sizeof(InterpreterExecution));
    }
    auto suspended() const -> bool {
        if (is_Start())
            return false;
        return is_Bytecode() ? (*as_Bytecode().state).suspended()
                             : (*as_Interpreter().state).suspended();
    }
    auto suspension() const -> ExecutionSuspension {
        rstd_assert(!is_Start());
        return is_Bytecode() ? (*as_Bytecode().state).suspension()
                             : (*as_Interpreter().state).suspension();
    }
    template <class V, class E> void trace(V &value, E &environment) const {
        if (is_Start()) {
            as_Start().entry->context.trace(environment);
            value(as_Start().argument);
        } else if (is_Bytecode())
            (*as_Bytecode().state).trace(value, environment);
        else
            (*as_Interpreter().state).trace(value, environment);
    }
};
struct GeneratorData {
    Option<GeneratorBody> execution;
    usize payload_bytes;
    GeneratorStatus status{GeneratorStatus::SuspendedStart};

    // Running frames are already visited through active roots.
    auto parked() const -> const GeneratorBody * {
        return status != GeneratorStatus::Executing && execution.is_some() ? &*execution : nullptr;
    }
    auto running() -> GeneratorBody & {
        rstd_assert(status == GeneratorStatus::Executing);
        return *execution;
    }
    void complete() {
        status = GeneratorStatus::Completed;
        execution = None();
        payload_bytes = {};
    }
};
struct AsyncGeneratorRequest {
    Completion completion;
    PromiseCapability capability;
    template <class Visit> void trace(Visit &visit) const {
        completion.trace(visit);
        capability.trace(visit);
    }
};
struct AsyncGeneratorData {
    Option<InterpreterExecution> execution;
    Vec<AsyncGeneratorRequest> queue;
    AsyncGeneratorStatus status{AsyncGeneratorStatus::SuspendedStart};
};
struct AsyncExecutionData {
    PromiseCapability capability;
    Option<InterpreterExecution> execution;
    bool executing{true};
};
struct PromiseData {
    PromiseState state{PromiseState::Pending};
    Value result;
    Vec<PromiseReaction> fulfill;
    Vec<PromiseReaction> reject;
    bool handled{};
    template <class Visit> void trace(Visit &visit) const {
        visit(result);
        for (const auto &reaction : fulfill)
            reaction.trace(visit);
        for (const auto &reaction : reject)
            reaction.trace(visit);
    }
};
static_assert(sizeof(GeneratorData) <= sizeof(PromiseData));
struct ArrayBufferSnapshot {
    usize byte_length;
    usize max_byte_length;
    bool resizable;
    bool detached;
};
struct BufferSnapshot {
    usize byte_length;
    usize max_byte_length;
    bool variable_length;
    bool detached;
    bool shared;
};
export struct DataViewSnapshot {
    ObjectId buffer;
    usize byte_offset;
    Option<usize> byte_length;
};
export struct DataViewBounds {
    ObjectId buffer;
    usize byte_offset;
    usize byte_length;
    bool out_of_bounds;
};
export struct TypedArraySnapshot {
    ObjectId buffer;
    binary_numeric::ElementType type;
    usize byte_offset;
    Option<usize> length;
};
export struct TypedArrayBounds {
    ObjectId buffer;
    binary_numeric::ElementType type;
    usize byte_offset;
    usize length;
    bool out_of_bounds;
};
export struct ModuleNamespaceExport {
    JsString name;
    EnvironmentId environment;
    JsString binding;
    Option<ObjectId> namespace_object;
};
enum class PropertyQuery { Read, ReadNamed, Has };
class PropertyLookup {
    RSTD_ENUM(PropertyLookup, (Value, (vecjs::Value value;)), (Getter, (vecjs::Value function;)),
              (Presence, (bool found;)), (Prototype, (Option<ObjectId> object;)),
              (Proxy, (ProxySnapshot snapshot;)), (ModuleNamespace))
};
class ArrayElements {
    RSTD_ENUM(ArrayElements, (Packed, (Vec<Value> values;)), (Table, (usize dense_prefix;)))
};
// Use ordinary objects' spare payload for short lists without changing the slot size.
class LiteralValues {
    struct ShortValues {
        static constexpr unsigned capacity = 4;
        Value fields[capacity];
    };
    RSTD_ENUM_DEFAULT(LiteralValues, (Empty), (Empty), (Short, (ShortValues values;)),
                      (Long, (Vec<Value> values;)))

    void initialize(slice<const Value *> inputs) {
        if (inputs.len() <= usize(ShortValues::capacity)) {
            replace_Short();
            auto *values = as_Short().values.fields;
            for (const auto *input : inputs)
                *values++ = *input;
        } else {
            replace_Long(Vec<Value>::with_capacity(inputs.len()));
            for (const auto *input : inputs)
                as_Long().values.emplace_back(*input);
        }
    }

    auto data() -> Value * {
        return is_Short() ? as_Short().values.fields : as_Long().values.data();
    }
};

enum class DisposeCall { Method, Adopt, Defer };
struct DisposableResource {
    Value input;
    Value method;
    DisposeCall call;
    bool async;
    bool sync_fallback{};
};
struct CollatorState {
    liintl::Collator collator;
    Value bound;
};
struct DateTimeFormatState {
    liintl::Locale locale;
    liintl::DateTimeOptions options;
    temporal::TimeZone zone;
    Value bound;
};

struct NumberFormatState {
    liintl::Locale locale;
    liintl::NumberOptions options;
    Value bound;
};

struct DisposableState {
    Vec<DisposableResource> entries;
    Option<Value> failure;
    bool async{};
    bool disposed{};
    bool needs_await{};
    bool awaited{};
    template <class Visit> void trace(Visit &visit) const {
        for (const auto &entry : entries) {
            visit(entry.input);
            visit(entry.method);
        }
        if (failure)
            visit(*failure);
    }
};

struct DisplayNamesState {
    liintl::Locale locale;
    liintl::DisplayOptions options;
};
struct PluralRulesState {
    liintl::Locale locale;
    liintl::DigitOptions digits;
    ref<str> type{"cardinal"_str};
    ref<str> notation{"standard"_str};
    ref<str> compact{"short"_str};
};

struct SegmenterState {
    JsString locale;
    ref<str> granularity;
};
struct SegmentList {
    Value segmenter;
    JsString input;
    Vec<usize> boundaries;
    Vec<bool> word_like;
};

class ObjectData {
    RSTD_ENUM(ObjectData, (Proxy, (ProxySnapshot value;)), (RawJson),
              (RegExp, (Rc<regexp::Program> value; bool legacy;)), (ModuleSource, (JsString name;)),
              (IntlCollator, (Box<CollatorState> state;)),
              (DateTimeFormat, (Box<DateTimeFormatState> state;)), (ShadowRealm, (RealmId realm;)),
              (IntlLocale, (Box<liintl::Locale> locale;)),
              (IntlPluralRules, (Box<PluralRulesState> state;)),
              (IntlDisplayNames, (Box<DisplayNamesState> state;)),
              (IntlDurationFormat, (Box<liintl::DurationFormat> state;)),
              (IntlSegmenter, (Box<SegmenterState> state;)),
              (IntlSegments, (Rc<SegmentList> list;)),
              (IntlSegmentIterator, (Rc<SegmentList> list; usize cursor;)),
              (IntlListFormat, (Box<liintl::ListFormat> state;)),
              (IntlRelativeTimeFormat, (Box<liintl::RelativeTimeFormat> state;)),
              (Host, (HostBrand brand; rstd::uint64_t identity; Vec<Value> references;)),
              (Ordinary, (mutable LiteralValues values;)), (Arguments),
              (Array, (ArrayElements elements;)), (Error, (JsString stack;)),
              (Boolean, (bool value;)), (Number, (double value;)), (BigInt, (JsBigInt value;)),
              (Date, (double value;)), (PlainTime, (temporal::PlainTime value;)),
              (ZonedDateTime, (temporal::ZonedDateTime value;)),
              (PlainYearMonth, (temporal::ReferenceDate value;)),
              (PlainMonthDay, (temporal::ReferenceDate value;)),
              (PlainDateTime, (temporal::PlainDateTime value;)),
              (PlainDate, (temporal::PlainDate value;)), (Instant, (temporal::Instant value;)),
              (Duration, (Rc<temporal::Duration> value;)), (ArrayBuffer, (ArrayBufferData value;)),
              (SharedArrayBuffer, (SharedArrayBufferData value;)),
              (DataView, (DataViewSnapshot value;)), (TypedArray, (TypedArraySnapshot value;)),
              (String, (JsString value;)), (Symbol, (JsSymbol value;)),
              (Iterator, (NativeIteratorData value;)), (Set, (collection::SetData value;)),
              (SetIterator, (SetIteratorData value;)), (Map, (collection::OrderedTable value;)),
              (MapIterator, (MapIteratorData value;)),
              (WeakRef, (Option<collection::WeakTarget> target;)),
              (WeakMap, (collection::WeakTable value;)), (WeakSet, (collection::WeakTable value;)),
              (FinalizationRegistry, (FinalizationData value;)),
              (NumberFormat, (Box<NumberFormatState> state;)),
              (Disposable, (Box<DisposableState> state;)),
              (AsyncFromSyncIterator, (IteratorRecordData record;)),
              (IteratorWrapper, (IteratorRecordData record;)), (Generator, (GeneratorData value;)),
              (AsyncGenerator, (Box<AsyncGeneratorData> value;)),
              (AsyncExecution, (Box<AsyncExecutionData> value;)), (Promise, (PromiseData value;)),
              (IteratorHelper, (Box<IteratorHelperData> value;)),
              (ModuleNamespace, (Vec<ModuleNamespaceExport> exports; bool configured;)))
};
class ObjectProperties {
    using Index = HashMap<PropertyKey, usize>;
    static constexpr usize linear_limit{3};
    static constexpr usize index_threshold{16};
    class Lookup {
        RSTD_ENUM(Lookup, (Small, (rstd::uint64_t heads; rstd::uint64_t next;)),
                  (Indexed, (Box<Index> table; usize deleted;)))
    };
    static_assert(sizeof(usize) < 8 ||
                  sizeof(Lookup) <= sizeof(Option<Box<Index>>) + sizeof(usize));

    struct Entry {
        Property property;
        bool deleted{};
        explicit Entry(Property &&value) : property(rstd::move(value)) {}
        explicit Entry(DataProperty &&value) : property(rstd::move(value)) {}
        Entry(const PropertyKey &key, const Value &value) : property(key, value) {}

        void erase() {
            property = Property(DataProperty{});
            deleted = true;
        }
    };
    static_assert(sizeof(Entry) <= sizeof(Option<Property>));

    Vec<Entry> entries_;
    Lookup lookup_{Lookup::Small(rstd::uint64_t{}, rstd::uint64_t{})};
    rstd::uint64_t layout_version_{1};
    static constexpr rstd::uint64_t first_shared_layout = rstd::uint64_t(1) << 63;
    friend struct Object;

    // A shared table's version identifies both the table and its current layout.
    void assign_shared_version() {
        static rstd::uint64_t next = first_shared_layout;
        layout_version_ = __atomic_fetch_add(&next, 1, __ATOMIC_RELAXED);
        if (layout_version_ < first_shared_layout)
            rstd::panic("shared property layout version exhausted");
    }

    void change_layout() {
        if (layout_version_ >= first_shared_layout)
            assign_shared_version();
        else if (++layout_version_ == first_shared_layout)
            rstd::panic("property layout version exhausted");
    }

    // One-based slot numbers fit in four bits until the full index takes over.
    static auto link_at(rstd::uint64_t links, unsigned index) -> unsigned {
        return (links >> (index * 4)) & 15u;
    }
    static void set_link(rstd::uint64_t &links, unsigned index, unsigned value) {
        const auto shift = index * 4;
        links = (links & ~(rstd::uint64_t(15) << shift)) | (rstd::uint64_t(value) << shift);
    }
    static auto bucket(const PropertyKey &key) -> unsigned {
        if (!key.is_string())
            return key.symbol().identity_hash() & 15u;
        const auto units = key.string().units();
        const auto length = units.len().to_primitive();
        unsigned hash = static_cast<unsigned>(length) * 31u;
        if (length) {
            hash ^= unsigned(units.as_raw_ptr()[0].to_primitive()) << 16;
            hash ^= units.as_raw_ptr()[length - 1].to_primitive();
        }
        return (hash * 0x9e3779b9u) >> 28;
    }
    void link_small(usize position) {
        auto &small = lookup_.as_Small();
        const auto name = bucket(entries_[position].property.key);
        const auto slot = static_cast<unsigned>(position.to_primitive());
        set_link(small.next, slot, link_at(small.heads, name));
        set_link(small.heads, name, slot + 1);
    }
    void reindex() {
        lookup_ = Lookup::Small(rstd::uint64_t{}, rstd::uint64_t{});
        if (entries_.len() >= index_threshold) {
            auto index = Index::with_capacity(entries_.len());
            for (usize i{}; i < entries_.len(); ++i)
                (void)index.insert(entries_[i].property.key, i);
            lookup_ = Lookup::Indexed(Box<Index>::make(rstd::move(index)), usize());
        } else if (entries_.len() > linear_limit) {
            for (usize i{}; i < entries_.len(); ++i)
                link_small(i);
        }
    }
    void compact() {
        Vec<Entry> entries;
        entries.reserve(entries_.len() - lookup_.as_Indexed().deleted);
        for (auto &entry : entries_)
            if (!entry.deleted)
                entries.push(rstd::move(entry));
        entries_ = rstd::move(entries);
        reindex();
    }

  public:
    auto pristine() const -> bool { return layout_version_ == 1 && entries_.is_empty(); }
    auto has_single_slot() const -> bool { return entries_.len() == usize(1); }
    auto has_indexed_keys() const -> bool {
        for (const auto &entry : entries_)
            if (!entry.deleted && array_index(entry.property.key).is_some())
                return true;
        return false;
    }
    inline auto layout_version() const -> rstd::uint64_t { return layout_version_; }

    auto preserved_on_append() const -> usize {
        return entries_.len() < entries_.capacity() ? entries_.len() : usize();
    }
    auto preserved_on_remove(usize position) const -> usize {
        // Indexed deletion may compact the entire table.
        return lookup_.is_Small() ? position : usize();
    }

    auto find(const PropertyKey &key) const -> Option<usize> {
        if (entries_.len() <= linear_limit) {
            for (usize i{}; i < entries_.len(); ++i)
                if (entries_[i].property.key == key)
                    return Some(usize(i));
            return None();
        }
        if (lookup_.is_Indexed()) {
            auto found = (*lookup_.as_Indexed().table).get(key);
            return found.is_some() ? Some(usize(**found)) : None<usize>();
        }
        const auto &small = lookup_.as_Small();
        auto slot = link_at(small.heads, bucket(key));
        while (slot) {
            if (entries_[usize(slot - 1)].property.key == key)
                return Some(usize(slot - 1));
            slot = link_at(small.next, slot - 1);
        }
        return None();
    }
    auto find_for_delete(const PropertyKey &key) const -> Option<usize> {
        if (entries_.len() > linear_limit)
            return find(key);
        for (auto i = entries_.len(); i > usize();) {
            --i;
            if (entries_[i].property.key == key)
                return Some(usize(i));
        }
        return None();
    }
    auto operator[](usize position) const -> const Property & {
        return entries_[position].property;
    }
    auto has_key_at(usize position, const PropertyKey &key) const -> bool {
        return position < entries_.len() && !entries_[position].deleted &&
               entries_[position].property.key == key;
    }
    inline auto borrow_data_value(usize position) const -> const Value * {
        const auto &property = entries_[position].property;
        return property.accessor ? nullptr : &property.value;
    }
    inline auto borrow_writable_value(usize position) -> Value * {
        auto &property = entries_[position].property;
        return !property.accessor && property.writable ? &property.value : nullptr;
    }
    template <class Visit> void for_each(Visit &&visit) const {
        for (const auto &entry : entries_)
            if (!entry.deleted)
                visit(entry.property);
    }
    template <class Symbol, class Value>
    void visit_symbol_ownership(Symbol &symbol, Value &value) const {
        for_each([&](const Property &property) {
            if (!property.key.is_string()) {
                symbol(property.key.symbol());
                // The index owns a second copy of each key.
                if (lookup_.is_Indexed())
                    symbol(property.key.symbol());
            }
            value(property.value);
            value(property.getter);
            value(property.setter);
        });
    }

    // Only fresh local tables with two distinct keys can skip lookup and invalidation.
    template <unsigned Capacity>
    void initialize_data_pair(DataProperty &&first, DataProperty &&second) {
        static_assert(Capacity >= 2 && usize(Capacity) <= linear_limit);
        rstd_assert(pristine());
        auto entries = Vec<Entry>::with_capacity(usize(Capacity));
        entries.emplace_back(rstd::move(first));
        entries.emplace_back(rstd::move(second));
        entries_ = rstd::move(entries);
        layout_version_ += 2;
    }

    void append_initial(DataProperty &&field, usize count) {
        if (entries_.is_empty())
            entries_.reserve(count);
        append(rstd::move(field));
    }
    template <class P> void append(P &&property) { emplace(rstd::forward<P>(property)); }
    void append(const PropertyKey &key, const Value &value) {
        // The inputs can refer to the old table when growth moves its entries.
        if (entries_.len() == entries_.capacity())
            return append(DataProperty{key, value});
        emplace(key, value);
    }

  private:
    template <class... Args> void emplace(Args &&...args) {
        change_layout();
        auto position = entries_.len();
        entries_.emplace_back(rstd::forward<Args>(args)...);
        if (lookup_.is_Indexed())
            (void)(*lookup_.as_Indexed().table).insert(entries_[position].property.key, position);
        else if (entries_.len() == index_threshold || position == linear_limit)
            reindex();
        else if (position > linear_limit)
            link_small(position);
    }

  public:
    template <class Invalidate>
    void replace(usize position, Property &&property, Invalidate invalidate) {
        auto &current = entries_[position].property;
        rstd_assert(current.key == property.key);
        // Direct reads depend on the descriptor kind as well as the entry address.
        if (current.accessor != property.accessor) {
            invalidate();
            change_layout();
        }
        current = rstd::move(property);
    }
    auto write_data_value(usize position, const Value &value) -> bool {
        auto *destination = borrow_writable_value(position);
        if (!destination)
            return false;
        *destination = value;
        return true;
    }
    void remove(usize position) {
        change_layout();
        if (lookup_.is_Small()) {
            if (position + usize(1) == entries_.len()) {
                if (position > linear_limit) {
                    auto &small = lookup_.as_Small();
                    const auto name = bucket(entries_[position].property.key);
                    set_link(small.heads, name, link_at(small.next, position.to_primitive()));
                }
                entries_.truncate(position);
            } else {
                (void)entries_.remove(position);
                if (entries_.len() > linear_limit)
                    reindex();
            }
            return;
        }
        auto &index = lookup_.as_Indexed();
        (void)(*index.table).remove(entries_[position].property.key);
        // Keep indexed positions stable until compaction.
        entries_[position].erase();
        ++index.deleted;
        if (index.deleted >= index_threshold && index.deleted >= entries_.len() - index.deleted)
            compact();
    }
};

class PropertyStorage {
    RSTD_ENUM_DEFAULT(PropertyStorage, (Local), (Local, (ObjectProperties table;)),
                      (Shared, (Rc<ObjectProperties> table;)),
                      (Single, (JsString key; Value value; bool observed;)),
                      (Literal, (Rc<LiteralLayout> layout; usize count; unsigned observed;)),
                      (Function,
                       (JsString length_key; JsString name_key; JsString name; usize length;)),
                      (IteratorResult,
                       (JsString value_key; JsString done_key; Value value; bool done;)))

  private:
    [[gnu::noinline]] auto materialize(const ObjectData &data) -> ObjectProperties & {
        ObjectProperties table;
        if (is_Single()) {
            auto &field = as_Single();
            table.append(DataProperty{rstd::move(field.key), rstd::move(field.value)});
        } else if (is_Literal()) {
            auto &literal = as_Literal();
            auto &storage = data.as_Ordinary().values;
            auto *values = storage.data();
            for (usize i{}; i < literal.count; ++i)
                table.append_initial(
                    {literal.layout->name(i), rstd::move(values[i.to_primitive()])}, literal.count);
            storage.replace_Empty();
        } else if (is_Function()) {
            auto &f = as_Function();
            table.initialize_data_pair<3>(
                {rstd::move(f.length_key),
                 Value::Number(static_cast<double>(f.length.to_primitive())), false, false, true},
                {rstd::move(f.name_key), Value::String(rstd::move(f.name)), false, false, true});
        } else {
            auto &result = as_IteratorResult();
            table.initialize_data_pair<2>(
                {rstd::move(result.value_key), rstd::move(result.value)},
                {rstd::move(result.done_key), Value::Boolean(result.done)});
        }
        *this = Local(rstd::move(table));
        return as_Local().table;
    }

  public:
    void initialize_literal(ObjectData &data, const Rc<LiteralLayout> &layout,
                            slice<const Value *> inputs) {
        data.as_Ordinary().values.initialize(inputs);
        replace_Literal(Rc<LiteralLayout>(layout), inputs.len(), 0u);
    }

    void append_second(ObjectData &data, Rc<LiteralLayout> &pair, const JsString &name,
                       const Value &value) {
        auto &first = as_Single();
        if (!pair) {
            auto names = Vec<JsString>::with_capacity(usize(2));
            names.emplace_back(first.key);
            names.emplace_back(name);
            pair = make_rc<LiteralLayout>(rstd::move(names));
        }
        const Value *inputs[]{&first.value, &value};
        const bool observed = first.observed;
        initialize_literal(data, pair, slice<const Value *>::from_raw_parts(inputs, usize(2)));
        as_Literal().observed = observed;
    }

    // A stable entry address can only be issued after materializing the initial properties.
    inline auto table(const ObjectData &data) -> ObjectProperties & {
        if (is_Local())
            return as_Local().table;
        if (is_Shared())
            return *as_Shared().table.get();
        return materialize(data);
    }

    auto initial_value(const ObjectData &data, const PropertyKey &key, bool observe)
        -> const Value * {
        if (is_Literal() && key.is_string()) {
            auto &literal = as_Literal();
            for (auto i = literal.count; i != usize();) {
                --i;
                if (literal.layout->name(i) != key.string())
                    continue;
                if (observe) {
                    const auto bit = 1u << i.to_primitive();
                    if (literal.observed & bit)
                        return nullptr;
                    literal.observed |= bit;
                }
                return data.as_Ordinary().values.data() + i.to_primitive();
            }
            return nullptr;
        }
        if (!is_Single() || !key.is_string())
            return nullptr;
        auto &field = as_Single();
        if (field.key != key.string() || (observe && rstd::exchange(field.observed, true)))
            return nullptr;
        return &field.value;
    }

    auto iterator_value(const PropertyKey &key) const -> const Value * {
        if (!is_IteratorResult() || !key.is_string())
            return nullptr;
        const auto &result = as_IteratorResult();
        return key.string() == result.value_key ? &result.value : nullptr;
    }

    template <class Visit>
    auto visit_initial_values(const ObjectData &data, Visit &visit) const -> bool {
        if (is_Single()) {
            visit(as_Single().value);
            return true;
        }
        if (is_Literal()) {
            const auto *values = data.as_Ordinary().values.data();
            for (usize i{}; i < as_Literal().count; ++i)
                visit(values[i.to_primitive()]);
            return true;
        }
        if (is_IteratorResult()) {
            visit(as_IteratorResult().value);
            return true;
        }
        return is_Function();
    }
};
static_assert(sizeof(PropertyStorage) <= sizeof(ObjectProperties) + sizeof(rstd::uint64_t));

class CallableStorage {
    static constexpr unsigned capacity = 16;
    static constexpr unsigned all_free = (1u << capacity) - 1;
    struct Page {
        Option<Callable> slots[capacity];
        unsigned available{all_free};
        // Construct each option without zeroing unused callable payloads.
        Page() {}
    };
    Vec<Rc<Page>> available_;

  public:
    class Entry {
        Rc<Page> page_;
        unsigned index_{};
        Entry(Rc<Page> page, unsigned index) : page_(rstd::move(page)), index_(index) {}
        friend class CallableStorage;

      public:
        Entry() = default;
        Entry(Entry &&) = default;
        auto operator=(Entry &&) -> Entry & = default;
        auto is_some() const -> bool { return bool(page_); }
        auto get() const -> const Callable * { return page_ ? &*page_->slots[index_] : nullptr; }
    };
    static_assert(sizeof(Entry) == sizeof(Option<Box<Option<Callable>>>));

    auto insert(Callable &&value) -> Entry {
        if (available_.is_empty())
            available_.push(make_rc<Page>());
        auto &page = available_[available_.len() - usize(1)];
        auto &free = page.get()->available;
        const auto index = u32(free).trailing_zeros().to_primitive();
        free &= free - 1;
        page.get()->slots[index].insert(rstd::move(value));
        return Entry(free ? Rc<Page>(page) : available_.pop().unwrap(), index);
    }
    void release(Entry entry) {
        auto &page = *entry.page_.get();
        page.slots[entry.index_] = None();
        if (!page.available)
            available_.push(rstd::move(entry.page_));
        page.available |= 1u << entry.index_;
    }
    void trim() {
        constexpr usize cached_pages(512 / capacity);
        if (available_.len() <= cached_pages)
            return;
        usize count{};
        for (usize i{}; i < available_.len(); ++i) {
            if (count >= cached_pages && available_[i]->available == all_free)
                continue;
            if (i != count)
                available_[count] = rstd::move(available_[i]);
            ++count;
        }
        available_.truncate(count);
    }
};

struct Object {
    Option<ObjectId> prototype;
    mutable PropertyStorage property_storage;
    bool extensible{true};
    CallableStorage::Entry callable;
    Vec<ArgumentMapping> arguments;
    ObjectData data{ObjectData::Ordinary()};
    bool immutable_prototype{};
    enum class IndexState : rstd::uint8_t { Unknown, Absent, Present };
    mutable IndexState index_state{};
    mutable rstd::uint8_t linked_paths{};
    mutable rstd::uint8_t linked_prefix{};
    Option<ClassInstanceElements> instance_elements;
    Vec<PrivateElement> private_elements;

    struct Initializer {
        Option<ObjectId> prototype;
    };
    Object(Initializer init) : prototype(rstd::move(init.prototype)) {}
    template <class Init> struct CallableInitializer {
        Option<ObjectId> prototype;
        CallableStorage &storage;
        Callable &payload;
        Init &properties;
    };
    template <class Init>
    Object(CallableInitializer<Init> init)
        : prototype(rstd::move(init.prototype)), property_storage(init.properties()),
          callable(init.storage.insert(rstd::move(init.payload))) {}
    struct DateInitializer {
        Option<ObjectId> prototype;
        double value;
    };
    Object(DateInitializer init)
        : prototype(rstd::move(init.prototype)), data(ObjectData::Date(init.value)) {}
    struct IteratorResultInitializer {
        Option<ObjectId> prototype;
        const JsString &value_key;
        const JsString &done_key;
        Value &value;
        bool done;
    };
    Object(IteratorResultInitializer init)
        : prototype(rstd::move(init.prototype)),
          property_storage(PropertyStorage::IteratorResult(init.value_key, init.done_key,
                                                           rstd::move(init.value), init.done)) {}
    struct GeneratorInitializer {
        Option<ObjectId> prototype;
        GeneratorBody &body;
        usize bytes;
    };
    Object(GeneratorInitializer init)
        : prototype(rstd::move(init.prototype)),
          data(ObjectData::Generator(GeneratorData{Some(rstd::move(init.body)), init.bytes})) {}
    struct ArrayInitializer {
        Option<ObjectId> prototype;
        const JsString &key;
        rstd::uint32_t length;
        Vec<Value> elements;
    };
    Object(ArrayInitializer init)
        : prototype(rstd::move(init.prototype)),
          data(ObjectData::Array(ArrayElements::Packed(rstd::move(init.elements)))) {
        property_storage.as_Local().table.append_initial(
            {init.key, Value::Number(init.length), true, false, false}, usize(1));
    }
    struct SingleInitializer {
        Option<ObjectId> prototype;
        const JsString &name;
        Value &value;
    };
    Object(SingleInitializer init)
        : prototype(rstd::move(init.prototype)),
          property_storage(
              PropertyStorage::Single(JsString(init.name), rstd::move(init.value), false)) {}

    auto function() const -> const Callable * { return callable.get(); }
    inline auto properties() const -> const ObjectProperties & {
        return property_storage.table(data);
    }
    inline auto properties() -> ObjectProperties & { return property_storage.table(data); }
    auto initial_value(const PropertyKey &key, bool observe) const -> const Value * {
        return property_storage.initial_value(data, key, observe);
    }
    // While packed, all other array indices are holes, including the tail below length.
    inline auto packed_elements() const -> const Vec<Value> * {
        if (!data.is_Array())
            return nullptr;
        const auto &elements = data.as_Array().elements;
        return elements.is_Packed() ? &elements.as_Packed().values : nullptr;
    }
    inline auto packed_element(const PropertyKey &key) const -> const Value * {
        if (const auto *values = packed_elements(); values && !values->is_empty()) {
            auto index = array_index(key);
            if (index.is_some() && usize(*index) < values->len())
                return &(*values)[usize(*index)];
        }
        return nullptr;
    }
    // Array length is the first property and cannot be removed or become an accessor.
    inline auto array_length() const -> const Property & { return properties()[usize()]; }
    inline void set_array_length(usize length) {
        auto *slot = properties().borrow_writable_value(usize());
        rstd_assert(slot);
        slot->replace_Number(static_cast<double>(length.to_primitive()));
    }
    auto has_no_indices() const -> bool {
        if (const auto *values = packed_elements())
            return values->is_empty();
        if (!data.is_Ordinary() && !data.is_Array())
            return false;
        if (index_state == IndexState::Unknown)
            index_state =
                properties().has_indexed_keys() ? IndexState::Present : IndexState::Absent;
        return index_state == IndexState::Absent;
    }
    inline auto shared_lookup_prototype() const -> const ObjectId * {
        if ((data.is_Generator() || data.is_AsyncGenerator() || data.is_Date()) &&
            prototype.is_some() && properties().pristine())
            return &*prototype;
        return nullptr;
    }
    auto payload_bytes() const -> usize {
        usize bytes{};
        if (data.is_Host())
            bytes += data.as_Host().references.capacity() * usize(sizeof(Value));
        if (data.is_Generator())
            bytes += data.as_Generator().value.payload_bytes;
        if (data.is_AsyncGenerator())
            bytes += usize(sizeof(AsyncGeneratorData));
        if (data.is_AsyncExecution())
            bytes += usize(sizeof(AsyncExecutionData));
        if (data.is_Duration())
            bytes += usize(sizeof(temporal::Duration));
        if (data.is_IteratorHelper())
            bytes += usize(sizeof(IteratorHelperData));
        if (callable.is_some())
            bytes += usize(sizeof(Callable));
        return bytes;
    }
    auto share_properties() -> Rc<ObjectProperties> {
        // Sharing the table does not stabilize its entries.
        if (!property_storage.is_Shared()) {
            auto table = make_rc<ObjectProperties>(rstd::move(properties()));
            table.get()->assign_shared_version();
            property_storage = PropertyStorage::Shared(rstd::move(table));
        }
        return property_storage.as_Shared().table;
    }

    template <class V, class S> void visit_symbol_ownership(V &visit, S &shared) const {
        auto value = [&](const Value &v) {
            if (v.is_Symbol())
                visit(v.as_Symbol().value);
        };
        if (data.is_Symbol())
            visit(data.as_Symbol().value);
        if (data.is_Host())
            for (const auto &reference : data.as_Host().references)
                value(reference);
        if (data.is_Map())
            data.as_Map().value.visit_owned_symbols(visit);
        if (data.is_Set())
            data.as_Set().value.visit_owned_symbols(visit);
        if (data.is_WeakMap())
            data.as_WeakMap().value.visit_owned_symbols(visit);
        if (data.is_FinalizationRegistry())
            data.as_FinalizationRegistry().value.visit_owned_symbols(visit);
        if (data.is_Promise())
            data.as_Promise().value.trace(value);
        if (data.is_Generator()) {
            if (auto *execution = data.as_Generator().value.parked()) {
                auto environment = [](EnvironmentId) {};
                execution->trace(value, environment);
            }
        }
        if (data.is_AsyncExecution()) {
            const auto &state = *data.as_AsyncExecution().value;
            state.capability.trace(value);
            if (state.execution.is_some())
                state.execution->visit_owned_symbols(visit);
        }
        if (data.is_AsyncGenerator()) {
            const auto &state = *data.as_AsyncGenerator().value;
            for (const auto &request : state.queue)
                request.trace(value);
            if (state.execution.is_some())
                state.execution->visit_owned_symbols(visit);
        }
        if (data.is_Iterator())
            value(data.as_Iterator().value.snapshot.source);
        if (data.is_IteratorWrapper())
            data.as_IteratorWrapper().record.trace(value);
        if (data.is_IntlCollator())
            value(data.as_IntlCollator().state->bound);
        if (data.is_DateTimeFormat())
            value(data.as_DateTimeFormat().state->bound);
        if (data.is_IntlSegments())
            value(data.as_IntlSegments().list->segmenter);
        if (data.is_IntlSegmentIterator())
            value(data.as_IntlSegmentIterator().list->segmenter);
        if (data.is_NumberFormat())
            value(data.as_NumberFormat().state->bound);
        if (data.is_Disposable())
            (*data.as_Disposable().state).trace(value);
        if (data.is_AsyncFromSyncIterator())
            data.as_AsyncFromSyncIterator().record.trace(value);
        if (data.is_IteratorHelper() && (*data.as_IteratorHelper().value).snapshot.is_some()) {
            const auto &state = *(*data.as_IteratorHelper().value).snapshot;
            state.trace(value);
        }
        for (const auto &element : private_elements)
            element.trace(value);
        if (instance_elements.is_some())
            instance_elements->visit_symbol_ownership(visit, shared);
        if (const auto *fn = function()) {
            if (fn->is_Host())
                fn->as_Host().code.visit_symbol_ownership(visit, shared);
            if (fn->is_Bound())
                fn->as_Bound().code.visit_symbol_ownership(visit, shared);
            if (fn->is_Native())
                fn->as_Native().closure.visit_symbol_ownership(visit, shared);
        }
        if (const auto *values = packed_elements())
            for (const auto &element : *values)
                value(element);
        if (!property_storage.visit_initial_values(data, value))
            properties().visit_symbol_ownership(visit, value);
    }
    template <class V, class E>
    [[gnu::noinline]] void trace_payload(V &mark_value, E &mark_environment) const {
        if (data.is_Host())
            for (const auto &reference : data.as_Host().references)
                mark_value(reference);
        if (data.is_Proxy()) {
            mark_value(data.as_Proxy().value.target);
            mark_value(data.as_Proxy().value.handler);
        }
        if (data.is_DataView())
            mark_value(Value::Object(data.as_DataView().value.buffer));
        if (data.is_TypedArray())
            mark_value(Value::Object(data.as_TypedArray().value.buffer));
        if (data.is_Symbol())
            mark_value(Value::Symbol(data.as_Symbol().value));
        if (data.is_ModuleNamespace())
            for (const auto &entry : data.as_ModuleNamespace().exports) {
                mark_environment(entry.environment);
                if (entry.namespace_object.is_some())
                    mark_value(Value::Object(*entry.namespace_object));
            }
        if (data.is_FinalizationRegistry())
            data.as_FinalizationRegistry().value.trace(mark_value);
        if (data.is_Promise())
            data.as_Promise().value.trace(mark_value);
        if (data.is_AsyncExecution())
            (*data.as_AsyncExecution().value).capability.trace(mark_value);
        if (data.is_AsyncGenerator())
            for (const auto &request : (*data.as_AsyncGenerator().value).queue)
                request.trace(mark_value);
        if (data.is_Generator()) {
            if (auto *execution = data.as_Generator().value.parked())
                execution->trace(mark_value, mark_environment);
        }
        if (data.is_AsyncExecution() || data.is_AsyncGenerator()) {
            const auto &execution = data.is_AsyncGenerator()
                                        ? (*data.as_AsyncGenerator().value).execution
                                        : (*data.as_AsyncExecution().value).execution;
            if (execution.is_some())
                execution->trace(mark_value, mark_environment);
        }
        if (data.is_Set())
            data.as_Set().value.trace(mark_value);
        if (data.is_SetIterator())
            mark_value(data.as_SetIterator().value.source);
        if (data.is_Map())
            data.as_Map().value.trace(mark_value);
        if (data.is_MapIterator())
            mark_value(data.as_MapIterator().value.source);
        if (data.is_Iterator())
            mark_value(data.as_Iterator().value.snapshot.source);
        auto mark_iterator = [&](const IteratorRecordData &record) { record.trace(mark_value); };
        if (data.is_IntlCollator())
            mark_value(data.as_IntlCollator().state->bound);
        if (data.is_DateTimeFormat())
            mark_value(data.as_DateTimeFormat().state->bound);
        if (data.is_IntlSegments())
            mark_value(data.as_IntlSegments().list->segmenter);
        if (data.is_IntlSegmentIterator())
            mark_value(data.as_IntlSegmentIterator().list->segmenter);
        if (data.is_NumberFormat())
            mark_value(data.as_NumberFormat().state->bound);
        if (data.is_Disposable())
            (*data.as_Disposable().state).trace(mark_value);
        if (data.is_AsyncFromSyncIterator())
            mark_iterator(data.as_AsyncFromSyncIterator().record);
        if (data.is_IteratorWrapper())
            mark_iterator(data.as_IteratorWrapper().record);
        if (data.is_IteratorHelper()) {
            const auto &state = (*data.as_IteratorHelper().value).snapshot;
            if (state.is_some()) {
                state->trace(mark_value);
            }
        }
    }
    template <class V, class E, class O>
    void trace(V &mark_value, E &mark_environment, O &mark_object) const {
        if (prototype.is_some())
            mark_object(*prototype);
        if (!data.is_Ordinary())
            trace_payload(mark_value, mark_environment);
        const auto *fn = function();
        if (fn && fn->is_ECMAScript()) {
            const auto &code = fn->as_ECMAScript().code;
            mark_environment(code.environment);
            if (code.home_object.is_some())
                mark_object(*code.home_object);
        } else if (fn && fn->is_Host()) {
            fn->as_Host().code.trace(mark_value);
        } else if (fn && fn->is_Native()) {
            fn->as_Native().closure.trace(mark_value);
        }
        if (instance_elements.is_some())
            instance_elements->trace(mark_value);
        for (const auto &element : private_elements)
            element.trace(mark_value);
        if (fn && fn->is_Bound()) {
            const auto &bound = fn->as_Bound().code;
            mark_value(bound.target());
            mark_value(bound.receiver());
            for (const auto &argument : bound.arguments())
                mark_value(argument);
        }
        for (const auto &argument : arguments)
            mark_environment(argument.environment);
        if (const auto *values = packed_elements())
            for (const auto &element : *values)
                mark_value(element);
        if (property_storage.visit_initial_values(data, mark_value))
            return;
        properties().for_each([&](const Property &property) {
            if (!property.key.is_string())
                mark_value(property.key.value());
            if (property.accessor) {
                mark_value(property.getter);
                mark_value(property.setter);
            } else {
                mark_value(property.value);
            }
        });
    }
};

struct ObjectSlot {
    rstd::uint64_t generation{1};
    usize realm;
    Option<Object> object;
    bool marked{};

    // Avoid zeroing the entire payload of each vacant slot.
    ObjectSlot() {}
};

// Growing the directory only moves page owners, never the objects or their fields.
class ObjectSlots {
    static constexpr rstd::size_t page_size = 128;
    Vec<Vec<ObjectSlot>> pages_;
    usize size_{};

    template <class Slots> static auto &at(Slots &slots, usize index) {
        rstd_assert(index < slots.size_);
        const auto i = index.to_primitive();
        return slots.pages_.data()[i / page_size].data()[i % page_size];
    }

  public:
    auto len() const -> usize { return size_; }
    void append() {
        const auto page = size_.to_primitive() / page_size;
        if (size_.to_primitive() % page_size == 0)
            pages_.push(Vec<ObjectSlot>::with_capacity(usize(page_size)));
        pages_[usize(page)].emplace_back();
        ++size_;
    }
    auto operator[](usize index) -> ObjectSlot & { return at(*this, index); }
    auto operator[](usize index) const -> const ObjectSlot & { return at(*this, index); }

    auto vacant(usize &index) -> ObjectSlot & {
        for (; index < size_; ++index) {
            auto &slot = at(*this, index);
            if (slot.object.is_none() && slot.generation != ~rstd::uint64_t(0))
                return slot;
        }
        append();
        return at(*this, index);
    }
};

struct EnvironmentSlot {
    rstd::uint64_t generation{1};
    Option<EnvironmentRecord> environment;
    bool marked{};
    bool linked{};
    unsigned roots{};
    rstd::uint64_t binding_identity{};
};

class RootData {
    RSTD_ENUM(RootData, (Value, (vecjs::Value value;)), (Environment, (EnvironmentId id;)),
              (PromiseGroup, (Rc<vecjs::PromiseGroup> value;)))
};

auto root_data(Value value) -> RootData { return RootData::Value(rstd::move(value)); }
auto root_data(EnvironmentId id) -> RootData { return RootData::Environment(id); }

auto root_data(Rc<PromiseGroup> value) -> RootData {
    return RootData::PromiseGroup(rstd::move(value));
}

auto needs_tracing(const Value &value) -> bool { return value.is_Object() || value.is_Symbol(); }

class MarkQueue;
struct ActiveRootSource {
    const void *state;
    void (*trace)(const void *, MarkQueue &);
    const ActiveRootSource *previous;
};

struct HeapStorage {
    static constexpr auto minimum_collection_budget = usize(512 * 1024);
    struct NativeLink {
        ObjectId id{};
        NativeFunction function{};
        Option<RealmId> realm;
        Option<NumericBuiltin> numeric;
    };
    static constexpr rstd::size_t native_link_count = 32;
    static_assert(native_link_count >= 2 && (native_link_count & (native_link_count - 1)) == 0);
    static constexpr rstd::size_t native_way_bit = native_link_count / 2;

    rstd::uint64_t id;
    ObjectSlots objects;
    Vec<EnvironmentSlot> environments;
    usize next_object{};
    usize next_environment{};
    bool has_weak_objects{};
    usize bytes_until_collection{minimum_collection_budget};
    Vec<Option<RootData>> roots;
    Vec<usize> free_roots;
    Vec<RootData> scoped_roots;
    usize root_scope_depth{};
    const ActiveRootSource *active_roots{};
    rstd::uint64_t binding_layout_version{1};
    static constexpr unsigned path_count = 8;
    rstd::uint64_t path_versions[path_count]{};
    mutable NativeLink native_links[native_link_count];
    rstd::uint64_t function_link_version{1};

    static inline auto native_index(const ObjectId &id) -> rstd::size_t {
        const auto slot = id.slot.to_primitive();
        return (slot ^ (slot / native_link_count)) % native_link_count;
    }

    inline auto native_link(const ObjectId &id) const -> const NativeLink * {
        const auto index = native_index(id);
        const auto &first = native_links[index];
        if (first.id == id)
            return &first;
        const auto &second = native_links[index ^ native_way_bit];
        return second.id == id ? &second : nullptr;
    }

    void remember_native(NativeLink value) const {
        const auto index = native_index(value.id);
        auto &first = native_links[index];
        if (first.id.heap != 0)
            native_links[index ^ native_way_bit] = first;
        first = rstd::move(value);
    }

    HeapStorage() {
        static rstd::uint64_t next_id = 1;
        id = __atomic_fetch_add(&next_id, 1, __ATOMIC_RELAXED);
        if (id == 0)
            rstd::panic("heap identity exhausted");
    }

    void account_allocation(usize bytes) {
        bytes_until_collection =
            bytes < bytes_until_collection ? bytes_until_collection - bytes : usize();
    }

    // Each object on a path watches the same version, selected by the receiver.
    // Collisions can evict an unrelated link but never let it outlive its holder.
    static auto path_index(const ObjectId &base) -> unsigned {
        return base.slot.to_primitive() % path_count;
    }
    auto property_path_version(const ObjectId &base) const -> rstd::uint64_t {
        return path_versions[path_index(base)];
    }
    // A missing key on the prototype walk can be shadowed by any append.
    static constexpr rstd::uint8_t watch_all = 255;
    auto watch_property_path(const ObjectId &base, const Object &object,
                             usize prefix = usize(watch_all)) const -> rstd::uint64_t {
        const auto index = path_index(base);
        object.linked_paths |= 1u << index;
        if (prefix > usize(object.linked_prefix))
            object.linked_prefix = prefix < usize(watch_all)
                                       ? static_cast<rstd::uint8_t>(prefix.to_primitive())
                                       : watch_all;
        return path_versions[index];
    }
    void invalidate_property_paths(Object &object, usize preserved = usize()) {
        auto paths = object.linked_paths;
        if (!paths ||
            (object.linked_prefix != watch_all && usize(object.linked_prefix) <= preserved))
            return;
        object.linked_paths = 0;
        object.linked_prefix = 0;
        do {
            const auto index = u32(paths).trailing_zeros().to_primitive();
            if (++path_versions[index] == 0)
                rstd::panic("property path version exhausted");
            paths &= paths - 1;
        } while (paths);
    }

    void invalidate_binding_links() {
        if (++binding_layout_version == 0)
            rstd::panic("binding layout version exhausted");
    }

    void binding_layout_changed(EnvironmentId id) {
        if (environments[id.slot].linked)
            invalidate_binding_links();
    }

    auto root(RootData value) -> usize {
        auto vacant = free_roots.pop();
        if (vacant.is_some()) {
            roots[*vacant] = Some(rstd::move(value));
            return *vacant;
        }
        auto id = roots.len();
        roots.push(Some(rstd::move(value)));
        return id;
    }

    void release_root(usize slot) {
        roots[slot] = None();
        free_roots.push(usize(slot));
    }

    auto object_index(const ObjectId &object) const -> Result<usize, HeapError> {
        if (object.heap != id)
            return Err(HeapError::ForeignObject);
        if (object.slot >= objects.len())
            return Err(HeapError::StaleObject);
        auto &slot = objects[object.slot];
        if (slot.generation != object.generation || slot.object.is_none())
            return Err(HeapError::StaleObject);
        return Ok(usize(object.slot));
    }

    auto resolve(const ObjectId &object) -> Result<Object *, HeapError> {
        auto index = rstd_try(object_index(object));
        return Ok(&*objects[index].object);
    }

    auto resolve(const ObjectId &object) const -> Result<const Object *, HeapError> {
        auto index = rstd_try(object_index(object));
        return Ok(&*objects[index].object);
    }

    auto environment_index(EnvironmentId environment) const -> Result<usize, HeapError> {
        if (environment.heap != id)
            return Err(HeapError::ForeignEnvironment);
        if (environment.slot >= environments.len())
            return Err(HeapError::StaleEnvironment);
        const auto &slot = environments[environment.slot];
        if (slot.generation != environment.generation || slot.environment.is_none())
            return Err(HeapError::StaleEnvironment);
        return Ok(usize(environment.slot));
    }
    auto resolve(EnvironmentId environment) -> Result<EnvironmentRecord *, HeapError> {
        auto index = rstd_try(environment_index(environment));
        return Ok(&*environments[index].environment);
    }
    auto resolve(EnvironmentId environment) const -> Result<const EnvironmentRecord *, HeapError> {
        auto index = rstd_try(environment_index(environment));
        return Ok(&*environments[index].environment);
    }

    auto validate(const Value &value) const -> Result<rstd::empty, HeapError> {
        if (value.is_Object())
            rstd_try(object_index(value.as_Object().id));
        return Ok(rstd::empty{});
    }
};

class MarkQueue {
    HeapStorage &storage_;
    SymbolMarking *symbols_;
    Vec<const Object *> objects_;
    Vec<usize> environments_;

  public:
    MarkQueue(HeapStorage &storage, SymbolMarking &symbols)
        : storage_(storage), symbols_(symbols.has_candidates() ? &symbols : nullptr) {}

    void mark(const Value &value) {
        if (value.is_Object())
            mark(value.as_Object().id);
        else if (symbols_ && value.is_Symbol())
            symbols_->mark(value.as_Symbol().value.identity_hash());
    }
    void mark(const ObjectId &id) {
        auto index = storage_.object_index(id).unwrap();
        auto &slot = storage_.objects[index];
        if (!slot.marked) {
            slot.marked = true;
            objects_.push(&*slot.object);
        }
    }
    void mark(EnvironmentId id) {
        auto index = storage_.environment_index(id).unwrap();
        auto &slot = storage_.environments[index];
        if (!slot.marked) {
            slot.marked = true;
            environments_.push(usize(index));
        }
    }
    void mark(const RootData &root) {
        if (root.is_Environment())
            mark(root.as_Environment().id);
        else if (root.is_Value())
            mark(root.as_Value().value);
        else {
            auto visit = [&](const Value &edge) { mark(edge); };
            root.as_PromiseGroup().value->trace(visit);
        }
    }
    auto is_empty() const -> bool { return objects_.is_empty() && environments_.is_empty(); }

    // Pages keep addresses stable. No slot can be reclaimed until marking finishes.
    void drain() {
        auto visit = [&](const Value &value) { mark(value); };
        auto environment = [&](EnvironmentId id) { mark(id); };
        auto object = [&](const ObjectId &id) { mark(id); };
        while (!is_empty()) {
            while (!objects_.is_empty())
                objects_.pop().unwrap()->trace(visit, environment, object);
            while (!environments_.is_empty()) {
                const auto &scope =
                    *storage_.environments[environments_.pop().unwrap()].environment;
                if (auto outer = scope.outer(); outer.is_some())
                    mark(*outer);
                scope.trace(visit, environment);
            }
        }
    }
};

} // namespace vecjs

export namespace vecjs {

class Heap;

template <typename T> class RootHandle {
    Rc<HeapStorage> storage_;
    Option<usize> slot_;

    auto acquire(T &&value) -> usize {
        if constexpr (same_as<T, EnvironmentId>) {
            auto &count = storage_.get()->environments[value.slot].roots;
            if (++count == 0)
                rstd::panic("environment root count exhausted");
            return value.slot;
        } else {
            return storage_.get()->root(root_data(rstd::move(value)));
        }
    }
    RootHandle(Rc<HeapStorage> storage, T value)
        : storage_(rstd::move(storage)), slot_(Some(acquire(rstd::move(value)))) {}
    friend class Heap;

    void release() {
        if (slot_.is_some()) {
            if constexpr (same_as<T, EnvironmentId>) {
                auto &count = storage_.get()->environments[*slot_].roots;
                rstd_assert(count != 0);
                --count;
            } else {
                storage_.get()->release_root(*slot_);
            }
        }
        slot_ = None();
    }

  public:
    RootHandle(const RootHandle &other) : storage_(other.storage_) {
        if (other.slot_.is_some())
            slot_ = Some(acquire(other.value()));
    }
    RootHandle(RootHandle &&other) noexcept
        : storage_(rstd::move(other.storage_)), slot_(rstd::exchange(other.slot_, None<usize>())) {}
    auto operator=(const RootHandle &other) -> RootHandle & {
        if (this != &other) {
            auto copy = RootHandle(other);
            *this = rstd::move(copy);
        }
        return *this;
    }
    auto operator=(RootHandle &&other) noexcept -> RootHandle & {
        if (this != &other) {
            release();
            storage_ = rstd::move(other.storage_);
            slot_ = rstd::exchange(other.slot_, None<usize>());
        }
        return *this;
    }
    ~RootHandle() { release(); }

    auto value() const -> T {
        rstd_assert(slot_.is_some());
        if constexpr (same_as<T, Value>)
            return storage_.get()->roots[*slot_]->as_Value().value;
        else if constexpr (same_as<T, EnvironmentId>) {
            // A rooted slot cannot be reclaimed or change generation.
            const auto &heap = *storage_.get();
            return EnvironmentId{heap.id, *slot_, heap.environments[*slot_].generation};
        } else
            return storage_.get()->roots[*slot_]->as_PromiseGroup().value;
    }
};

using Root = RootHandle<Value>;
using EnvironmentRoot = RootHandle<EnvironmentId>;
using PromiseGroupRoot = RootHandle<Rc<PromiseGroup>>;

class ScopedRoots {
    Rc<HeapStorage> storage_;
    usize start_;
    usize depth_;

    template <class State>
    ScopedRoots(Rc<HeapStorage> storage, const State &state)
        : storage_(rstd::move(storage)), start_(storage_.get()->scoped_roots.len()),
          depth_(++storage_.get()->root_scope_depth) {
        auto &heap = *storage_.get();
        auto value = [&](const Value &edge) {
            if (needs_tracing(edge)) {
                heap.validate(edge).unwrap();
                heap.scoped_roots.push(root_data(edge));
            }
        };
        auto environment = [&](EnvironmentId id) {
            heap.environment_index(id).unwrap();
            heap.scoped_roots.push(root_data(id));
        };
        state.trace(value, environment);
    }
    friend class Heap;

  public:
    ScopedRoots(const ScopedRoots &) = delete;
    auto operator=(const ScopedRoots &) -> ScopedRoots & = delete;
    ~ScopedRoots() {
        auto &heap = *storage_.get();
        rstd_assert(heap.root_scope_depth == depth_);
        heap.scoped_roots.truncate(start_);
        --heap.root_scope_depth;
    }
};

class ActiveRoots {
    Rc<HeapStorage> storage_;
    ActiveRootSource source_;

    template <class State>
    ActiveRoots(Rc<HeapStorage> storage, const State &state) : storage_(rstd::move(storage)) {
        auto trace = [](const void *pointer, MarkQueue &work) {
            auto value = [&](const Value &edge) { work.mark(edge); };
            auto environment = [&](EnvironmentId id) { work.mark(id); };
            static_cast<const State *>(pointer)->trace(value, environment);
        };
        auto &head = storage_.get()->active_roots;
        source_ = {&state, trace, head};
        head = &source_;
    }
    friend class Heap;

  public:
    ActiveRoots(const ActiveRoots &) = delete;
    auto operator=(const ActiveRoots &) -> ActiveRoots & = delete;
    ~ActiveRoots() {
        auto &head = storage_.get()->active_roots;
        rstd_assert(head == &source_);
        head = source_.previous;
    }
};

struct EnvironmentBindingLookup {
    Option<EnvironmentId> outer;
    Option<ObjectId> object;
    bool with_environment{};
    Option<DeclarativeBindingSlot> binding;
};

class Heap {
    Rc<HeapStorage> storage_{make_rc<HeapStorage>()};
    usize allocation_realm_{};
    CallableStorage callables_;
    DeclarativeRecord::BindingBuffers binding_buffers_;
    JsString length_key_{JsString::from_utf8("length"_str)};
    JsString function_name_key_{JsString::from_utf8("name"_str)};
    JsString iterator_value_{JsString::from_utf8("value"_str)};
    JsString iterator_done_{JsString::from_utf8("done"_str)};

    static auto string_length_value(const JsString &value) -> Value {
        return Value::Number(static_cast<double>(value.length().to_primitive()));
    }
    static auto string_index_value(const JsString &value, const JsString &key) -> Option<Value> {
        auto index = number::canonical_numeric_index(key);
        if (index.is_none() || !f64(*index).is_finite() || *index < 0 ||
            f64(*index).is_sign_negative() || f64(*index).trunc().to_primitive() != *index ||
            *index >= static_cast<double>(value.length().to_primitive()))
            return None();
        auto offset = usize(static_cast<rstd::size_t>(*index));
        return Some(Value::String(value.substring(offset, offset + usize(1))));
    }
    static auto string_property(const Object &object, const PropertyKey &key) -> Option<Property> {
        if (!object.data.is_String() ||
            key.string_property_kind() != PropertyKey::StringPropertyKind::PossibleIndex)
            return None();
        auto element = string_index_value(object.data.as_String().value, key.string());
        if (element.is_none())
            return None();
        return Some(Property(DataProperty{key, rstd::move(*element), false, true, false}));
    }

    static auto argument_index(const Object &object, const PropertyKey &key) -> Option<usize> {
        for (usize i{}; i < object.arguments.len(); ++i)
            if (object.arguments[i].key == key)
                return Some(usize(i));
        return None();
    }
    auto property_value(const Object &object, const Property &property) const -> Value {
        auto mapping = argument_index(object, property.key);
        if (mapping.is_none())
            return property.value;
        const auto &argument = object.arguments[*mapping];
        return get_binding(argument.environment, argument.name).unwrap();
    }
    auto ordinary_own_property(const Object &object, const PropertyKey &key,
                               Option<usize> index) const -> Option<Property> {
        if (index.is_none())
            return string_property(object, key);
        auto property = object.properties()[*index];
        if (!property.accessor && !object.arguments.is_empty())
            property.value = property_value(object, property);
        return Some(rstd::move(property));
    }
    static auto find_namespace_export(const ObjectData &data, const JsString &key)
        -> const ModuleNamespaceExport * {
        for (const auto &entry : data.as_ModuleNamespace().exports)
            if (entry.name == key)
                return &entry;
        return nullptr;
    }
    static auto typed_array_numeric_key(const ObjectData &data, const PropertyKey &key)
        -> Option<double> {
        if (!data.is_TypedArray() || !key.is_string())
            return None();
        return number::canonical_numeric_index(key.string());
    }

  public:
    Heap() = default;
    Heap(const Heap &) = delete;
    auto operator=(const Heap &) -> Heap & = delete;
    Heap(Heap &&) = default;
    auto operator=(Heap &&) -> Heap & = default;

    static auto primitive_string_property(const JsString &value, const PropertyKey &key,
                                          PropertyKey::StringPropertyKind kind) -> Option<Value> {
        if (kind == PropertyKey::StringPropertyKind::Length)
            return Some(string_length_value(value));
        if (kind == PropertyKey::StringPropertyKind::PossibleIndex)
            return string_index_value(value, key.string());
        return None();
    }
    static auto primitive_string_property(const JsString &value, const PropertyKey &key)
        -> Option<Value> {
        return primitive_string_property(value, key, key.string_property_kind());
    }

    auto root(Value value) -> Result<Root, HeapError> {
        rstd_try(storage_.get()->validate(value));
        return Ok(Root(storage_, rstd::move(value)));
    }

    auto root_if_traced(const Value &value) -> Result<Option<Root>, HeapError> {
        if (!needs_tracing(value))
            return Ok(None<Root>());
        return Ok(Some(rstd_try(root(value))));
    }

    // Destroy scopes in reverse creation order on each heap.
    template <class State> auto retain_scoped(const State &state) -> ScopedRoots {
        return ScopedRoots(storage_, state);
    }

    // Keep the state at a stable address until the root scope exits.
    template <class State> auto retain_active(const State &state) -> ActiveRoots {
        return ActiveRoots(storage_, state);
    }

    auto root(Rc<PromiseGroup> group) -> Result<PromiseGroupRoot, HeapError> {
        Option<HeapError> failure;
        auto validate = [&](Value value) {
            auto result = storage_.get()->validate(value);
            if (result.is_err())
                failure = Some(result.unwrap_err());
        };
        group->trace(validate);
        if (failure.is_some())
            return Err(*failure);
        return Ok(PromiseGroupRoot(storage_, rstd::move(group)));
    }

  private:
    template <class T> auto allocate_payload(T &&value) -> Box<T> {
        storage_.get()->account_allocation(usize(sizeof(T)));
        return Box<T>::make(rstd::move(value));
    }
    auto allocate_object(Option<ObjectId> prototype) -> Result<ObjectId, HeapError> {
        return allocate_initialized(Object::Initializer{rstd::move(prototype)});
    }
    template <class Init> auto allocate_initialized(Init init) -> Result<ObjectId, HeapError> {
        auto &storage = *storage_.get();
        if (init.prototype.is_some())
            rstd_try(storage.object_index(*init.prototype));
        auto index = storage.next_object;
        auto &slot = storage.objects.vacant(index);
        slot.object.insert(rstd::move(init));
        slot.realm = allocation_realm_;
        storage.next_object = index + usize(1);
        storage.account_allocation(usize(sizeof(ObjectSlot)));
        return Ok(ObjectId{storage.id, index, slot.generation});
    }

  public:
    auto make_object(Option<ObjectId> prototype = None()) -> Result<Root, HeapError> {
        auto id = rstd_try(allocate_object(rstd::move(prototype)));
        return Ok(Root(storage_, Value::Object(id)));
    }

    auto make_host_object(const HostBrand &brand, rstd::uint64_t identity,
                          Option<ObjectId> prototype = None(), Vec<Value> references = {})
        -> Result<Root, HeapError> {
        for (const auto &reference : references)
            rstd_try(storage_->validate(reference));
        auto id = rstd_try(allocate_object(rstd::move(prototype)));
        auto *object = rstd_try(storage_.get()->resolve(id));
        object->data = ObjectData::Host(brand, identity, rstd::move(references));
        storage_.get()->account_allocation(object->payload_bytes());
        return Ok(Root(storage_, Value::Object(id)));
    }

    auto host_object_id(const Value &value, const HostBrand &brand) const
        -> Option<rstd::uint64_t> {
        if (!value.is_Object())
            return None();
        auto result = storage_.get()->resolve(value.as_Object().id);
        if (result.is_err())
            return None();
        const auto &data = result.unwrap()->data;
        if (!data.is_Host() || data.as_Host().brand != brand)
            return None();
        return Some(rstd::uint64_t(data.as_Host().identity));
    }

    // Replace all GC edges atomically, including when a stale or foreign edge is rejected.
    auto set_host_references(ObjectId owner, const HostBrand &brand, Vec<Value> references)
        -> Result<rstd::empty, HeapError> {
        auto *object = rstd_try(storage_.get()->resolve(owner));
        auto &data = object->data;
        if (!data.is_Host() || data.as_Host().brand != brand)
            return Err(HeapError::InvalidHostObject);
        for (const auto &reference : references)
            rstd_try(storage_->validate(reference));
        data.as_Host().references = rstd::move(references);
        storage_.get()->account_allocation(object->payload_bytes());
        return Ok(rstd::empty{});
    }

    auto append_host_reference(ObjectId owner, const HostBrand &brand, Value reference)
        -> Result<rstd::empty, HeapError> {
        auto *object = rstd_try(storage_.get()->resolve(owner));
        auto &data = object->data;
        if (!data.is_Host() || data.as_Host().brand != brand)
            return Err(HeapError::InvalidHostObject);
        rstd_try(storage_->validate(reference));
        auto &edges = data.as_Host().references;
        auto before = edges.capacity();
        edges.push(rstd::move(reference));
        storage_.get()->account_allocation((edges.capacity() - before) * usize(sizeof(Value)));
        return Ok(rstd::empty{});
    }

    // The caller keeps the slot stable and publishes it to the tracer before any collection.
    auto make_object_into(Value &slot, Option<ObjectId> prototype = None())
        -> Result<rstd::empty, HeapError> {
        auto id = rstd_try(allocate_object(rstd::move(prototype)));
        slot.replace_Object(id);
        return Ok(rstd::empty{});
    }

  private:
    auto validate_callable(const Callable &callable) -> Result<rstd::empty, HeapError> {
        auto realm = callable.creation_realm();
        if (realm.is_some() && realm->heap != storage_->id)
            return Err(HeapError::ForeignRealm);
        if (callable.is_Native()) {
            const auto &native = callable.as_Native();
            if ((native.function == NativeFunction::Closure) == native.closure.is_Empty())
                return Err(HeapError::InvalidNativeClosure);
            Option<HeapError> failure;
            auto validate = [&](Value value) {
                auto result = storage_.get()->validate(value);
                if (result.is_err())
                    failure = Some(result.unwrap_err());
            };
            native.closure.trace(validate);
            if (failure.is_some())
                return Err(*failure);
        }
        if (callable.is_Host()) {
            Option<HeapError> failure;
            auto validate = [&](Value value) {
                auto result = storage_.get()->validate(value);
                if (result.is_err())
                    failure = Some(result.unwrap_err());
            };
            callable.as_Host().code.trace(validate);
            if (failure.is_some())
                return Err(*failure);
        }
        if (callable.is_ECMAScript()) {
            const auto &record = callable.as_ECMAScript().code.script_or_module;
            if (record.is_some() && record->realm_id().heap != storage_->id)
                return Err(HeapError::ForeignRealm);
            rstd_try(storage_.get()->resolve(callable.as_ECMAScript().code.environment));
            if (callable.as_ECMAScript().code.home_object.is_some())
                rstd_try(storage_.get()->resolve(*callable.as_ECMAScript().code.home_object));
        }
        if (callable.is_Bound()) {
            const auto &code = callable.as_Bound().code;
            if (!rstd_try(is_callable(code.target())))
                return Err(HeapError::NotCallable);
            rstd_try(storage_.get()->validate(code.receiver()));
            for (const auto &value : code.arguments())
                rstd_try(storage_.get()->validate(value));
            if (code.constructible() != rstd_try(is_constructor(code.target())))
                return Err(HeapError::NotCallable);
        }
        return Ok(rstd::empty{});
    }
    template <class Init>
    auto create_callable(Callable &&callable, Option<ObjectId> prototype, Init initialize)
        -> Result<ObjectId, HeapError> {
        rstd_try(validate_callable(callable));
        auto id = rstd_try(allocate_initialized(Object::CallableInitializer<Init>{
            rstd::move(prototype), callables_, callable, initialize}));
        storage_.get()->account_allocation(usize(sizeof(Callable)));
        return Ok(id);
    }

  public:
    auto make_callable(Callable callable, Option<ObjectId> prototype = None())
        -> Result<Root, HeapError> {
        auto id = rstd_try(create_callable(rstd::move(callable), rstd::move(prototype),
                                           [] { return PropertyStorage{}; }));
        return Ok(Root(storage_, Value::Object(id)));
    }
    auto make_html_dda(HostFunctionCode code, RealmId realm, ObjectId prototype)
        -> Result<Root, HeapError> {
        auto id = rstd_try(create_callable(Callable::Host(rstd::move(code), Some(realm)),
                                           Some(prototype), [] { return PropertyStorage{}; }));
        auto &slot = storage_.get()->objects[id.slot];
        slot.generation |= ObjectId::html_dda_flag;
        id.generation = slot.generation;
        return Ok(Root(storage_, Value::Object(id)));
    }
    auto make_script_function(FunctionCode &&code, ObjectId prototype, JsString name, usize length)
        -> Result<Root, HeapError> {
        Value slot;
        rstd_try(
            make_script_function_into(slot, rstd::move(code), prototype, rstd::move(name), length));
        return Ok(Root(storage_, rstd::move(slot)));
    }
    auto make_script_function_into(Value &slot, FunctionCode &&code, ObjectId prototype,
                                   JsString name, usize length) -> Result<rstd::empty, HeapError> {
        auto id =
            rstd_try(create_callable(Callable::ECMAScript(rstd::move(code)), Some(prototype), [&] {
                return PropertyStorage::Function(length_key_, function_name_key_, rstd::move(name),
                                                 length);
            }));
        slot.replace_Object(id);
        return Ok(rstd::empty{});
    }
    auto proxy(ObjectId id) const -> Result<Option<ProxySnapshot>, HeapError> {
        const auto &data = rstd_try(storage_.get()->resolve(id))->data;
        return Ok(data.is_Proxy() ? Some(ProxySnapshot(data.as_Proxy().value))
                                  : None<ProxySnapshot>());
    }
    auto make_proxy(Value target, Value handler) -> Result<Root, HeapError> {
        if (!target.is_Object() || !handler.is_Object())
            return Err(HeapError::InvalidProxy);
        rstd_try(storage_->validate(target));
        rstd_try(storage_->validate(handler));
        bool callable = rstd_try(is_callable(target));
        bool constructible = rstd_try(is_constructor(target));
        auto result = rstd_try(make_object());
        rstd_try(storage_.get()->resolve(result.value().as_Object().id))->data =
            ObjectData::Proxy(ProxySnapshot{target, handler, callable, constructible});
        return Ok(rstd::move(result));
    }
    auto revoke_proxy(ObjectId id) -> Result<rstd::empty, HeapError> {
        auto &data = rstd_try(storage_.get()->resolve(id))->data;
        if (!data.is_Proxy())
            return Err(HeapError::InvalidProxy);
        data.as_Proxy().value.target = Value::Null();
        data.as_Proxy().value.handler = Value::Null();
        return Ok(rstd::empty{});
    }
    auto make_regexp(Rc<regexp::Program> program, Option<ObjectId> prototype = None(),
                     bool legacy = true) -> Result<Root, HeapError> {
        auto result = rstd_try(make_object(prototype));
        auto id = result.value().as_Object().id;
        rstd_try(define_data_property(
            id, {JsString::from_utf8("lastIndex"_str), Value::Number(0), true, false, false}));
        rstd_try(storage_.get()->resolve(id))->data =
            ObjectData::RegExp(rstd::move(program), legacy);
        return Ok(rstd::move(result));
    }
    auto make_regexp(regexp::Program program, Option<ObjectId> prototype = None())
        -> Result<Root, HeapError> {
        return make_regexp(make_rc<regexp::Program>(rstd::move(program)), prototype);
    }
    auto regexp_legacy_enabled(ObjectId id) const -> Result<bool, HeapError> {
        const auto &data = rstd_try(storage_.get()->resolve(id))->data;
        return Ok(data.is_RegExp() && data.as_RegExp().legacy);
    }
    auto regexp_program(ObjectId id) const -> Result<Rc<regexp::Program>, HeapError> {
        const auto &data = rstd_try(storage_.get()->resolve(id))->data;
        if (!data.is_RegExp())
            return Err(HeapError::NotRegExp);
        return Ok(Rc<regexp::Program>(data.as_RegExp().value));
    }
    auto replace_regexp_program(ObjectId id, Rc<regexp::Program> program)
        -> Result<rstd::empty, HeapError> {
        auto &data = rstd_try(storage_.get()->resolve(id))->data;
        if (!data.is_RegExp())
            return Err(HeapError::NotRegExp);
        data.as_RegExp().value = rstd::move(program);
        return Ok(rstd::empty{});
    }
    auto regexp_source(ObjectId id) const -> Result<Option<JsString>, HeapError> {
        const auto &data = rstd_try(storage_.get()->resolve(id))->data;
        return Ok(data.is_RegExp() ? Some(JsString(data.as_RegExp().value->source()))
                                   : None<JsString>());
    }
    auto regexp_flags(ObjectId id) const -> Result<Option<JsString>, HeapError> {
        const auto &data = rstd_try(storage_.get()->resolve(id))->data;
        return Ok(data.is_RegExp() ? Some(JsString(data.as_RegExp().value->flags().original()))
                                   : None<JsString>());
    }
    auto regexp_named_captures(ObjectId id) const -> Result<Vec<regexp::NamedCapture>, HeapError> {
        const auto &data = rstd_try(storage_.get()->resolve(id))->data;
        if (!data.is_RegExp())
            return Err(HeapError::NotRegExp);
        Vec<regexp::NamedCapture> result;
        for (const auto &name : data.as_RegExp().value->named_captures())
            result.push(regexp::NamedCapture{name.name, name.capture, name.node});
        return Ok(rstd::move(result));
    }
    auto regexp_has_flag(ObjectId id, unsigned code_unit) const -> Result<bool, HeapError> {
        const auto &data = rstd_try(storage_.get()->resolve(id))->data;
        if (!data.is_RegExp())
            return Err(HeapError::NotRegExp);
        return Ok(data.as_RegExp().value->flags().contains(code_unit));
    }
    auto regexp_search(ObjectId id, const JsString &input, usize start = usize(),
                       rstd::uint64_t max_steps = 100000, usize max_states = usize(4096)) const
        -> Result<Option<regexp::Match>, RegExpSearchError> {
        auto resolved = storage_.get()->resolve(id);
        if (resolved.is_err())
            return Err(RegExpSearchError::Storage(resolved.unwrap_err()));
        const auto &data = resolved.unwrap()->data;
        if (!data.is_RegExp())
            return Err(RegExpSearchError::Storage(HeapError::NotRegExp));
        auto match = regexp::search(*data.as_RegExp().value, input, start, max_steps, max_states);
        if (match.is_err())
            return Err(RegExpSearchError::Match(match.unwrap_err()));
        return Ok(match.unwrap());
    }
    auto callable(ObjectId id) const -> Result<Option<Callable>, HeapError> {
        const auto *object = rstd_try(storage_.get()->resolve(id));
        const auto *function = object->function();
        return Ok(function ? Some(Callable(*function)) : None<Callable>());
    }

    class FunctionLink {
        ObjectId id_;
        rstd::uint64_t version_;
        friend class Heap;
        FunctionLink(ObjectId id, rstd::uint64_t version) : id_(id), version_(version) {}

      public:
        inline auto id() const -> const ObjectId & { return id_; }
    };

    // Callable metadata is fixed at allocation. Only collection can release an object slot.
    inline auto valid_function_link(const FunctionLink &link) const -> bool {
        return link.id_.heap == storage_->id && link.version_ == storage_->function_link_version;
    }
    inline auto matches_function(const Value &callee, const FunctionLink &link) const -> bool {
        return callee.is_Object() && callee.as_Object().id == link.id_ && valid_function_link(link);
    }

  private:
    template <class Visitor>
    auto resolve_call_target(const ObjectId *object_id, Visitor &visitor) const {
        if (!object_id)
            return visitor.other(CallTarget::NotCallable());
        const auto &id = *object_id;
        auto resolved = storage_->resolve(id);
        if (resolved.is_err())
            return visitor.invalid(resolved.unwrap_err());
        const auto *object = resolved.unwrap();
        if (object->data.is_Proxy()) {
            const auto &proxy = object->data.as_Proxy().value;
            return visitor.other(proxy.callable ? CallTarget::Proxy(proxy)
                                                : CallTarget::NotCallable());
        }
        const auto *function = object->function();
        if (!function)
            return visitor.other(CallTarget::NotCallable());
        const auto &callable = *function;
        if (callable.is_ECMAScript()) {
            const auto &code = callable.as_ECMAScript().code;
            const FunctionLink target(id, storage_->function_link_version);
            if constexpr (requires { visitor.resolved_function(code, target); })
                return visitor.resolved_function(code, target);
            else
                return visitor.function(code);
        }
        if (callable.is_Native() && callable.as_Native().function != NativeFunction::Closure) {
            const auto &native = callable.as_Native();
            storage_->remember_native({id, native.function, native.realm, native.numeric});
            return visitor.native(native.function, native.realm, native.numeric);
        }
        return visitor.other(CallTarget::Other(callable));
    }

    inline auto linked_native(const ObjectId *id) const -> const HeapStorage::NativeLink * {
        return id && id->heap != 0 ? storage_->native_link(*id) : nullptr;
    }

  public:
    template <class Visitor>
    [[gnu::always_inline]] auto try_linked_native(const Value &callee, Visitor &&visitor) const
        -> bool {
        const auto *link = linked_native(callee.is_Object() ? &callee.as_Object().id : nullptr);
        return link && visitor(link->function, link->realm, link->numeric);
    }
    template <class Visitor>
    inline auto try_linked_numeric(const Value &callee, Visitor &&visitor) const -> bool {
        const auto *link = linked_native(callee.is_Object() ? &callee.as_Object().id : nullptr);
        return link && link->numeric.is_some() && visitor(*link->numeric, link->realm);
    }
    template <class Visitor>
    inline auto select_call_target(const Value &callee, Visitor &&visitor) const {
        const auto *id = callee.is_Object() ? &callee.as_Object().id : nullptr;
        if (const auto *link = linked_native(id))
            return visitor.native(link->function, link->realm, link->numeric);
        auto resolve = [&] { return resolve_call_target(id, visitor); };
        if constexpr (requires {
                          visitor.matches_function(*id);
                          visitor.linked_function(resolve);
                      }) {
            if (id && visitor.matches_function(*id) && storage_->object_index(*id).is_ok())
                return visitor.linked_function(resolve);
        }
        return resolve();
    }
    template <class Native, class Function, class Other, class Invalid>
    auto select_call_target(const Value &callee, Native &&on_native, Function &&on_function,
                            Other &&on_other, Invalid &&on_invalid) const {
        struct Visitor {
            Native &native;
            Function &function;
            Other &other;
            Invalid &invalid;
        };
        return select_call_target(callee, Visitor{on_native, on_function, on_other, on_invalid});
    }
    auto call_target(const Value &callee) const -> Result<CallTarget, HeapError> {
        return select_call_target(
            callee,
            [](NativeFunction function, Option<RealmId> realm,
               Option<NumericBuiltin> numeric) -> Result<CallTarget, HeapError> {
                return Ok(CallTarget::Native(function, realm, numeric));
            },
            [](const FunctionCode &function) -> Result<CallTarget, HeapError> {
                return Ok(CallTarget::Other(Callable::ECMAScript(FunctionCode(function))));
            },
            [](CallTarget target) -> Result<CallTarget, HeapError> {
                return Ok(rstd::move(target));
            },
            [](HeapError error) -> Result<CallTarget, HeapError> { return Err(error); });
    }
    // Unlike GetFunctionRealm the object's own realm survives proxy revocation.
    auto object_realm(ObjectId id) const -> Result<RealmId, HeapError> {
        auto index = rstd_try(storage_->object_index(id));
        return Ok(RealmId{storage_->id, storage_->objects[index].realm});
    }
    auto function_realm(ObjectId id, RealmId current) const -> Result<RealmId, HeapError> {
        if (current.heap != storage_->id)
            return Err(HeapError::ForeignRealm);
        for (;;) {
            const auto *object = rstd_try(storage_->resolve(id));
            if (object->data.is_Proxy()) {
                const auto &proxy = object->data.as_Proxy().value;
                if (!proxy.callable)
                    return Err(HeapError::NotCallable);
                if (proxy.revoked())
                    return Err(HeapError::RevokedProxy);
                id = proxy.target.as_Object().id;
                continue;
            }
            const auto *function = object->function();
            if (!function)
                return Err(HeapError::NotCallable);
            if (function->is_Bound()) {
                id = function->as_Bound().code.target().as_Object().id;
                continue;
            }
            auto realm = function->creation_realm();
            return Ok(realm.is_some() ? *realm : current);
        }
    }
    auto initialize_instance_elements(ObjectId id, Vec<ClassFieldDefinition> fields,
                                      Vec<PrivateElement> methods = {}, Vec<Value> early = {})
        -> Result<rstd::empty, HeapError> {
        auto object = rstd_try(storage_.get()->resolve(id));
        const auto *function = object->function();
        if (!function || !function->is_ECMAScript() ||
            !function->as_ECMAScript().code.constructible)
            return Err(HeapError::NotCallable);
        if (object->instance_elements.is_some())
            return Err(HeapError::FieldsAlreadyInitialized);
        for (const auto &fn : early)
            if (!rstd_try(is_callable(fn)))
                return Err(HeapError::NotCallable);
        for (const auto &field : fields) {
            if (field.initializer.is_some() && !rstd_try(is_callable(*field.initializer)))
                return Err(HeapError::NotCallable);
            for (const auto &fn : field.transforms)
                if (!rstd_try(is_callable(fn)))
                    return Err(HeapError::NotCallable);
            for (const auto &fn : field.extra)
                if (!rstd_try(is_callable(fn)))
                    return Err(HeapError::NotCallable);
        }
        for (usize i{}; i < methods.len(); ++i) {
            if (methods[i].data.is_Field())
                return Err(HeapError::NotCallable);
            rstd_try(validate_private_element(methods[i]));
            for (usize j{}; j < i; ++j)
                if (methods[i].name == methods[j].name)
                    return Err(HeapError::DuplicatePrivateElement);
        }
        object->instance_elements =
            Some(ClassInstanceElements(rstd::move(fields), rstd::move(methods), rstd::move(early)));
        return Ok(rstd::empty{});
    }
    auto instance_elements(ObjectId id) const -> Result<Option<ClassInstanceElements>, HeapError> {
        const auto &elements = rstd_try(storage_.get()->resolve(id))->instance_elements;
        return Ok(elements.is_some() ? Some(ClassInstanceElements(*elements))
                                     : None<ClassInstanceElements>());
    }
    auto private_has(ObjectId id, const PrivateName &name) const -> Result<bool, HeapError> {
        const auto object = rstd_try(storage_.get()->resolve(id));
        for (const auto &element : object->private_elements)
            if (element.name == name)
                return Ok(true);
        return Ok(false);
    }

  private:
    auto validate_private_element(const PrivateElement &element) const
        -> Result<rstd::empty, HeapError> {
        const auto &data = element.data;
        if (data.is_Field())
            return storage_->validate(data.as_Field().value);
        if (data.is_Method()) {
            if (!rstd_try(is_callable(data.as_Method().value)))
                return Err(HeapError::NotCallable);
        } else {
            const auto &accessor = data.as_Accessor();
            if ((!accessor.getter.is_Undefined() && !rstd_try(is_callable(accessor.getter))) ||
                (!accessor.setter.is_Undefined() && !rstd_try(is_callable(accessor.setter))))
                return Err(HeapError::NotCallable);
        }
        return Ok(rstd::empty{});
    }

  public:
    auto private_add(ObjectId id, PrivateElement element) -> Result<rstd::empty, HeapError> {
        auto object = rstd_try(storage_.get()->resolve(id));
        rstd_try(validate_private_element(element));
        if (rstd_try(private_has(id, element.name)))
            return Err(HeapError::DuplicatePrivateElement);
        object->private_elements.push(rstd::move(element));
        return Ok(rstd::empty{});
    }
    auto private_get_access(ObjectId id, const PrivateName &name) const
        -> Result<PropertyRead, HeapError> {
        const auto object = rstd_try(storage_.get()->resolve(id));
        for (const auto &element : object->private_elements) {
            if (!(element.name == name))
                continue;
            const auto &data = element.data;
            if (data.is_Field())
                return Ok(PropertyRead::Value(data.as_Field().value));
            if (data.is_Method())
                return Ok(PropertyRead::Value(data.as_Method().value));
            if (data.as_Accessor().getter.is_Undefined())
                return Err(HeapError::MissingPrivateGetter);
            return Ok(PropertyRead::Getter(data.as_Accessor().getter));
        }
        return Err(HeapError::MissingPrivateElement);
    }
    auto private_set_access(ObjectId id, const PrivateName &name, Value value)
        -> Result<PropertyWrite, HeapError> {
        auto object = rstd_try(storage_.get()->resolve(id));
        rstd_try(storage_->validate(value));
        for (auto &element : object->private_elements) {
            if (!(element.name == name))
                continue;
            auto &data = element.data;
            if (data.is_Field()) {
                data.as_Field().value = rstd::move(value);
                return Ok(PropertyWrite::Stored(true));
            }
            if (data.is_Method() || data.as_Accessor().setter.is_Undefined())
                return Err(HeapError::PrivateElementNotWritable);
            return Ok(PropertyWrite::Setter(data.as_Accessor().setter));
        }
        return Err(HeapError::MissingPrivateElement);
    }
    auto is_callable(const Value &value) const -> Result<bool, HeapError> {
        if (!value.is_Object())
            return Ok(false);
        const auto *object = rstd_try(storage_->resolve(value.as_Object().id));
        if (object->data.is_Proxy())
            return Ok(bool(object->data.as_Proxy().value.callable));
        return Ok(object->callable.is_some());
    }
    // Callable payloads are boxed. The borrow survives object growth, but not GC or re-entry.
    auto borrow_ordinary_constructor(const Value &value) const -> const FunctionCode * {
        if (!value.is_Object())
            return nullptr;
        auto slot = storage_->resolve(value.as_Object().id);
        if (slot.is_err())
            return nullptr;
        const auto *object = slot.unwrap();
        if (!object->data.is_Ordinary() || object->instance_elements.is_some())
            return nullptr;
        const auto *callable = object->function();
        if (!callable || !callable->is_ECMAScript())
            return nullptr;
        const auto &code = callable->as_ECMAScript().code;
        if (!code.constructible || code.constructor_kind != ConstructorKind::Base ||
            code.script.function(code.function).kind != FunctionKind::Ordinary)
            return nullptr;
        return &code;
    }
    auto is_constructor(const Value &value) const -> Result<bool, HeapError> {
        if (!value.is_Object())
            return Ok(false);
        auto snapshot = rstd_try(proxy(value.as_Object().id));
        if (snapshot.is_some())
            return Ok(bool(snapshot->constructible));
        auto function = rstd_try(callable(value.as_Object().id));
        if (function.is_none())
            return Ok(false);
        if (function->is_Host())
            return Ok(false);
        if (function->is_Native())
            return Ok(native_constructor(function->as_Native().function));
        if (function->is_Bound())
            return Ok(function->as_Bound().code.constructible());
        return Ok(bool(function->as_ECMAScript().code.constructible));
    }
    auto make_bound_function(Value target, Value receiver, slice<Value> arguments,
                             Option<ObjectId> proto) -> Result<Root, HeapError> {
        if (!rstd_try(is_callable(target)))
            return Err(HeapError::NotCallable);
        Vec<Value> stored;
        for (const auto &argument : arguments)
            stored.push(Value(argument));
        return make_callable(Callable::Bound(BoundFunctionCode{target, receiver, rstd::move(stored),
                                                               rstd_try(is_constructor(target))}),
                             proto);
    }
    auto make_bound_function(Value target, Value receiver, slice<Value> arguments)
        -> Result<Root, HeapError> {
        if (!rstd_try(is_callable(target)))
            return Err(HeapError::NotCallable);
        return make_bound_function(target, receiver, arguments,
                                   rstd_try(prototype(target.as_Object().id)));
    }
    auto make_arguments(slice<Value> values, slice<BoundName> parameters,
                        Option<EnvironmentId> mapped_environment, Value callee, Value thrower,
                        ObjectId prototype, Value iterator_method) -> Result<Root, HeapError> {
        if (mapped_environment.is_some())
            rstd_try(storage_.get()->resolve(*mapped_environment));
        auto root = rstd_try(make_object(Some(prototype)));
        auto object_id = root.value().as_Object().id;
        rstd_try(storage_.get()->resolve(object_id))->data = ObjectData::Arguments();
        for (usize i{}; i < values.len(); ++i) {
            auto key = number::to_string(static_cast<double>(i.to_primitive()));
            rstd_try(define_data_property(object_id, {key, values[i], true, true, true}));
            if (mapped_environment.is_some() && i < parameters.len()) {
                bool last = true;
                for (usize j = i + usize(1); j < parameters.len(); ++j)
                    if (parameters[j].name == parameters[i].name)
                        last = false;
                if (last)
                    rstd_try(storage_.get()->resolve(object_id))
                        ->arguments.push(
                            ArgumentMapping{key, *mapped_environment, parameters[i].name});
            }
        }
        rstd_try(define_data_property(
            object_id,
            {JsString::from_utf8("length"_str),
             Value::Number(static_cast<double>(values.len().to_primitive())), true, false, true}));
        if (mapped_environment.is_some())
            rstd_try(define_data_property(object_id, {JsString::from_utf8("callee"_str),
                                                      rstd::move(callee), true, false, true}));
        else
            rstd_try(define_accessor_property(
                object_id, {JsString::from_utf8("callee"_str), thrower, thrower, false, false}));
        rstd_try(define_data_property(object_id, {JsSymbol::well_known(WellKnownSymbol::Iterator),
                                                  rstd::move(iterator_method), true, false, true}));
        return Ok(rstd::move(root));
    }

  private:
    friend class RootedExecutionContext;
    // A stale environment in a retained execution is an invariant violation.
    [[gnu::always_inline]] auto root_active(EnvironmentId environment) -> EnvironmentRoot {
        storage_.get()->environment_index(environment).unwrap();
        return EnvironmentRoot(storage_, environment);
    }

  public:
    auto root(EnvironmentId environment) -> Result<EnvironmentRoot, HeapError> {
        rstd_try(storage_.get()->environment_index(environment));
        return Ok(EnvironmentRoot(storage_, environment));
    }

  private:
    auto try_reset_block(EnvironmentId id, EnvironmentId outer) -> bool {
        auto &storage = *storage_.get();
        auto index = storage.environment_index(id);
        if (index.is_err())
            return false;
        auto &slot = storage.environments[index.unwrap()];
        if (slot.roots || !slot.environment->is_Declarative())
            return false;
        auto &record = slot.environment->as_Declarative().record;
        auto parent = record.outer();
        if (parent.is_none() || *parent != outer)
            return false;
        record.reset_block();
        return true;
    }
    auto allocate_environment(EnvironmentRecord record, FunctionBindings *function = nullptr)
        -> Result<EnvironmentRoot, HeapError> {
        auto outer = record.outer();
        if (outer.is_some())
            rstd_try(storage_.get()->resolve(*outer));
        if (record.is_Object())
            rstd_try(storage_.get()->resolve(record.as_Object().record.object));
        else if (function) {
            rstd_try(storage_.get()->validate(function->this_value));
            rstd_try(storage_.get()->validate(function->new_target));
            if (function->function_object.is_some() &&
                !rstd_try(is_callable(Value::Object(*function->function_object))))
                return Err(HeapError::NotCallable);
            if (function->home_object.is_some())
                rstd_try(storage_.get()->resolve(*function->home_object));
        }
        const auto id = reserve_environment();
        auto &slot = storage_.get()->environments[id.slot];
        slot.environment.insert(rstd::move(record));
        if (function)
            slot.environment->as_Declarative().record.install_function(rstd::move(*function));
        return Ok(EnvironmentRoot(storage_, id));
    }
    auto reserve_environment() -> EnvironmentId {
        auto &storage = *storage_.get();
        auto index = storage.next_environment;
        for (; index < storage.environments.len(); ++index)
            if (storage.environments[index].environment.is_none() &&
                storage.environments[index].generation != ~rstd::uint64_t(0))
                break;
        if (index == storage.environments.len())
            storage.environments.push(EnvironmentSlot{});
        auto &slot = storage.environments[index];
        storage.next_environment = index + usize(1);
        storage.account_allocation(usize(sizeof(EnvironmentSlot)));
        return {storage.id, index, slot.generation};
    }
    auto can_allocate_capture() const -> bool {
        // Crossing the collection threshold must still interrupt parameter initialization.
        return storage_->bytes_until_collection > usize(sizeof(EnvironmentSlot));
    }
    // The caller is a resolved function. No collection or callback precedes publication.
    auto allocate_capture(const Rc<CaptureLayout> &layout, const FunctionCode &code,
                          const FunctionLink &target, const Value &receiver, slice<Value> arguments,
                          bool lexical_this, CaptureLayout::Initialization init) -> EnvironmentId {
        auto &storage = *storage_.get();
        const auto count = layout->parameters();
        storage.environment_index(code.environment).unwrap();
        if (!lexical_this)
            storage.validate(receiver).unwrap();
        for (usize i{}; i < count && i < arguments.len(); ++i)
            storage.validate(arguments[i]).unwrap();
        const auto id = reserve_environment();
        auto &slot = storage.environments[id.slot];
        slot.environment.insert(DeclarativeRecord::Scope{code.environment});
        auto &record = slot.environment->as_Declarative().record;
        if (!lexical_this)
            record.install_function(
                {receiver, {}, code.home_object, true, Some(ObjectId(target.id())), false});
        record.initialize_capture(layout, arguments, init);
        return id;
    }

    auto allocate_closed_capture(const Rc<CaptureLayout> &layout, EnvironmentId outer,
                                 slice<Value> arguments, slice<Value> constants) -> EnvironmentId {
        if (layout->is_empty())
            return outer;
        auto &storage = *storage_.get();
        storage.environment_index(outer).unwrap();
        const auto id = reserve_environment();
        auto &slot = storage.environments[id.slot];
        slot.environment.insert(DeclarativeRecord::Scope{outer});
        slot.environment->as_Declarative().record.initialize_closed(
            layout, arguments, constants,
            [&](const Value &value) { storage.validate(value).unwrap(); });
        return id;
    }

    auto close_capture(EnvironmentId id, const Rc<CaptureLayout> &layout) -> EnvironmentId {
        auto *record = declarative_environment(id).unwrap();
        if (layout->is_empty())
            return record->outer().unwrap();
        record->close_capture(layout);
        storage_.get()->binding_layout_changed(id);
        return id;
    }

    auto declarative_environment(EnvironmentId id) -> Result<DeclarativeRecord *, HeapError> {
        auto record = rstd_try(storage_.get()->resolve(id));
        if (!record->is_Declarative())
            return Err(HeapError::RequiresCall);
        return Ok(&record->as_Declarative().record);
    }
    auto declarative_environment(EnvironmentId id) const
        -> Result<const DeclarativeRecord *, HeapError> {
        auto record = rstd_try(storage_.get()->resolve(id));
        if (!record->is_Declarative())
            return Err(HeapError::RequiresCall);
        return Ok(&record->as_Declarative().record);
    }

  public:
    auto make_environment(Option<EnvironmentId> outer = None())
        -> Result<EnvironmentRoot, HeapError> {
        return allocate_environment(EnvironmentRecord::Declarative(DeclarativeRecord(outer)));
    }
    auto make_simple_catch_environment(EnvironmentId outer) -> Result<EnvironmentRoot, HeapError> {
        DeclarativeRecord record(Some(outer));
        record.bindings_.as_List().simple_catch = true;
        return allocate_environment(EnvironmentRecord::Declarative(rstd::move(record)));
    }
    auto conflicts_with_eval_var(EnvironmentId id, const JsString &name) const
        -> Result<bool, HeapError> {
        auto entry = rstd_try(storage_.get()->resolve(id));
        if (entry->is_Object())
            return Ok(false);
        const auto &record = entry->as_Declarative().record;
        if (record.bindings_.is_List() && record.bindings_.as_List().simple_catch)
            return Ok(false);
        return Ok(record.has(name));
    }
    auto make_module_environment(Option<EnvironmentId> outer = None())
        -> Result<EnvironmentRoot, HeapError> {
        return allocate_environment(
            EnvironmentRecord::Declarative(DeclarativeRecord(outer, None(), true)));
    }
    auto module_import_meta(EnvironmentId id) -> Result<Root, HeapError> {
        for (;;) {
            auto *record = rstd_try(storage_.get()->resolve(id));
            if (record->is_Declarative() && record->as_Declarative().record.is_module()) {
                auto existing = record->as_Declarative().record.import_meta();
                if (existing.is_some())
                    return root(Value::Object(*existing));
                auto object = rstd_try(make_object());
                rstd_try(declarative_environment(id))
                    ->set_import_meta(object.value().as_Object().id);
                return Ok(rstd::move(object));
            }
            auto outer = record->outer();
            if (outer.is_none())
                return Err(HeapError::NotModule);
            id = *outer;
        }
    }
    auto make_function_environment(EnvironmentId outer, FunctionBindings bindings)
        -> Result<EnvironmentRoot, HeapError> {
        return allocate_environment(EnvironmentRecord::Declarative(DeclarativeRecord(Some(outer))),
                                    &bindings);
    }
    auto make_object_environment(ObjectId object, bool with_environment,
                                 Option<EnvironmentId> outer = None())
        -> Result<EnvironmentRoot, HeapError> {
        return allocate_environment(
            EnvironmentRecord::Object(ObjectEnvironmentRecord{object, with_environment, outer}));
    }
    auto object_environment(EnvironmentId id) const
        -> Result<Option<ObjectEnvironmentRecord>, HeapError> {
        auto record = rstd_try(storage_.get()->resolve(id));
        return Ok(record->is_Object() ? Some(ObjectEnvironmentRecord(record->as_Object().record))
                                      : None<ObjectEnvironmentRecord>());
    }
    inline auto binding_layout_version() const -> rstd::uint64_t {
        return storage_->binding_layout_version;
    }
    auto lookup_environment_binding(EnvironmentId id, const JsString &name, bool link = false)
        -> Result<EnvironmentBindingLookup, HeapError> {
        auto &storage = *storage_.get();
        auto &slot = storage.environments[rstd_try(storage.environment_index(id))];
        const auto &record = *slot.environment;
        if (record.is_Object()) {
            const auto &object = record.as_Object().record;
            return Ok(EnvironmentBindingLookup{object.outer, Some(ObjectId(object.object)),
                                               object.with_environment, None()});
        }
        if (link)
            slot.linked = true;
        const auto &declarative = record.as_Declarative().record;
        const auto version = slot.linked ? storage.binding_layout_version : 0;
        auto binding = declarative.find_binding(name).map(
            [id, version](auto position) { return DeclarativeBindingSlot(id, position, version); });
        return Ok(EnvironmentBindingLookup{declarative.outer(), None(), false, binding});
    }
    auto function_environment(EnvironmentId id) const -> Result<Option<EnvironmentId>, HeapError> {
        for (;;) {
            auto *record = rstd_try(storage_.get()->resolve(id));
            if (record->is_Declarative() &&
                record->as_Declarative().record.function_bindings().is_some())
                return Ok(Some(EnvironmentId(id)));
            auto outer = record->outer();
            if (outer.is_none())
                return Ok(None<EnvironmentId>());
            id = *outer;
        }
    }
    auto function_bindings(EnvironmentId id) const -> Result<Option<FunctionBindings>, HeapError> {
        auto environment = rstd_try(function_environment(id));
        if (environment.is_none())
            return Ok(None<FunctionBindings>());
        auto record = rstd_try(declarative_environment(*environment));
        return Ok(Some(FunctionBindings(*record->function_bindings())));
    }
    auto resolve_this_binding(EnvironmentId id) const -> Result<Option<Value>, EnvironmentError> {
        for (;;) {
            auto *record = rstd_try(storage_.get()->resolve(id).map_err(
                [](HeapError e) { return EnvironmentError::Storage(e); }));
            if (record->is_Declarative()) {
                const auto &environment = record->as_Declarative().record;
                if (environment.is_module())
                    return Ok(Some(Value{}));
                if (environment.function_bindings().is_some()) {
                    auto value = rstd_try(environment.get_this_binding().map_err(
                        [](BindingError e) { return EnvironmentError::Binding(e); }));
                    return Ok(Some(rstd::move(value)));
                }
            }
            auto outer = record->outer();
            if (outer.is_none())
                return Ok(None<Value>());
            id = *outer;
        }
    }
    auto get_this_binding(EnvironmentId id) const -> Result<Value, EnvironmentError> {
        auto binding = rstd_try(resolve_this_binding(id));
        if (binding.is_none())
            return Err(EnvironmentError::Binding(BindingError::Missing));
        return Ok(binding.unwrap());
    }
    auto bind_this_value(EnvironmentId id, Value value) -> Result<Value, EnvironmentError> {
        rstd_try(storage_.get()->validate(value).map_err(
            [](HeapError e) { return EnvironmentError::Storage(e); }));
        auto environment = rstd_try(function_environment(id).map_err(
            [](HeapError e) { return EnvironmentError::Storage(e); }));
        if (environment.is_none())
            return Err(EnvironmentError::Binding(BindingError::Missing));
        return declarative_environment(*environment)
            .unwrap()
            ->bind_this_value(rstd::move(value))
            .map_err([](BindingError e) { return EnvironmentError::Binding(e); });
    }
    auto outer_environment(EnvironmentId id) const -> Result<Option<EnvironmentId>, HeapError> {
        return Ok(rstd_try(storage_.get()->resolve(id))->outer());
    }
    auto has_binding(EnvironmentId id, const JsString &name) const -> Result<bool, HeapError> {
        return Ok(rstd_try(declarative_environment(id))->has(name));
    }
    struct DeclarativeRead {
        Option<EnvironmentId> environment;
        const Value *value{};
        rstd::uint64_t steps{};
    };
    // No re-entry or mutation is allowed while the value is borrowed.
    auto borrow_declarative_binding(EnvironmentId id, const JsString &name,
                                    rstd::uint64_t limit) const
        -> Result<DeclarativeRead, HeapError> {
        DeclarativeRead read;
        while (read.steps < limit) {
            auto *record = rstd_try(declarative_environment(id));
            ++read.steps;
            if (auto position = record->find_binding(name); position.is_some()) {
                read.environment = Some(EnvironmentId(id));
                read.value = record->borrow_direct(*position);
                break;
            }
            auto outer = record->outer();
            if (outer.is_none())
                break;
            id = *outer;
        }
        return Ok(rstd::move(read));
    }
    auto resolve_binding(EnvironmentId id, const JsString &name) const
        -> Result<Option<EnvironmentId>, HeapError> {
        auto read = rstd_try(borrow_declarative_binding(id, name, ~rstd::uint64_t(0)));
        return Ok(rstd::move(read.environment));
    }
    auto initialize_simple_parameters(EnvironmentId id, slice<BoundName> parameters,
                                      slice<Value> arguments) -> Result<rstd::empty, HeapError> {
        auto *record = rstd_try(declarative_environment(id));
        if (record->binding_count() != usize())
            return Err(HeapError::RequiresCall);
        for (usize i{}; i < parameters.len() && i < arguments.len(); ++i)
            rstd_try(storage_.get()->validate(arguments[i]));
        record->initialize_parameters(
            parameters.len(), arguments,
            [&](usize i) -> const JsString & { return parameters[i].name; }, binding_buffers_);
        if (!parameters.is_empty())
            storage_.get()->binding_layout_changed(id);
        return Ok(rstd::empty{});
    }
    auto create_binding(EnvironmentId id, JsString name, bool mutable_, bool strict = false,
                        bool deletable = false) -> Result<rstd::empty, EnvironmentError> {
        auto *record = rstd_try(declarative_environment(id).map_err(
            [](HeapError e) { return EnvironmentError::Storage(e); }));
        auto result = record->create(rstd::move(name), mutable_, strict, deletable);
        if (result.is_ok())
            storage_.get()->binding_layout_changed(id);
        return result.map_err([](BindingError e) { return EnvironmentError::Binding(e); });
    }
    auto create_import_binding(EnvironmentId id, JsString name, EnvironmentId target,
                               JsString target_name) -> Result<rstd::empty, EnvironmentError> {
        rstd_try(declarative_environment(target).map_err(
            [](HeapError e) { return EnvironmentError::Storage(e); }));
        auto *record = rstd_try(declarative_environment(id).map_err(
            [](HeapError e) { return EnvironmentError::Storage(e); }));
        auto result =
            record->create_import(rstd::move(name), ImportTarget{target, rstd::move(target_name)});
        if (result.is_ok())
            storage_.get()->binding_layout_changed(id);
        return result.map_err([](BindingError e) { return EnvironmentError::Binding(e); });
    }
    auto initialize_binding(EnvironmentId id, const JsString &name, Value value)
        -> Result<rstd::empty, EnvironmentError> {
        rstd_try(storage_.get()->validate(value).map_err(
            [](HeapError e) { return EnvironmentError::Storage(e); }));
        auto *record = rstd_try(declarative_environment(id).map_err(
            [](HeapError e) { return EnvironmentError::Storage(e); }));
        return record->initialize(name, rstd::move(value)).map_err([](BindingError e) {
            return EnvironmentError::Binding(e);
        });
    }

  private:
    auto read_binding(EnvironmentId id, const JsString &name,
                      Option<DeclarativeBindingPosition> position) const
        -> Result<Value, EnvironmentError> {
        Vec<ImportTarget> visited;
        JsString target_name;
        const JsString *current_name = &name;
        for (;;) {
            auto *record = rstd_try(declarative_environment(id).map_err(
                [](HeapError e) { return EnvironmentError::Storage(e); }));
            auto binding =
                rstd_try((position.is_some() ? record->get(*position, *current_name)
                                             : record->get(*current_name))
                             .map_err([](BindingError e) { return EnvironmentError::Binding(e); }));
            if (binding.is_Direct())
                return Ok(rstd::move(binding.as_Direct().value));
            for (const auto &entry : visited)
                if (entry.environment == id && entry.name == *current_name)
                    return Err(EnvironmentError::Binding(BindingError::CyclicImport));
            visited.push(ImportTarget{id, *current_name});
            auto target = rstd::move(binding.as_Indirect().target);
            id = target.environment;
            target_name = rstd::move(target.name);
            current_name = &target_name;
            position = None();
        }
    }

  public:
    auto get_binding(EnvironmentId id, const JsString &name) const
        -> Result<Value, EnvironmentError> {
        return read_binding(id, name, None());
    }
    auto get_binding(DeclarativeBindingSlot slot, const JsString &name) const
        -> Result<Value, EnvironmentError> {
        return read_binding(slot.environment_, name, Some(slot.position_));
    }

  private:
    struct CaptureRead {
        Option<DeclarativeBindingSlot> slot;
        rstd::uint64_t steps{};
    };
    [[gnu::always_inline]] auto read_capture(EnvironmentId id, const JsString &name,
                                             CaptureRead &link, rstd::uint64_t budget)
        -> const Value * {
        if (link.slot.is_some() && link.steps <= budget) {
            if (const auto *value = borrow_direct_binding(*link.slot))
                return value;
        }
        return link_capture(id, name, link, budget);
    }
    [[gnu::noinline]] auto link_capture(EnvironmentId id, const JsString &name, CaptureRead &link,
                                        rstd::uint64_t budget) -> const Value * {
        // Link every intervening scope so inserting a shadow invalidates the slot.
        for (rstd::uint64_t step = 0; step < budget; ++step) {
            auto found = lookup_environment_binding(id, name, true);
            if (found.is_err())
                return nullptr;
            const auto result = found.unwrap();
            if (result.object.is_some())
                return nullptr;
            if (result.binding.is_some()) {
                link = {result.binding, step + 1};
                return borrow_direct_binding(*link.slot);
            }
            if (result.outer.is_none())
                return nullptr;
            id = *result.outer;
        }
        return nullptr;
    }

  public:
    auto borrow_direct_binding(const DeclarativeBindingSlot &slot) const -> const Value * {
        if (slot.layout_version_ != binding_layout_version())
            return nullptr;
        auto record = declarative_environment(slot.environment_);
        return record.is_ok() ? record.unwrap()->borrow_direct(slot.position_) : nullptr;
    }

  private:
    // The holder must be resolved first or kept rooted with a unique shared layout.
    // A Vec move preserves the buffer. Erasing or relocating entries changes the layout.
    static inline auto data_property(const ObjectProperties &table, const OrdinaryDataSlot &slot)
        -> const Property * {
        if (slot.layout_version_ != table.layout_version())
            return nullptr;
        return slot.property_;
    }
    static inline auto data_property(ObjectProperties &table, const OrdinaryDataSlot &slot)
        -> Property * {
        // Only a mutable table can redeem a slot issued by a const lookup for writing.
        return const_cast<Property *>(
            data_property(static_cast<const ObjectProperties &>(table), slot));
    }
    static inline auto borrow_data(const ObjectProperties &table, const OrdinaryDataSlot &slot)
        -> const Value * {
        const auto *property = data_property(table, slot);
        return property ? &property->value : nullptr;
    }

  public:
    class DataRead {
        OrdinaryDataSlot slot_{ObjectId{}, nullptr, 0};
        friend class Heap;

        explicit DataRead(OrdinaryDataSlot slot) : slot_(slot) {}
        inline auto borrow(const ObjectProperties &table) const -> const Value * {
            return borrow_data(table, slot_);
        }

      public:
        DataRead() = default;
        inline auto slot() const -> const OrdinaryDataSlot & { return slot_; }
    };

    class GlobalObject {
        Root root_;
        ObjectId id_;
        Rc<ObjectProperties> table_;
        friend class Heap;

        GlobalObject(Root root, ObjectId id, Rc<ObjectProperties> table)
            : root_(rstd::move(root)), id_(id), table_(rstd::move(table)) {}

      public:
        inline auto borrow(const DataRead &read) const -> const Value * {
            const auto *table = table_.get();
            return table ? read.borrow(*table) : nullptr;
        }
        inline auto id() const -> ObjectId { return id_; }
        inline auto borrow(const OrdinaryDataSlot &slot) const -> const Value * {
            const auto *table = table_.get();
            return table ? borrow_data(*table, slot) : nullptr;
        }
    };

  private:
    friend class GlobalEnvironment;
    // Borrowed by the active frame. Only the identity and version survive in binding links.
    class BindingScope {
        rstd::uint64_t identity_{};
        const rstd::uint64_t *layout_{};
        const ObjectProperties *table_{};
        friend class Heap;
        BindingScope(rstd::uint64_t identity, const HeapStorage &storage,
                     const ObjectProperties *table)
            : identity_(identity), layout_(&storage.binding_layout_version), table_(table) {}

      public:
        BindingScope() = default;
        auto identity() const -> rstd::uint64_t { return identity_; }
        inline auto matches(rstd::uint64_t identity, rstd::uint64_t version) const -> bool {
            return identity && identity_ == identity && *layout_ == version;
        }
        inline auto borrow(const DataRead &read) const -> const Value * {
            return table_ ? read.borrow(*table_) : nullptr;
        }
    };
    auto binding_scope(EnvironmentId start, const GlobalObject &object) -> BindingScope {
        auto &storage = *storage_.get();
        auto index = storage.environment_index(start);
        if (index.is_err())
            return {};
        auto &slot = storage.environments[index.unwrap()];
        if (!slot.binding_identity) {
            static rstd::uint64_t next = 1;
            slot.binding_identity = __atomic_fetch_add(&next, 1, __ATOMIC_RELAXED);
            if (!slot.binding_identity)
                rstd::panic("binding scope identity exhausted");
        }
        return BindingScope(slot.binding_identity, storage, object.table_.get());
    }

  public:
    auto root_global_object(ObjectId id) -> Result<GlobalObject, HeapError> {
        auto &object = *rstd_try(storage_.get()->resolve(id));
        Rc<ObjectProperties> table;
        if (object.data.is_Ordinary()) {
            if (!object.property_storage.is_Shared())
                storage_.get()->invalidate_property_paths(object);
            table = object.share_properties();
        }
        return Ok(GlobalObject(Root(storage_, Value::Object(id)), id, rstd::move(table)));
    }

    struct LocalBinding {
        EnvironmentId environment;
        const JsString &name;
    };
    struct GlobalBinding {
        GlobalObject &object;
        const OrdinaryDataSlot &slot;
    };

  private:
    auto mutable_binding(const DeclarativeBindingSlot &slot) -> Value * {
        if (slot.layout_version_ != binding_layout_version())
            return nullptr;
        auto record = declarative_environment(slot.environment_);
        return record.is_ok() ? record.unwrap()->borrow_mutable(slot.position_) : nullptr;
    }
    auto mutable_binding(LocalBinding binding) -> Value * {
        auto environment = declarative_environment(binding.environment);
        if (environment.is_err())
            return nullptr;
        auto &record = *environment.unwrap();
        auto position = record.find_binding(binding.name);
        return position.is_some() ? record.borrow_mutable(*position) : nullptr;
    }
    auto mutable_binding(GlobalBinding binding) -> Value * {
        const auto &slot = binding.slot;
        auto *table = binding.object.table_.get();
        if (!table || slot.object_.heap != storage_->id)
            return nullptr;
        auto *property = data_property(*table, slot);
        return property && property->writable ? &property->value : nullptr;
    }

  public:
    // The callbacks must not reenter the heap while a cell is borrowed.
    template <class Slot, class Update>
    inline auto try_update_number(const Slot &slot, Update update) -> bool {
        auto *value = mutable_binding(slot);
        return value && value->is_Number() && update(value->as_Number().value);
    }
    template <class Slot, class Charge>
    auto write_direct_binding(const Slot &slot, const Value &value, Charge charge)
        -> Result<bool, HeapError> {
        auto *destination = mutable_binding(slot);
        if (!destination || !charge())
            return Ok(false);
        rstd_try(storage_->validate(value));
        *destination = value;
        return Ok(true);
    }
    auto set_binding(EnvironmentId id, const JsString &name, Value value, bool strict)
        -> Result<rstd::empty, EnvironmentError> {
        return set_binding(id, None<DeclarativeBindingPosition>(), name, rstd::move(value), strict);
    }
    auto set_binding(DeclarativeBindingSlot slot, const JsString &name, Value value, bool strict)
        -> Result<rstd::empty, EnvironmentError> {
        return set_binding(slot.environment_, Some(slot.position_), name, rstd::move(value),
                           strict);
    }

  private:
    auto set_binding(EnvironmentId id, Option<DeclarativeBindingPosition> position,
                     const JsString &name, Value value, bool strict)
        -> Result<rstd::empty, EnvironmentError> {
        rstd_try(storage_.get()->validate(value).map_err(
            [](HeapError e) { return EnvironmentError::Storage(e); }));
        auto *record = rstd_try(declarative_environment(id).map_err(
            [](HeapError e) { return EnvironmentError::Storage(e); }));
        auto count = record->binding_count();
        auto result = position.is_some() ? record->set(*position, name, rstd::move(value), strict)
                                         : record->set(name, rstd::move(value), strict);
        if (record->binding_count() != count)
            storage_.get()->binding_layout_changed(id);
        return result.map_err([](BindingError e) { return EnvironmentError::Binding(e); });
    }

  public:
    auto delete_binding(EnvironmentId id, const JsString &name) -> Result<bool, HeapError> {
        auto *record = rstd_try(declarative_environment(id));
        auto count = record->binding_count();
        bool removed = record->delete_binding(name);
        if (record->binding_count() != count)
            storage_.get()->binding_layout_changed(id);
        return Ok(removed);
    }
    auto live_environments() const -> usize {
        usize count;
        for (const auto &slot : storage_.get()->environments)
            if (slot.environment.is_some())
                ++count;
        return count;
    }

    auto own_property(ObjectId id, const PropertyKey &key) const
        -> Result<Option<Property>, HeapError> {
        const auto *object = rstd_try(storage_.get()->resolve(id));
        if (object->data.is_Proxy())
            return Err(HeapError::RequiresCall);
        if (object->data.is_ModuleNamespace() && key.is_string())
            return Err(HeapError::RequiresCall);
        if (auto numeric = rstd_try(typed_array_numeric_index(id, key)); numeric.is_some()) {
            auto index = rstd_try(typed_array_integer_index(id, *numeric));
            if (index.is_none())
                return Ok(None<Property>());
            auto value = rstd_try(read_typed_array_element(id, *index));
            if (value.is_none())
                return Ok(None<Property>());
            bool writable = !is_immutable(object->data.as_TypedArray().value.buffer);
            return Ok(Some(Property(DataProperty{key, *value, writable, true, writable})));
        }
        if (const auto *value = object->packed_element(key))
            return Ok(Some(Property(DataProperty{key, *value})));
        return Ok(ordinary_own_property(*object, key, object->properties().find(key)));
    }
    auto own_data_property(ObjectId id, const PropertyKey &key) const
        -> Result<Option<DataProperty>, HeapError> {
        auto property = rstd_try(own_property(id, key));
        if (property.is_none() || property->accessor)
            return Ok(None<DataProperty>());
        return Ok(Some(DataProperty{property->key, property->value, property->writable,
                                    property->enumerable, property->configurable}));
    }

  private:
    auto find_own_ordinary_data(ObjectId id, const Object &object, const JsString &name,
                                Option<OrdinaryDataSlot> &slot) const -> const Property * {
        if (!object.data.is_Ordinary()) {
            slot = None();
            return nullptr;
        }
        const auto &properties = object.properties();
        auto layout_version = properties.layout_version();
        if (slot.is_some() && slot->object_ == id && slot->layout_version_ == layout_version) {
            const auto &property = *slot->property_;
            if (property.key.is_string() && property.key.string() == name) {
                if (!property.accessor)
                    return &property;
                slot = None();
                return nullptr;
            }
        }
        auto index = properties.find(PropertyKey(name));
        if (index.is_none() || properties[*index].accessor) {
            slot = None();
            return nullptr;
        }
        slot = Some(OrdinaryDataSlot(id, &properties[*index], layout_version));
        return &properties[*index];
    }

  public:
    auto has_own_ordinary_data(ObjectId id, const JsString &name,
                               Option<OrdinaryDataSlot> &slot) const -> Result<bool, HeapError> {
        const auto *object = rstd_try(storage_->resolve(id));
        return Ok(find_own_ordinary_data(id, *object, name, slot) != nullptr);
    }
    auto own_ordinary_data_value(ObjectId id, const JsString &name,
                                 Option<OrdinaryDataSlot> &slot) const
        -> Result<Option<Value>, HeapError> {
        const auto *value = rstd_try(borrow_own_ordinary_data_value(id, name, slot));
        return Ok(value ? Some(Value(*value)) : None<Value>());
    }
    auto borrow_own_ordinary_data_value(ObjectId id, const JsString &name,
                                        Option<OrdinaryDataSlot> &slot,
                                        DataRead *read = nullptr) const
        -> Result<const Value *, HeapError> {
        const auto *object = rstd_try(storage_->resolve(id));
        const auto *property = find_own_ordinary_data(id, *object, name, slot);
        if (read)
            *read = property ? DataRead(*slot) : DataRead{};
        return Ok(property ? &property->value : nullptr);
    }
    auto write_own_ordinary_data_value(const OrdinaryDataSlot &slot, const Value &value)
        -> Result<Option<bool>, HeapError> {
        auto *object = rstd_try(storage_.get()->resolve(slot.object_));
        if (!object->data.is_Ordinary())
            return Ok(None<bool>());
        auto *property = data_property(object->properties(), slot);
        if (!property)
            return Ok(None<bool>());
        rstd_try(storage_->validate(value));
        if (!property->writable)
            return Ok(Some(false));
        property->value = value;
        return Ok(Some(true));
    }
    auto write_own_ordinary_data_value(ObjectId id, const PropertyKey &key, const Value &value)
        -> Result<bool, HeapError> {
        auto *object = rstd_try(storage_.get()->resolve(id));
        if (!object->data.is_Ordinary())
            return Ok(false);
        auto index = object->properties().find(key);
        if (index.is_none())
            return Ok(false);
        rstd_try(storage_->validate(value));
        return Ok(object->properties().write_data_value(*index, value));
    }

    class NamedPropertyLink {
        Rc<LiteralLayout> pair_;
        ObjectId base_{};
        PropertyKey key_;
        const Property *property_{};
        rstd::uint64_t steps_{};
        rstd::uint64_t path_version_{};
        friend class Heap;

      public:
        explicit NamedPropertyLink(const PropertyKey &key) : key_(key) {}
        inline auto key() const -> const PropertyKey & { return key_; }
    };

    // Zero means no write. A successful write consumes one lookup per visited object.
    auto try_set_ordinary_data_value(ObjectId id, const PropertyKey &key, const Value &value,
                                     rstd::uint64_t max_lookups)
        -> Result<rstd::uint64_t, HeapError> {
        return set_ordinary_value(id, key, value, max_lookups, nullptr);
    }
    auto try_set_ordinary_data_value(ObjectId id, NamedPropertyLink &link, const Value &value,
                                     rstd::uint64_t max_lookups)
        -> Result<rstd::uint64_t, HeapError> {
        return set_ordinary_value(id, link.key_, value, max_lookups, &link);
    }

  private:
    // The receiver has no own property. A cached miss covers the prototype path only.
    [[gnu::always_inline]] auto ordinary_append_lookups(Object *object, const PropertyKey &key,
                                                        rstd::uint64_t max_lookups,
                                                        NamedPropertyLink *link)
        -> Result<rstd::uint64_t, HeapError> {
        rstd::uint64_t lookups = 1;
        if (object->prototype.is_none())
            return Ok(lookups);
        const auto base = *object->prototype;
        if (link && !link->property_ && link->base_ == base &&
            link->path_version_ == storage_->property_path_version(base)) {
            if (link->steps_ > max_lookups - lookups)
                return Ok(rstd::uint64_t{});
            return Ok(lookups + link->steps_);
        }
        auto *current = object;
        while (lookups < max_lookups) {
            current = rstd_try(storage_.get()->resolve(*current->prototype));
            if (link)
                storage_->watch_property_path(base, *current);
            ++lookups;
            if (!current->data.is_Ordinary())
                return Ok(rstd::uint64_t{});
            auto &properties = current->properties();
            if (auto index = properties.find(key); index.is_some()) {
                if (!properties.borrow_writable_value(*index))
                    return Ok(rstd::uint64_t{});
                return Ok(lookups);
            }
            if (current->prototype.is_none()) {
                if (link) {
                    link->base_ = base;
                    link->property_ = nullptr;
                    link->steps_ = lookups - 1;
                    link->path_version_ = storage_->property_path_version(base);
                }
                return Ok(lookups);
            }
        }
        return Ok(rstd::uint64_t{});
    }
    auto set_ordinary_value(ObjectId id, const PropertyKey &key, const Value &value,
                            rstd::uint64_t max_lookups, NamedPropertyLink *link)
        -> Result<rstd::uint64_t, HeapError> {
        if (!max_lookups)
            return Ok(rstd::uint64_t{});
        auto *object = rstd_try(storage_.get()->resolve(id));
        if (!object->data.is_Ordinary())
            return Ok(rstd::uint64_t{});
        auto &storage = object->property_storage;
        const bool second = storage.is_Single() && link && !object->linked_paths &&
                            key.is_string() && storage.as_Single().key != key.string() &&
                            (!link->pair_ || link->pair_->name(usize()) == storage.as_Single().key);
        if (!second) {
            auto &properties = object->properties();
            if (auto index = properties.find(key); index.is_some()) {
                auto *destination = properties.borrow_writable_value(*index);
                if (!destination)
                    return Ok(rstd::uint64_t{});
                rstd_try(storage_.get()->validate(value));
                *destination = value;
                return Ok(rstd::uint64_t{1});
            }
        }
        if (!object->extensible)
            return Ok(rstd::uint64_t{});
        const auto lookups = rstd_try(ordinary_append_lookups(object, key, max_lookups, link));
        if (!lookups)
            return Ok(rstd::uint64_t{});
        rstd_try(storage_.get()->validate(value));
        if (second) {
            object->index_state = Object::IndexState::Unknown;
            storage.append_second(object->data, link->pair_, key.string(), value);
        } else if (key.is_string() && storage.is_Local() && storage.as_Local().table.pristine()) {
            storage_.get()->invalidate_property_paths(*object);
            object->index_state = Object::IndexState::Unknown;
            storage.replace_Single(JsString(key.string()), value, false);
        } else {
            append_ordinary_property(*object, key, value);
        }
        return Ok(lookups);
    }

    template <class... Args> void append_ordinary_property(Object &object, Args &&...args) {
        auto &properties = object.properties();
        storage_.get()->invalidate_property_paths(object, properties.preserved_on_append());
        object.index_state = Object::IndexState::Unknown;
        properties.append(rstd::forward<Args>(args)...);
    }

    auto ordinary_define(ObjectId id, const PropertyKey &key, const PropertyDescriptor &descriptor)
        -> Result<bool, HeapError> {
        auto *object = rstd_try(storage_.get()->resolve(id));
        if (descriptor.value.is_some())
            rstd_try(storage_.get()->validate(*descriptor.value));
        const Option<Value> *functions[] = {&descriptor.getter, &descriptor.setter};
        for (const auto *function : functions) {
            if (function->is_some()) {
                rstd_try(storage_.get()->validate(**function));
                if (!(**function).is_Undefined() && !rstd_try(is_callable(**function)))
                    return Ok(false);
            }
        }
        if (descriptor.is_data() && descriptor.is_accessor())
            return Ok(false);
        auto index = object->properties().find(key);
        auto current = ordinary_own_property(*object, key, index);
        if (!compatible_property_descriptor(object->extensible, descriptor, current))
            return Ok(false);
        // Preserve the stored representation of a fixed SameValue value, including NaN payloads.
        if (current.is_some() && !current->configurable && !current->accessor &&
            !current->writable && descriptor.value.is_some())
            return Ok(true);
        Property replacement(DataProperty{key, Value{}, false, false, false});
        if (current.is_none()) {
            if (!object->extensible)
                return Ok(false);
            replacement.accessor = descriptor.is_accessor();
        } else {
            replacement = *current;
            if ((descriptor.is_accessor() && !replacement.accessor) ||
                (descriptor.is_data() && replacement.accessor)) {
                replacement.accessor = descriptor.is_accessor();
                replacement.value = Value{};
                replacement.writable = false;
                replacement.getter = Value{};
                replacement.setter = Value{};
            }
        }
        if (descriptor.value.is_some())
            replacement.value = *descriptor.value;
        if (descriptor.writable.is_some())
            replacement.writable = *descriptor.writable;
        if (descriptor.getter.is_some())
            replacement.getter = *descriptor.getter;
        if (descriptor.setter.is_some())
            replacement.setter = *descriptor.setter;
        if (descriptor.enumerable.is_some())
            replacement.enumerable = *descriptor.enumerable;
        if (descriptor.configurable.is_some())
            replacement.configurable = *descriptor.configurable;
        if (index.is_none() && current.is_some())
            return Ok(true);
        auto mapping = argument_index(*object, key);
        if (mapping.is_some()) {
            const auto &argument = object->arguments[*mapping];
            if (descriptor.value.is_some())
                set_binding(argument.environment, argument.name, *descriptor.value, false).unwrap();
            if (replacement.accessor || !replacement.writable)
                (void)object->arguments.remove(*mapping);
        }
        if (index.is_none())
            append_ordinary_property(*object, rstd::move(replacement));
        else
            object->properties().replace(*index, rstd::move(replacement), [&] {
                storage_.get()->invalidate_property_paths(*object);
            });
        return Ok(true);
    }

    auto append_lookups(const Object &array) const -> rstd::uint64_t {
        if (!array.extensible)
            return 0;
        rstd::uint64_t count = 1;
        auto *current = &array;
        while (current->prototype.is_some()) {
            auto next = storage_->resolve(*current->prototype);
            if (next.is_err())
                return 0;
            current = next.unwrap();
            if (!current->has_no_indices())
                return 0;
            ++count;
        }
        return count;
    }

    void materialize_elements(Object &object) {
        auto &elements = object.data.as_Array().elements;
        auto &values = elements.as_Packed().values;
        // The table prefix maps index i to slot i + 1 only when length is the sole entry.
        const auto prefix = object.properties().has_single_slot() ? values.len() : usize();
        for (usize i{}; i < values.len(); ++i)
            append_ordinary_property(
                object, DataProperty{number::to_string(static_cast<double>(i.to_primitive())),
                                     rstd::move(values[i])});
        elements.replace_Table(prefix);
    }
    auto try_define_packed_element(Object &object, usize index,
                                   const PropertyDescriptor &descriptor)
        -> Result<bool, HeapError> {
        auto &values = object.data.as_Array().elements.as_Packed().values;
        const auto present = index < values.len();
        auto enabled = [present](const Option<bool> &attribute) {
            return attribute.is_some() ? *attribute : present;
        };
        if (index > values.len() || descriptor.is_accessor() || !enabled(descriptor.writable) ||
            !enabled(descriptor.enumerable) || !enabled(descriptor.configurable) ||
            (!present && !object.extensible))
            return Ok(false);
        if (descriptor.value.is_some())
            rstd_try(storage_->validate(*descriptor.value));
        if (present) {
            if (descriptor.value.is_some())
                values[index] = *descriptor.value;
        } else {
            values.push(descriptor.value.is_some() ? Value(*descriptor.value) : Value{});
            if (index.to_primitive() >= object.array_length().value.as_Number().value)
                object.set_array_length(values.len());
        }
        return Ok(true);
    }

  public:
    auto finish_array_length(ObjectId id, const PropertyDescriptor &descriptor, double first,
                             double second) -> Result<bool, HeapError> {
        auto *object = rstd_try(storage_.get()->resolve(id));
        if (!object->data.is_Array())
            rstd::panic("array length operation requires an array");
        auto new_length = number::to_uint32(first);
        if (static_cast<double>(new_length) != second)
            return Err(HeapError::InvalidArrayLength);
        auto normalized = descriptor.clone();
        normalized.value = Some(Value::Number(new_length));
        auto key = JsString::from_utf8("length"_str);
        auto old = rstd_try(own_data_property(id, key)).unwrap();
        if (new_length >= old.value.as_Number().value)
            return ordinary_define(id, key, normalized);
        if (!old.writable)
            return Ok(false);
        bool writable = normalized.writable.is_none() || *normalized.writable;
        if (!writable)
            normalized.writable = Some(true);
        if (!rstd_try(ordinary_define(id, key, normalized)))
            return Ok(false);
        auto &elements = object->data.as_Array().elements;
        if (elements.is_Packed()) {
            elements.as_Packed().values.truncate(usize(new_length));
            if (!writable)
                (void)rstd_try(ordinary_define(id, key, {.writable = Some(false)}));
            return Ok(true);
        }
        auto keys = rstd_try(own_keys(id));
        for (auto i = keys.len(); i > usize();) {
            --i;
            auto index = array_index(keys[i]);
            if (index.is_none() || *index < new_length)
                continue;
            if (!rstd_try(delete_property(id, keys[i]))) {
                normalized.value = Some(Value::Number(static_cast<double>(*index) + 1));
                if (!writable)
                    normalized.writable = Some(false);
                (void)rstd_try(ordinary_define(id, key, normalized));
                return Ok(false);
            }
        }
        if (!writable)
            (void)rstd_try(ordinary_define(id, key, {.writable = Some(false)}));
        return Ok(true);
    }
    auto define_property(ObjectId id, const PropertyKey &key, const PropertyDescriptor &descriptor)
        -> Result<PropertyDefinition, HeapError> {
        auto *object = rstd_try(storage_.get()->resolve(id));
        if (object->data.is_Proxy())
            return Err(HeapError::RequiresCall);
        if (object->data.is_ModuleNamespace() && key.is_string())
            return Err(HeapError::RequiresCall);
        if (auto numeric = rstd_try(typed_array_numeric_index(id, key)); numeric.is_some()) {
            if (is_immutable(object->data.as_TypedArray().value.buffer)) {
                auto value = rstd_try(read_typed_array_index(id, *numeric));
                return Ok(PropertyDefinition::Defined(
                    value.is_some() && !descriptor.is_accessor() &&
                    (!descriptor.configurable || !*descriptor.configurable) &&
                    (!descriptor.writable || !*descriptor.writable) &&
                    (!descriptor.enumerable || *descriptor.enumerable) &&
                    (!descriptor.value || same_value(*descriptor.value, *value))));
            }
            if (rstd_try(typed_array_integer_index(id, *numeric)).is_none() ||
                (descriptor.configurable.is_some() && !*descriptor.configurable) ||
                (descriptor.enumerable.is_some() && !*descriptor.enumerable) ||
                descriptor.is_accessor() ||
                (descriptor.writable.is_some() && !*descriptor.writable))
                return Ok(PropertyDefinition::Defined(false));
            if (descriptor.value.is_some())
                return Ok(PropertyDefinition::TypedArrayElement(id, *numeric, *descriptor.value));
            return Ok(PropertyDefinition::Defined(true));
        }
        if (!object->data.is_Array())
            return Ok(PropertyDefinition::Defined(rstd_try(ordinary_define(id, key, descriptor))));
        const auto &length = object->array_length();
        if (key == length.key && descriptor.value.is_some()) {
            rstd_try(storage_.get()->validate(*descriptor.value));
            if (!descriptor.value->is_Number())
                return Ok(PropertyDefinition::ArrayLength(id, descriptor.clone()));
            double value = descriptor.value->as_Number().value;
            return Ok(PropertyDefinition::Defined(
                rstd_try(finish_array_length(id, descriptor, value, value))));
        }
        auto index = array_index(key);
        if (index.is_none())
            return Ok(PropertyDefinition::Defined(rstd_try(ordinary_define(id, key, descriptor))));
        double old = length.value.as_Number().value;
        if (*index >= old && !length.writable)
            return Ok(PropertyDefinition::Defined(false));
        auto &elements = object->data.as_Array().elements;
        if (elements.is_Packed()) {
            if (rstd_try(try_define_packed_element(*object, usize(*index), descriptor)))
                return Ok(PropertyDefinition::Defined(true));
            materialize_elements(*object);
        }
        if (!rstd_try(ordinary_define(id, key, descriptor)))
            return Ok(PropertyDefinition::Defined(false));
        auto &dense = elements.as_Table().dense_prefix;
        if (usize(*index) == dense && object->properties().has_key_at(dense + usize(1), key))
            ++dense;
        if (*index >= old)
            object->set_array_length(usize(*index) + usize(1));
        return Ok(PropertyDefinition::Defined(true));
    }
    auto define_own_property(ObjectId id, const PropertyKey &key,
                             const PropertyDescriptor &descriptor) -> Result<bool, HeapError> {
        auto result = rstd_try(define_property(id, key, descriptor));
        if (result.is_ArrayLength())
            return Err(HeapError::RequiresConversion);
        if (result.is_TypedArrayElement())
            return Err(HeapError::RequiresConversion);
        return Ok(bool(result.as_Defined().success));
    }
    auto make_module_source(ObjectId prototype, JsString name) -> Result<Root, HeapError> {
        auto object = rstd_try(make_object(Some(prototype)));
        auto *entry = rstd_try(storage_.get()->resolve(object.value().as_Object().id));
        entry->data = ObjectData::ModuleSource(rstd::move(name));
        return Ok(rstd::move(object));
    }
    auto module_source_tag(const Value &value) const -> Value {
        if (value.is_Object()) {
            auto object = storage_.get()->resolve(value.as_Object().id);
            if (object && (*object)->data.is_ModuleSource())
                return Value::String((*object)->data.as_ModuleSource().name);
        }
        return Value{};
    }
    auto make_module_namespace(bool deferred = false) -> Result<Root, HeapError> {
        auto root = rstd_try(make_object());
        auto id = root.value().as_Object().id;
        (void)rstd_try(ordinary_define(id, JsSymbol::well_known(WellKnownSymbol::ToStringTag),
                                       {.value = Some(Value::String(JsString::from_utf8(
                                            deferred ? "Deferred Module"_str : "Module"_str))),
                                        .writable = Some(false),
                                        .enumerable = Some(false),
                                        .configurable = Some(false)}));
        auto *object = rstd_try(storage_.get()->resolve(id));
        object->data = ObjectData::ModuleNamespace(Vec<ModuleNamespaceExport>{}, false);
        object->extensible = false;
        object->immutable_prototype = true;
        return Ok(rstd::move(root));
    }
    auto set_module_namespace_exports(ObjectId id, Vec<ModuleNamespaceExport> exports)
        -> Result<rstd::empty, HeapError> {
        auto *object = rstd_try(storage_.get()->resolve(id));
        if (!object->data.is_ModuleNamespace() || object->data.as_ModuleNamespace().configured)
            return Err(HeapError::RequiresCall);
        for (const auto &entry : exports) {
            rstd_try(storage_.get()->resolve(entry.environment));
            if (entry.namespace_object.is_some()) {
                auto *target = rstd_try(storage_.get()->resolve(*entry.namespace_object));
                if (!target->data.is_ModuleNamespace())
                    return Err(HeapError::RequiresCall);
            }
        }
        for (usize i = usize(1); i < exports.len(); ++i)
            for (usize j = i; j > usize() && exports[j].name < exports[j - usize(1)].name; --j)
                rstd::swap(exports[j], exports[j - usize(1)]);
        object->data = ObjectData::ModuleNamespace(rstd::move(exports), true);
        return Ok(rstd::empty{});
    }
    auto copy_deferred_exports(ObjectId source, ObjectId target) -> Result<rstd::empty, HeapError> {
        const auto &data = rstd_try(storage_.get()->resolve(source))->data;
        if (!data.is_ModuleNamespace() || !data.as_ModuleNamespace().configured)
            return Err(HeapError::RequiresCall);
        Vec<ModuleNamespaceExport> exports;
        for (const auto &entry : data.as_ModuleNamespace().exports)
            if (!entry.name.equals_ascii("then"_str))
                exports.push(ModuleNamespaceExport(entry));
        return set_module_namespace_exports(target, rstd::move(exports));
    }
    auto is_module_namespace(ObjectId id) const -> Result<bool, HeapError> {
        return Ok(bool(rstd_try(storage_.get()->resolve(id))->data.is_ModuleNamespace()));
    }
    auto module_namespace_export(ObjectId id, const PropertyKey &key) const
        -> Result<Option<ModuleNamespaceExport>, HeapError> {
        const auto &data = rstd_try(storage_.get()->resolve(id))->data;
        if (!data.is_ModuleNamespace() || !key.is_string())
            return Ok(None<ModuleNamespaceExport>());
        const auto *entry = find_namespace_export(data, key.string());
        return Ok(entry ? Some(ModuleNamespaceExport(*entry)) : None<ModuleNamespaceExport>());
    }
    auto make_array(rstd::uint32_t length = 0, Option<ObjectId> prototype = None())
        -> Result<Root, HeapError> {
        auto id = rstd_try(allocate_initialized(
            Object::ArrayInitializer{rstd::move(prototype), length_key_, length, {}}));
        return Ok(Root(storage_, Value::Object(id)));
    }

  private:
    // Values may include the output slot. Publish only after copying the whole input.
    auto make_array_into(Value &slot, ObjectId prototype, slice<Value> elements)
        -> Result<rstd::empty, HeapError> {
        auto values = Vec<Value>::with_capacity(elements.len());
        values.extend_from_slice(elements);
        return make_array_into(slot, prototype, rstd::move(values));
    }
    auto make_array_into(Value &slot, ObjectId prototype, Vec<Value> &&values)
        -> Result<rstd::empty, HeapError> {
        rstd_assert(values.len() <= usize(0xffffffffu));
        for (const auto &value : values)
            rstd_try(storage_->validate(value));
        auto id = rstd_try(allocate_initialized(Object::ArrayInitializer{
            Some(prototype), length_key_, static_cast<rstd::uint32_t>(values.len().to_primitive()),
            rstd::move(values)}));
        slot.replace_Object(id);
        return Ok(rstd::empty{});
    }

  public:
    auto make_boolean(bool value, Option<ObjectId> prototype = None()) -> Result<Root, HeapError> {
        auto root = rstd_try(make_object(prototype));
        rstd_try(storage_.get()->resolve(root.value().as_Object().id))->data =
            ObjectData::Boolean(value);
        return Ok(rstd::move(root));
    }
    auto validate_iterator_record(const IteratorRecordData &record) const
        -> Result<rstd::empty, HeapError> {
        if (!record.iterator.is_Object())
            return Err(HeapError::InvalidIteratorSource);
        rstd_try(storage_.get()->validate(record.iterator));
        rstd_try(storage_.get()->validate(record.next_method));
        return Ok(rstd::empty{});
    }
    auto make_iterator_wrapper(IteratorRecordData record, ObjectId prototype)
        -> Result<Root, HeapError> {
        rstd_try(validate_iterator_record(record));
        auto root = rstd_try(make_object(Some(prototype)));
        rstd_try(storage_.get()->resolve(root.value().as_Object().id))->data =
            ObjectData::IteratorWrapper(rstd::move(record));
        return Ok(rstd::move(root));
    }
    auto wrapped_iterator(ObjectId id) const -> Result<IteratorRecordData, HeapError> {
        const auto &data = rstd_try(storage_.get()->resolve(id))->data;
        if (!data.is_IteratorWrapper())
            return Err(HeapError::NotIterator);
        return Ok(IteratorRecordData(data.as_IteratorWrapper().record));
    }
    auto validate_iterator_helper(const IteratorHelperSnapshot &state) const
        -> Result<rstd::empty, HeapError> {
        if (state.outer)
            rstd_try(validate_iterator_record(*state.outer));
        if (state.sources) {
            for (const auto &item : **state.sources) {
                rstd_try(storage_.get()->validate(item.iterable));
                rstd_try(storage_.get()->validate(item.method));
            }
        }
        for (const auto &column : state.columns) {
            rstd_try(validate_iterator_record(column.record));
            rstd_try(storage_.get()->validate(column.key));
            rstd_try(storage_.get()->validate(column.padding));
        }
        rstd_try(storage_.get()->validate(state.callback));
        for (const auto &entry : state.window)
            rstd_try(storage_.get()->validate(entry));
        if (state.inner.is_some())
            rstd_try(validate_iterator_record(*state.inner));
        return Ok(rstd::empty{});
    }
    auto make_iterator_helper(IteratorHelperSnapshot state, ObjectId prototype)
        -> Result<Root, HeapError> {
        rstd_try(validate_iterator_helper(state));
        auto root = rstd_try(make_object(Some(prototype)));
        state.started = false;
        rstd_try(storage_.get()->resolve(root.value().as_Object().id))->data =
            ObjectData::IteratorHelper(
                allocate_payload(IteratorHelperData{Some(rstd::move(state))}));
        return Ok(rstd::move(root));
    }
    auto resume_iterator_helper(ObjectId id, bool returning = false)
        -> Result<Option<IteratorHelperSnapshot>, HeapError> {
        auto &data = rstd_try(storage_.get()->resolve(id))->data;
        if (!data.is_IteratorHelper())
            return Err(HeapError::NotIterator);
        auto &helper = *data.as_IteratorHelper().value;
        if (helper.status == IteratorHelperStatus::Executing)
            return Err(HeapError::IteratorExecuting);
        if (helper.status == IteratorHelperStatus::Completed)
            return Ok(None<IteratorHelperSnapshot>());
        auto snapshot = helper.snapshot->clone();
        if (returning && helper.status == IteratorHelperStatus::SuspendedStart) {
            helper.status = IteratorHelperStatus::Completed;
            helper.snapshot = None();
        } else {
            helper.status = IteratorHelperStatus::Executing;
            snapshot.started = true;
        }
        return Ok(Some(rstd::move(snapshot)));
    }
    auto finish_iterator_helper(ObjectId id, Option<IteratorHelperSnapshot> snapshot = None())
        -> Result<rstd::empty, HeapError> {
        if (snapshot.is_some())
            rstd_try(validate_iterator_helper(*snapshot));
        auto &data = rstd_try(storage_.get()->resolve(id))->data;
        if (!data.is_IteratorHelper())
            return Err(HeapError::NotIterator);
        auto &helper = *data.as_IteratorHelper().value;
        if (helper.status != IteratorHelperStatus::Executing)
            return Err(HeapError::IteratorNotExecuting);
        helper.status =
            snapshot.is_some() ? IteratorHelperStatus::Suspended : IteratorHelperStatus::Completed;
        helper.snapshot = rstd::move(snapshot);
        return Ok(rstd::empty{});
    }
    auto make_promise(ObjectId prototype) -> Result<Root, HeapError> {
        auto root = rstd_try(make_object(Some(prototype)));
        rstd_try(storage_.get()->resolve(root.value().as_Object().id))->data =
            ObjectData::Promise(PromiseData{});
        return Ok(rstd::move(root));
    }
    auto is_promise(Value value) const -> Result<bool, HeapError> {
        if (!value.is_Object())
            return Ok(false);
        return Ok(rstd_try(storage_.get()->resolve(value.as_Object().id))->data.is_Promise());
    }
    auto promise_snapshot(ObjectId id) const -> Result<PromiseSnapshot, HeapError> {
        const auto &data = rstd_try(storage_.get()->resolve(id))->data;
        if (!data.is_Promise())
            return Err(HeapError::NotPromise);
        const auto &promise = data.as_Promise().value;
        return Ok(PromiseSnapshot{promise.state, promise.result, promise.handled});
    }
    auto validate_promise_reaction(const PromiseReaction &reaction) const
        -> Result<rstd::empty, HeapError> {
        Option<HeapError> failure;
        auto validate = [&](Value value) {
            auto result = storage_.get()->validate(value);
            if (result.is_err())
                failure = Some(result.unwrap_err());
        };
        reaction.trace(validate);
        if (failure.is_some())
            return Err(*failure);
        return Ok(rstd::empty{});
    }
    auto settle_promise(ObjectId id, Value value, bool reject)
        -> Result<Vec<PromiseReaction>, HeapError> {
        rstd_try(storage_.get()->validate(value));
        auto &data = rstd_try(storage_.get()->resolve(id))->data;
        if (!data.is_Promise())
            return Err(HeapError::NotPromise);
        auto &promise = data.as_Promise().value;
        if (promise.state != PromiseState::Pending)
            return Err(HeapError::PromiseSettled);
        auto reactions = rstd::move(reject ? promise.reject : promise.fulfill);
        promise.fulfill = Vec<PromiseReaction>{};
        promise.reject = Vec<PromiseReaction>{};
        promise.result = rstd::move(value);
        promise.state = reject ? PromiseState::Rejected : PromiseState::Fulfilled;
        return Ok(rstd::move(reactions));
    }
    auto add_promise_reactions(ObjectId id, PromiseReaction fulfill, PromiseReaction reject)
        -> Result<Option<PromiseJob>, HeapError> {
        rstd_try(validate_promise_reaction(fulfill));
        rstd_try(validate_promise_reaction(reject));
        auto &data = rstd_try(storage_.get()->resolve(id))->data;
        if (!data.is_Promise())
            return Err(HeapError::NotPromise);
        auto &promise = data.as_Promise().value;
        promise.handled = true;
        if (promise.state == PromiseState::Pending) {
            promise.fulfill.push(rstd::move(fulfill));
            promise.reject.push(rstd::move(reject));
            return Ok(None<PromiseJob>());
        }
        return Ok(Some(PromiseJob::Reaction(
            rstd::move(promise.state == PromiseState::Fulfilled ? fulfill : reject),
            promise.result)));
    }

  private:
    template <class State>
    auto validate_execution_edges(const State &state) const -> Result<rstd::empty, HeapError> {
        Option<HeapError> failure;
        auto value = [&](const Value &value) {
            auto result = storage_.get()->validate(value);
            if (result.is_err())
                failure = Some(result.unwrap_err());
        };
        auto environment = [&](EnvironmentId environment) {
            auto result = storage_.get()->environment_index(environment);
            if (result.is_err())
                failure = Some(result.unwrap_err());
        };
        state.trace(value, environment);
        if (failure.is_some())
            return Err(*failure);
        return Ok(rstd::empty{});
    }

  public:
    auto validate_execution(const InterpreterExecution &state) const
        -> Result<rstd::empty, HeapError> {
        if (!state.returns_completion() || state.completed() || state.failed())
            return Err(HeapError::InvalidExecutionState);
        return validate_execution_edges(state);
    }
    auto make_async_execution(PromiseCapability capability) -> Result<Root, HeapError> {
        rstd_try(storage_.get()->validate(capability.promise));
        rstd_try(storage_.get()->validate(capability.resolve));
        rstd_try(storage_.get()->validate(capability.reject));
        auto root = rstd_try(make_object());
        rstd_try(storage_.get()->resolve(root.value().as_Object().id))->data =
            ObjectData::AsyncExecution(
                allocate_payload(AsyncExecutionData{rstd::move(capability), None()}));
        return Ok(rstd::move(root));
    }
    auto async_capability(ObjectId id) const -> Result<PromiseCapability, HeapError> {
        const auto &data = rstd_try(storage_.get()->resolve(id))->data;
        if (!data.is_AsyncExecution())
            return Err(HeapError::NotAsyncExecution);
        return Ok(PromiseCapability((*data.as_AsyncExecution().value).capability));
    }
    auto resume_async(ObjectId id) -> Result<Option<InterpreterExecution>, HeapError> {
        auto &data = rstd_try(storage_.get()->resolve(id))->data;
        if (!data.is_AsyncExecution())
            return Err(HeapError::NotAsyncExecution);
        auto &state = *data.as_AsyncExecution().value;
        if (state.executing)
            return Err(HeapError::InvalidAsyncState);
        if (state.execution.is_none())
            return Ok(None<InterpreterExecution>());
        state.executing = true;
        return Ok(state.execution.take());
    }
    auto finish_async(ObjectId id, Option<InterpreterExecution> execution = None())
        -> Result<rstd::empty, HeapError> {
        if (execution.is_some()) {
            rstd_try(validate_execution(*execution));
            if (!execution->suspended() || execution->suspension().kind != SuspensionKind::Await)
                return Err(HeapError::InvalidAsyncState);
        }
        auto &data = rstd_try(storage_.get()->resolve(id))->data;
        if (!data.is_AsyncExecution())
            return Err(HeapError::NotAsyncExecution);
        auto &state = *data.as_AsyncExecution().value;
        if (!state.executing)
            return Err(HeapError::InvalidAsyncState);
        state.execution = rstd::move(execution);
        state.executing = false;
        return Ok(rstd::empty{});
    }
    auto make_async_from_sync(IteratorRecordData record, ObjectId prototype)
        -> Result<Root, HeapError> {
        rstd_try(validate_iterator_record(record));
        auto root = rstd_try(make_object(Some(prototype)));
        rstd_try(storage_.get()->resolve(root.value().as_Object().id))->data =
            ObjectData::AsyncFromSyncIterator(rstd::move(record));
        return Ok(rstd::move(root));
    }
    auto async_from_sync_record(ObjectId id) const -> Result<IteratorRecordData, HeapError> {
        const auto &data = rstd_try(storage_.get()->resolve(id))->data;
        if (!data.is_AsyncFromSyncIterator())
            return Err(HeapError::NotIterator);
        return Ok(IteratorRecordData(data.as_AsyncFromSyncIterator().record));
    }
    auto make_async_generator(InterpreterExecution execution, ObjectId prototype)
        -> Result<Root, HeapError> {
        rstd_try(validate_execution(execution));
        if (execution.suspended())
            return Err(HeapError::InvalidAsyncState);
        auto root = rstd_try(make_object(Some(prototype)));
        rstd_try(storage_.get()->resolve(root.value().as_Object().id))->data =
            ObjectData::AsyncGenerator(
                allocate_payload(AsyncGeneratorData{Some(rstd::move(execution)), {}}));
        return Ok(rstd::move(root));
    }
    auto async_generator_status(ObjectId id) const -> Result<AsyncGeneratorStatus, HeapError> {
        const auto &data = rstd_try(storage_.get()->resolve(id))->data;
        if (!data.is_AsyncGenerator())
            return Err(HeapError::NotAsyncGenerator);
        return Ok((*data.as_AsyncGenerator().value).status);
    }
    auto enqueue_async_generator(ObjectId id, Completion completion, PromiseCapability capability)
        -> Result<rstd::empty, HeapError> {
        if (completion.value().is_none() || (completion.kind() != CompletionKind::Normal &&
                                             completion.kind() != CompletionKind::Return &&
                                             completion.kind() != CompletionKind::Throw))
            return Err(HeapError::InvalidAsyncState);
        rstd_try(storage_.get()->validate(*completion.value()));
        rstd_try(storage_.get()->validate(capability.promise));
        rstd_try(storage_.get()->validate(capability.resolve));
        rstd_try(storage_.get()->validate(capability.reject));
        auto &data = rstd_try(storage_.get()->resolve(id))->data;
        if (!data.is_AsyncGenerator())
            return Err(HeapError::NotAsyncGenerator);
        (*data.as_AsyncGenerator().value)
            .queue.push(AsyncGeneratorRequest{rstd::move(completion), rstd::move(capability)});
        return Ok(rstd::empty{});
    }
    auto async_generator_front(ObjectId id) const -> Result<Option<Completion>, HeapError> {
        const auto &data = rstd_try(storage_.get()->resolve(id))->data;
        if (!data.is_AsyncGenerator())
            return Err(HeapError::NotAsyncGenerator);
        const auto &queue = (*data.as_AsyncGenerator().value).queue;
        if (queue.is_empty())
            return Ok(None<Completion>());
        const auto &completion = queue[usize()].completion;
        return Ok(Some(completion.kind() == CompletionKind::Normal
                           ? Completion::normal(*completion.value())
                       : completion.kind() == CompletionKind::Return
                           ? Completion::return_(*completion.value())
                           : Completion::throw_(*completion.value())));
    }
    auto pop_async_generator(ObjectId id) -> Result<PromiseCapability, HeapError> {
        auto &data = rstd_try(storage_.get()->resolve(id))->data;
        if (!data.is_AsyncGenerator())
            return Err(HeapError::NotAsyncGenerator);
        auto &state = *data.as_AsyncGenerator().value;
        if (state.queue.is_empty() || (state.status != AsyncGeneratorStatus::Executing &&
                                       state.status != AsyncGeneratorStatus::Draining))
            return Err(HeapError::InvalidAsyncState);
        return Ok(rstd::move(state.queue.remove(usize()).capability));
    }
    auto take_async_generator(ObjectId id) -> Result<InterpreterExecution, HeapError> {
        auto &data = rstd_try(storage_.get()->resolve(id))->data;
        if (!data.is_AsyncGenerator())
            return Err(HeapError::NotAsyncGenerator);
        auto &state = *data.as_AsyncGenerator().value;
        if (state.execution.is_none() || state.queue.is_empty() ||
            state.status == AsyncGeneratorStatus::Draining ||
            state.status == AsyncGeneratorStatus::Completed)
            return Err(HeapError::InvalidAsyncState);
        state.status = AsyncGeneratorStatus::Executing;
        return Ok(state.execution.take().unwrap());
    }
    auto park_async_generator(ObjectId id, InterpreterExecution execution,
                              AsyncGeneratorStatus status) -> Result<rstd::empty, HeapError> {
        rstd_try(validate_execution(execution));
        if (!execution.suspended() ||
            (status == AsyncGeneratorStatus::SuspendedYield
                 ? execution.suspension().kind != SuspensionKind::Yield
                 : status != AsyncGeneratorStatus::Executing ||
                       execution.suspension().kind != SuspensionKind::Await))
            return Err(HeapError::InvalidAsyncState);
        auto &data = rstd_try(storage_.get()->resolve(id))->data;
        if (!data.is_AsyncGenerator())
            return Err(HeapError::NotAsyncGenerator);
        auto &state = *data.as_AsyncGenerator().value;
        if (state.status != AsyncGeneratorStatus::Executing || state.execution.is_some())
            return Err(HeapError::InvalidAsyncState);
        state.execution = Some(rstd::move(execution));
        state.status = status;
        return Ok(rstd::empty{});
    }
    auto drain_async_generator(ObjectId id) -> Result<rstd::empty, HeapError> {
        auto &data = rstd_try(storage_.get()->resolve(id))->data;
        if (!data.is_AsyncGenerator())
            return Err(HeapError::NotAsyncGenerator);
        auto &state = *data.as_AsyncGenerator().value;
        state.execution = None();
        state.status = AsyncGeneratorStatus::Draining;
        return Ok(rstd::empty{});
    }
    auto complete_async_generator(ObjectId id, bool abort = false)
        -> Result<rstd::empty, HeapError> {
        auto &data = rstd_try(storage_.get()->resolve(id))->data;
        if (!data.is_AsyncGenerator())
            return Err(HeapError::NotAsyncGenerator);
        auto &state = *data.as_AsyncGenerator().value;
        if (!abort && !state.queue.is_empty())
            return Err(HeapError::InvalidAsyncState);
        state.execution = None();
        state.queue.clear();
        state.status = AsyncGeneratorStatus::Completed;
        return Ok(rstd::empty{});
    }
    enum class IteratorField { Other, Value, Done };
    auto iterator_field(const PropertyKey &key) const -> IteratorField {
        if (key.is_string()) {
            if (key.string() == iterator_value_)
                return IteratorField::Value;
            if (key.string() == iterator_done_)
                return IteratorField::Done;
        }
        return IteratorField::Other;
    }
    auto make_iterator_result(ObjectId prototype, Value value, bool done)
        -> Result<Value, HeapError> {
        rstd_try(storage_->validate(value));
        auto id = rstd_try(allocate_initialized(Object::IteratorResultInitializer{
            Some(prototype), iterator_value_, iterator_done_, value, done}));
        return Ok(Value::Object(id));
    }

  private:
    friend class Runtime;
    auto allocate_generator(GeneratorBody &body, ObjectId prototype)
        -> Result<ObjectId, HeapError> {
        return allocate_initialized(
            Object::GeneratorInitializer{Some(prototype), body, body.payload_bytes()});
    }
    auto install_generator(GeneratorBody body, ObjectId prototype) -> Result<Root, HeapError> {
        auto id = rstd_try(allocate_generator(body, prototype));
        return Ok(Root(storage_, Value::Object(id)));
    }
    auto start_bytecode_generator(const Rc<GeneratorEntry> &entry, ObjectId prototype,
                                  slice<Value> arguments) -> Result<Value, HeapError> {
        // A single captured argument fits in the object slot without a separate frame.
        auto body =
            GeneratorBody::Start(entry, arguments.is_empty() ? Value{} : arguments[usize()]);
        rstd_try(validate_execution_edges(body));
        auto id = rstd_try(allocate_generator(body, prototype));
        return Ok(Value::Object(id));
    }
    auto make_bytecode_generator(Rc<bytecode::Code> code, ExecutionContext context,
                                 ObjectId prototype, slice<Value> arguments)
        -> Result<Root, HeapError> {
        auto frame = Box<bytecode::Execution>::make(rstd::move(code), rstd::move(context));
        (*frame).bind_parameters(arguments);
        rstd_try(validate_execution_edges(*frame));
        storage_.get()->account_allocation(usize(sizeof(bytecode::Execution)));
        return install_generator(GeneratorBody::Bytecode(rstd::move(frame)), prototype);
    }
    void promote_generator(ObjectId id, GeneratorBody &body) {
        if (body.is_Interpreter())
            return;
        auto state = InterpreterExecution(rstd::move(*body.as_Bytecode().state));
        body = GeneratorBody::Interpreter(allocate_payload(rstd::move(state)));
        auto &generator = storage_.get()->resolve(id).unwrap()->data.as_Generator().value;
        rstd_assert(generator.status == GeneratorStatus::Executing);
        generator.payload_bytes = body.payload_bytes();
    }
    // The active receiver keeps its nonmoving object slot live until completion or yield.
    auto enter_generator(ObjectId id, bool abrupt) -> Result<GeneratorData *, HeapError> {
        auto &data = rstd_try(storage_.get()->resolve(id))->data;
        if (!data.is_Generator())
            return Err(HeapError::NotGenerator);
        auto &generator = data.as_Generator().value;
        if (generator.status == GeneratorStatus::Executing)
            return Err(HeapError::GeneratorExecuting);
        if (abrupt && generator.status == GeneratorStatus::SuspendedStart)
            generator.complete();
        if (generator.status == GeneratorStatus::Completed)
            return Ok(static_cast<GeneratorData *>(nullptr));
        generator.status = GeneratorStatus::Executing;
        auto &body = generator.execution;
        if (body->is_Start()) {
            const auto &start = body->as_Start();
            auto frame =
                Box<bytecode::Execution>::make(start.entry->code, start.entry->context.duplicate());
            (*frame).bind_parameters(slice<Value>::from_raw_parts(&start.argument, usize(1)));
            storage_.get()->account_allocation(usize(sizeof(bytecode::Execution)));
            *body = GeneratorBody::Bytecode(rstd::move(frame));
            generator.payload_bytes = body->payload_bytes();
        }
        return Ok(&generator);
    }
    auto checked_yield(const GeneratorBody &state) -> Result<ExecutionSuspension, HeapError> {
        if (state.is_Interpreter())
            rstd_try(validate_execution(*state.as_Interpreter().state));
        else
            rstd_try(validate_execution_edges(*state.as_Bytecode().state));
        if (!state.suspended())
            return Err(HeapError::InvalidGeneratorState);
        auto suspension = state.suspension();
        if (suspension.kind != SuspensionKind::Yield)
            return Err(HeapError::InvalidGeneratorState);
        return Ok(rstd::move(suspension));
    }
    auto suspend_generator(GeneratorData &generator) -> ExecutionSuspension {
        auto yielded = checked_yield(generator.running()).unwrap();
        generator.status = GeneratorStatus::SuspendedYield;
        return yielded;
    }
    auto park_generator_body(ObjectId id, Option<GeneratorBody> &&state = None())
        -> Result<rstd::empty, HeapError> {
        if (state.is_some())
            (void)rstd_try(checked_yield(*state));
        auto &data = rstd_try(storage_.get()->resolve(id))->data;
        if (!data.is_Generator())
            return Err(HeapError::NotGenerator);
        auto &generator = data.as_Generator().value;
        if (generator.status != GeneratorStatus::Executing || generator.execution.is_some())
            return Err(HeapError::GeneratorNotExecuting);
        generator.status =
            state.is_some() ? GeneratorStatus::SuspendedYield : GeneratorStatus::Completed;
        generator.payload_bytes = state.is_some() ? state->payload_bytes() : usize();
        generator.execution = rstd::move(state);
        return Ok(rstd::empty{});
    }

  public:
    auto make_generator(InterpreterExecution state, ObjectId prototype) -> Result<Root, HeapError> {
        rstd_try(validate_execution(state));
        if (state.suspended())
            return Err(HeapError::InvalidGeneratorState);
        return install_generator(GeneratorBody::Interpreter(allocate_payload(rstd::move(state))),
                                 prototype);
    }
    auto take_generator(ObjectId id, bool abrupt)
        -> Result<Option<Box<InterpreterExecution>>, HeapError> {
        auto *generator = rstd_try(enter_generator(id, abrupt));
        if (!generator)
            return Ok(None<Box<InterpreterExecution>>());
        auto body = generator->execution.take();
        promote_generator(id, *body);
        return Ok(Some(rstd::move(body->as_Interpreter().state)));
    }
    auto park_generator(ObjectId id, Option<Box<InterpreterExecution>> state = None())
        -> Result<rstd::empty, HeapError> {
        if (state.is_none())
            return park_generator_body(id);
        return park_generator_body(id, Some(GeneratorBody::Interpreter(rstd::move(*state))));
    }
    auto resume_generator(ObjectId id, bool abrupt)
        -> Result<Option<InterpreterExecution>, HeapError> {
        auto state = rstd_try(take_generator(id, abrupt));
        if (state.is_none())
            return Ok(None<InterpreterExecution>());
        return Ok(Some(rstd::move(**state)));
    }
    auto finish_generator(ObjectId id, Option<InterpreterExecution> state = None())
        -> Result<rstd::empty, HeapError> {
        if (state.is_none())
            return park_generator(id);
        return park_generator(id, Some(allocate_payload(rstd::move(*state))));
    }
    auto make_finalization_registry(Value callback, RealmId realm,
                                    Option<ObjectId> prototype = None())
        -> Result<Root, HeapError> {
        if (realm.heap != storage_.get()->id)
            return Err(HeapError::ForeignRealm);
        rstd_try(storage_.get()->validate(callback));
        if (!rstd_try(is_callable(callback)))
            return Err(HeapError::NotCallable);
        auto object = rstd_try(make_object(prototype));
        rstd_try(storage_.get()->resolve(object.value().as_Object().id))->data =
            ObjectData::FinalizationRegistry(FinalizationData(rstd::move(callback), realm));
        storage_.get()->has_weak_objects = true;
        return Ok(rstd::move(object));
    }
    auto is_finalization_registry(Value value) const -> Result<bool, HeapError> {
        if (!value.is_Object())
            return Ok(false);
        return Ok(rstd_try(storage_.get()->resolve(value.as_Object().id))
                      ->data.is_FinalizationRegistry());
    }
    auto finalization_register(ObjectId id, Value target, Value held, Value token = Value{})
        -> Result<rstd::empty, HeapError> {
        auto &data = rstd_try(storage_.get()->resolve(id))->data;
        if (!data.is_FinalizationRegistry())
            return Err(HeapError::NotFinalizationRegistry);
        rstd_try(storage_.get()->validate(target));
        rstd_try(storage_.get()->validate(held));
        rstd_try(storage_.get()->validate(token));
        if (!can_be_held_weakly(target) || (!token.is_Undefined() && !can_be_held_weakly(token)))
            return Err(HeapError::InvalidWeakKey);
        if (same_value(target, held))
            return Err(HeapError::HeldValueIsTarget);
        data.as_FinalizationRegistry().value.add(rstd::move(target), rstd::move(held),
                                                 rstd::move(token));
        return Ok(rstd::empty{});
    }
    auto finalization_unregister(ObjectId id, Value token) -> Result<bool, HeapError> {
        auto &data = rstd_try(storage_.get()->resolve(id))->data;
        if (!data.is_FinalizationRegistry())
            return Err(HeapError::NotFinalizationRegistry);
        rstd_try(storage_.get()->validate(token));
        if (!can_be_held_weakly(token))
            return Err(HeapError::InvalidWeakKey);
        return Ok(data.as_FinalizationRegistry().value.remove(token));
    }
    auto has_finalization_jobs() const -> bool {
        if (!storage_->has_weak_objects)
            return false;
        const auto &objects = storage_->objects;
        for (usize i{}; i < objects.len(); ++i) {
            const auto &slot = objects[i];
            if (slot.object.is_some() && slot.object->data.is_FinalizationRegistry() &&
                slot.object->data.as_FinalizationRegistry().value.pending())
                return true;
        }
        return false;
    }
    auto begin_finalization_job() -> Option<Root> {
        if (!storage_->has_weak_objects)
            return None();
        for (usize i; i < storage_.get()->objects.len(); ++i) {
            auto &slot = storage_.get()->objects[i];
            if (slot.object.is_some() && slot.object->data.is_FinalizationRegistry() &&
                slot.object->data.as_FinalizationRegistry().value.begin())
                return Some(
                    root(Value::Object(ObjectId{storage_.get()->id, i, slot.generation})).unwrap());
        }
        return None();
    }
    auto finalization_realm(ObjectId id) const -> Result<RealmId, HeapError> {
        auto &data = rstd_try(storage_.get()->resolve(id))->data;
        if (!data.is_FinalizationRegistry())
            return Err(HeapError::NotFinalizationRegistry);
        return Ok(data.as_FinalizationRegistry().value.realm_id());
    }
    auto finalization_callback(ObjectId id) const -> Result<Value, HeapError> {
        auto &data = rstd_try(storage_.get()->resolve(id))->data;
        if (!data.is_FinalizationRegistry())
            return Err(HeapError::NotFinalizationRegistry);
        return Ok(data.as_FinalizationRegistry().value.callback());
    }
    auto take_finalization_cell(ObjectId id) -> Result<Option<Value>, HeapError> {
        auto &data = rstd_try(storage_.get()->resolve(id))->data;
        if (!data.is_FinalizationRegistry())
            return Err(HeapError::NotFinalizationRegistry);
        if (!data.as_FinalizationRegistry().value.processing())
            return Err(HeapError::InvalidFinalizationState);
        return Ok(data.as_FinalizationRegistry().value.take());
    }
    auto finish_finalization_job(ObjectId id) -> Result<rstd::empty, HeapError> {
        auto &data = rstd_try(storage_.get()->resolve(id))->data;
        if (!data.is_FinalizationRegistry())
            return Err(HeapError::NotFinalizationRegistry);
        if (!data.as_FinalizationRegistry().value.processing())
            return Err(HeapError::InvalidFinalizationState);
        data.as_FinalizationRegistry().value.finish();
        return Ok(rstd::empty{});
    }
    auto make_weak_ref(Value target, Option<ObjectId> prototype = None())
        -> Result<Root, HeapError> {
        rstd_try(storage_.get()->validate(target));
        if (!can_be_held_weakly(target))
            return Err(HeapError::InvalidWeakKey);
        auto object = rstd_try(make_object(prototype));
        rstd_try(storage_.get()->resolve(object.value().as_Object().id))->data =
            ObjectData::WeakRef(Some(collection::WeakTarget(target)));
        storage_.get()->has_weak_objects = true;
        return Ok(rstd::move(object));
    }
    auto weak_ref_target(ObjectId id) const -> Result<Option<Value>, HeapError> {
        auto &data = rstd_try(storage_.get()->resolve(id))->data;
        if (!data.is_WeakRef())
            return Err(HeapError::NotWeakRef);
        const auto &target = data.as_WeakRef().target;
        return Ok(target.is_some() ? target->value() : None<Value>());
    }
    auto make_weak_map(Option<ObjectId> prototype = None()) -> Result<Root, HeapError> {
        auto object = rstd_try(make_object(prototype));
        rstd_try(storage_.get()->resolve(object.value().as_Object().id))->data =
            ObjectData::WeakMap(collection::WeakTable{});
        storage_.get()->has_weak_objects = true;
        return Ok(rstd::move(object));
    }
    auto is_weak_map(Value value) const -> Result<bool, HeapError> {
        if (!value.is_Object())
            return Ok(false);
        return Ok(rstd_try(storage_.get()->resolve(value.as_Object().id))->data.is_WeakMap());
    }
    auto weak_map_get(ObjectId id, Value key) const -> Result<Option<Value>, HeapError> {
        auto &data = rstd_try(storage_.get()->resolve(id))->data;
        if (!data.is_WeakMap())
            return Err(HeapError::NotWeakMap);
        rstd_try(storage_.get()->validate(key));
        if (!can_be_held_weakly(key))
            return Ok(None<Value>());
        return Ok(data.as_WeakMap().value.get(key));
    }
    auto weak_map_delete(ObjectId id, Value key) -> Result<bool, HeapError> {
        auto &data = rstd_try(storage_.get()->resolve(id))->data;
        if (!data.is_WeakMap())
            return Err(HeapError::NotWeakMap);
        rstd_try(storage_.get()->validate(key));
        return Ok(can_be_held_weakly(key) && data.as_WeakMap().value.remove(key));
    }
    auto weak_map_set(ObjectId id, Value key, Value value) -> Result<rstd::empty, HeapError> {
        auto &data = rstd_try(storage_.get()->resolve(id))->data;
        if (!data.is_WeakMap())
            return Err(HeapError::NotWeakMap);
        rstd_try(storage_.get()->validate(key));
        rstd_try(storage_.get()->validate(value));
        if (!can_be_held_weakly(key))
            return Err(HeapError::InvalidWeakKey);
        data.as_WeakMap().value.set(key, rstd::move(value));
        return Ok(rstd::empty{});
    }
    auto make_weak_set(Option<ObjectId> prototype = None()) -> Result<Root, HeapError> {
        auto object = rstd_try(make_object(prototype));
        rstd_try(storage_.get()->resolve(object.value().as_Object().id))->data =
            ObjectData::WeakSet(collection::WeakTable{});
        storage_.get()->has_weak_objects = true;
        return Ok(rstd::move(object));
    }
    auto is_weak_set(Value value) const -> Result<bool, HeapError> {
        if (!value.is_Object())
            return Ok(false);
        return Ok(rstd_try(storage_.get()->resolve(value.as_Object().id))->data.is_WeakSet());
    }
    auto weak_set_has(ObjectId id, Value key) const -> Result<bool, HeapError> {
        auto &data = rstd_try(storage_.get()->resolve(id))->data;
        if (!data.is_WeakSet())
            return Err(HeapError::NotWeakSet);
        rstd_try(storage_.get()->validate(key));
        if (!can_be_held_weakly(key))
            return Ok(false);
        return Ok(data.as_WeakSet().value.get(key).is_some());
    }
    auto weak_set_delete(ObjectId id, Value key) -> Result<bool, HeapError> {
        auto &data = rstd_try(storage_.get()->resolve(id))->data;
        if (!data.is_WeakSet())
            return Err(HeapError::NotWeakSet);
        rstd_try(storage_.get()->validate(key));
        return Ok(can_be_held_weakly(key) && data.as_WeakSet().value.remove(key));
    }
    auto weak_set_add(ObjectId id, Value key) -> Result<rstd::empty, HeapError> {
        auto &data = rstd_try(storage_.get()->resolve(id))->data;
        if (!data.is_WeakSet())
            return Err(HeapError::NotWeakSet);
        rstd_try(storage_.get()->validate(key));

        if (!can_be_held_weakly(key))
            return Err(HeapError::InvalidWeakKey);
        data.as_WeakSet().value.set(key, Value{});
        return Ok(rstd::empty{});
    }
    auto make_set(Option<ObjectId> prototype = None()) -> Result<Root, HeapError> {
        auto object = rstd_try(make_object(prototype));
        rstd_try(storage_.get()->resolve(object.value().as_Object().id))->data =
            ObjectData::Set(collection::SetData{});
        return Ok(rstd::move(object));
    }
    auto make_set_copy(ObjectId source, ObjectId prototype) -> Result<Root, HeapError> {
        auto retained = rstd_try(root(Value::Object(source)));
        if (!rstd_try(is_set(retained.value())))
            return Err(HeapError::NotSet);
        auto result = rstd_try(make_set(Some(prototype)));
        usize position;
        for (;;) {
            auto value = rstd_try(set_next(source, position));
            if (value.is_none())
                break;
            rstd_try(set_add(result.value().as_Object().id, *value));
        }
        return Ok(rstd::move(result));
    }
    auto is_set(Value value) const -> Result<bool, HeapError> {
        if (!value.is_Object())
            return Ok(false);
        return Ok(rstd_try(storage_.get()->resolve(value.as_Object().id))->data.is_Set());
    }
    auto set_size(ObjectId id) const -> Result<usize, HeapError> {
        auto &data = rstd_try(storage_.get()->resolve(id))->data;
        if (!data.is_Set())
            return Err(HeapError::NotSet);
        return Ok(data.as_Set().value.size());
    }
    auto set_has(ObjectId id, Value key) const -> Result<bool, HeapError> {
        rstd_try(storage_.get()->validate(key));
        auto &data = rstd_try(storage_.get()->resolve(id))->data;
        if (!data.is_Set())
            return Err(HeapError::NotSet);
        return Ok(data.as_Set().value.has(key));
    }
    auto set_add(ObjectId id, Value key) -> Result<rstd::empty, HeapError> {
        rstd_try(storage_.get()->validate(key));
        auto &data = rstd_try(storage_.get()->resolve(id))->data;
        if (!data.is_Set())
            return Err(HeapError::NotSet);
        data.as_Set().value.add(rstd::move(key));
        return Ok(rstd::empty{});
    }
    auto set_delete(ObjectId id, Value key) -> Result<bool, HeapError> {
        rstd_try(storage_.get()->validate(key));
        auto &data = rstd_try(storage_.get()->resolve(id))->data;
        if (!data.is_Set())
            return Err(HeapError::NotSet);
        return Ok(data.as_Set().value.remove(key));
    }
    auto set_clear(ObjectId id) -> Result<rstd::empty, HeapError> {
        auto &data = rstd_try(storage_.get()->resolve(id))->data;
        if (!data.is_Set())
            return Err(HeapError::NotSet);
        data.as_Set().value.clear();
        return Ok(rstd::empty{});
    }
    auto set_next(ObjectId id, usize &position) const -> Result<Option<Value>, HeapError> {
        auto &data = rstd_try(storage_.get()->resolve(id))->data;
        if (!data.is_Set())
            return Err(HeapError::NotSet);
        return Ok(data.as_Set().value.next(position));
    }
    auto make_set_iterator(ObjectId set, SetIterationKind kind, ObjectId prototype)
        -> Result<Root, HeapError> {
        if (!rstd_try(is_set(Value::Object(set))))
            return Err(HeapError::NotSet);
        auto object = rstd_try(make_object(Some(prototype)));
        rstd_try(storage_.get()->resolve(object.value().as_Object().id))->data =
            ObjectData::SetIterator(SetIteratorData{Value::Object(set), {}, kind});
        return Ok(rstd::move(object));
    }
    auto set_iterator_next(ObjectId id) -> Result<SetIterationResult, HeapError> {
        auto &data = rstd_try(storage_.get()->resolve(id))->data;
        if (!data.is_SetIterator())
            return Err(HeapError::NotIterator);
        auto &iterator = data.as_SetIterator().value;
        if (iterator.source.is_Undefined())
            return Ok(SetIterationResult{iterator.kind, None()});
        auto entry = rstd_try(set_next(iterator.source.as_Object().id, iterator.position));
        if (entry.is_none())
            iterator.source = Value{};
        return Ok(SetIterationResult{iterator.kind, rstd::move(entry)});
    }
    auto make_map(Option<ObjectId> prototype = None()) -> Result<Root, HeapError> {
        auto object = rstd_try(make_object(prototype));
        rstd_try(storage_.get()->resolve(object.value().as_Object().id))->data =
            ObjectData::Map(collection::OrderedTable{});
        return Ok(rstd::move(object));
    }
    auto is_map(Value value) const -> Result<bool, HeapError> {
        if (!value.is_Object())
            return Ok(false);
        return Ok(rstd_try(storage_.get()->resolve(value.as_Object().id))->data.is_Map());
    }
    auto map_size(ObjectId id) const -> Result<usize, HeapError> {
        auto &data = rstd_try(storage_.get()->resolve(id))->data;
        if (!data.is_Map())
            return Err(HeapError::NotMap);
        return Ok(data.as_Map().value.size());
    }
    auto map_get(ObjectId id, Value key) const -> Result<Option<Value>, HeapError> {
        rstd_try(storage_.get()->validate(key));
        auto &data = rstd_try(storage_.get()->resolve(id))->data;
        if (!data.is_Map())
            return Err(HeapError::NotMap);
        return Ok(data.as_Map().value.get(key));
    }
    auto map_set(ObjectId id, Value key, Value value) -> Result<rstd::empty, HeapError> {
        rstd_try(storage_.get()->validate(key));
        rstd_try(storage_.get()->validate(value));
        auto &data = rstd_try(storage_.get()->resolve(id))->data;
        if (!data.is_Map())
            return Err(HeapError::NotMap);
        data.as_Map().value.set(rstd::move(key), rstd::move(value));
        return Ok(rstd::empty{});
    }
    auto map_delete(ObjectId id, Value key) -> Result<bool, HeapError> {
        rstd_try(storage_.get()->validate(key));
        auto &data = rstd_try(storage_.get()->resolve(id))->data;
        if (!data.is_Map())
            return Err(HeapError::NotMap);
        return Ok(data.as_Map().value.remove(key));
    }
    auto map_clear(ObjectId id) -> Result<rstd::empty, HeapError> {
        auto &data = rstd_try(storage_.get()->resolve(id))->data;
        if (!data.is_Map())
            return Err(HeapError::NotMap);
        data.as_Map().value.clear();
        return Ok(rstd::empty{});
    }
    auto map_next(ObjectId id, usize &position) const
        -> Result<Option<collection::Entry>, HeapError> {
        auto &data = rstd_try(storage_.get()->resolve(id))->data;
        if (!data.is_Map())
            return Err(HeapError::NotMap);
        return Ok(data.as_Map().value.next(position));
    }
    auto make_map_iterator(ObjectId map, MapIterationKind kind, ObjectId prototype)
        -> Result<Root, HeapError> {
        if (!rstd_try(is_map(Value::Object(map))))
            return Err(HeapError::NotMap);
        auto object = rstd_try(make_object(Some(prototype)));
        rstd_try(storage_.get()->resolve(object.value().as_Object().id))->data =
            ObjectData::MapIterator(MapIteratorData{Value::Object(map), {}, kind});
        return Ok(rstd::move(object));
    }
    auto map_iterator_next(ObjectId id) -> Result<MapIterationResult, HeapError> {
        auto &data = rstd_try(storage_.get()->resolve(id))->data;
        if (!data.is_MapIterator())
            return Err(HeapError::NotIterator);
        auto &iterator = data.as_MapIterator().value;
        if (iterator.source.is_Undefined())
            return Ok(MapIterationResult{iterator.kind, None()});
        auto entry = rstd_try(map_next(iterator.source.as_Object().id, iterator.position));
        if (entry.is_none())
            iterator.source = Value{};
        return Ok(MapIterationResult{iterator.kind, rstd::move(entry)});
    }
    auto make_iterator(NativeIteratorKind kind, Value source, ObjectId prototype)
        -> Result<Root, HeapError> {
        rstd_try(storage_.get()->validate(source));
        if (kind == NativeIteratorKind::RegExpString)
            return Err(HeapError::InvalidIteratorSource);
        if (kind == NativeIteratorKind::String ? !source.is_String() : !source.is_Object())
            return Err(HeapError::InvalidIteratorSource);
        auto root = rstd_try(make_object(Some(prototype)));
        rstd_try(storage_.get()->resolve(root.value().as_Object().id))->data =
            ObjectData::Iterator(NativeIteratorData{{kind, rstd::move(source), 0}});
        return Ok(rstd::move(root));
    }
    auto make_regexp_string_iterator(Value matcher, JsString input, bool global, bool unicode,
                                     ObjectId prototype) -> Result<Root, HeapError> {
        rstd_try(storage_.get()->validate(matcher));
        if (!matcher.is_Object())
            return Err(HeapError::InvalidIteratorSource);
        auto root = rstd_try(make_object(Some(prototype)));
        rstd_try(storage_.get()->resolve(root.value().as_Object().id))->data = ObjectData::Iterator(
            NativeIteratorData{{NativeIteratorKind::RegExpString, rstd::move(matcher), 0,
                                rstd::move(input), global, unicode}});
        return Ok(rstd::move(root));
    }
    auto try_step_array_values(const Value &receiver, const Value &next, RealmId realm)
        -> Option<Value> {
        if (!receiver.is_Object() || !next.is_Object())
            return None();
        auto method = storage_->resolve(next.as_Object().id);
        auto object = storage_.get()->resolve(receiver.as_Object().id);
        if (method.is_err() || object.is_err() || !object.unwrap()->data.is_Iterator())
            return None();
        const auto *fn = method.unwrap()->function();
        if (!fn || !fn->is_Native() ||
            fn->as_Native().function != NativeFunction::ArrayIteratorNext)
            return None();
        auto created_in = fn->creation_realm();
        if (created_in.is_some() && *created_in != realm)
            return None();
        auto &iterator = object.unwrap()->data.as_Iterator().value;
        auto &state = iterator.snapshot;
        if (iterator.status != NativeIteratorStatus::Suspended ||
            state.kind != NativeIteratorKind::ArrayValues || !state.source.is_Object())
            return None();
        auto *item =
            borrow_dense_array_element(state.source.as_Object().id, double(state.position));
        if (!item)
            return None();
        ++state.position;
        return Some(Value(*item));
    }
    auto resume_iterator(ObjectId id, bool string_iterator)
        -> Result<Option<NativeIteratorSnapshot>, HeapError> {
        auto &data = rstd_try(storage_.get()->resolve(id))->data;
        if (!data.is_Iterator())
            return Err(HeapError::NotIterator);
        auto &iterator = data.as_Iterator().value;
        if (iterator.snapshot.kind == NativeIteratorKind::RegExpString ||
            (iterator.snapshot.kind == NativeIteratorKind::String) != string_iterator)
            return Err(HeapError::NotIterator);
        if (iterator.status == NativeIteratorStatus::Executing)
            return Err(HeapError::IteratorExecuting);
        if (iterator.status == NativeIteratorStatus::Completed)
            return Ok(None<NativeIteratorSnapshot>());
        iterator.status = NativeIteratorStatus::Executing;
        return Ok(Some(NativeIteratorSnapshot(iterator.snapshot)));
    }
    auto resume_regexp_string_iterator(ObjectId id)
        -> Result<Option<NativeIteratorSnapshot>, HeapError> {
        auto &data = rstd_try(storage_.get()->resolve(id))->data;
        if (!data.is_Iterator())
            return Err(HeapError::NotIterator);
        auto &iterator = data.as_Iterator().value;
        if (iterator.snapshot.kind != NativeIteratorKind::RegExpString)
            return Err(HeapError::NotIterator);
        if (iterator.status == NativeIteratorStatus::Executing)
            return Err(HeapError::IteratorExecuting);
        if (iterator.status == NativeIteratorStatus::Completed)
            return Ok(None<NativeIteratorSnapshot>());
        iterator.status = NativeIteratorStatus::Executing;
        return Ok(Some(NativeIteratorSnapshot(iterator.snapshot)));
    }
    auto finish_iterator(ObjectId id, Option<rstd::uint64_t> next_position = None())
        -> Result<rstd::empty, HeapError> {
        auto &data = rstd_try(storage_.get()->resolve(id))->data;
        if (!data.is_Iterator())
            return Err(HeapError::NotIterator);
        auto &iterator = data.as_Iterator().value;
        if (iterator.status != NativeIteratorStatus::Executing)
            return Err(HeapError::IteratorNotExecuting);
        if (next_position.is_some()) {
            iterator.snapshot.position = *next_position;
            iterator.status = NativeIteratorStatus::Suspended;
        } else {
            iterator.snapshot.source = Value{};
            iterator.snapshot.input = JsString{};
            iterator.status = NativeIteratorStatus::Completed;
        }
        return Ok(rstd::empty{});
    }
    auto make_number(double value, Option<ObjectId> prototype = None()) -> Result<Root, HeapError> {
        auto root = rstd_try(make_object(prototype));
        rstd_try(storage_.get()->resolve(root.value().as_Object().id))->data =
            ObjectData::Number(value);
        return Ok(rstd::move(root));
    }
    auto make_bigint(JsBigInt value, Option<ObjectId> prototype = None())
        -> Result<Root, HeapError> {
        auto root = rstd_try(make_object(prototype));
        rstd_try(storage_.get()->resolve(root.value().as_Object().id))->data =
            ObjectData::BigInt(rstd::move(value));
        return Ok(rstd::move(root));
    }
    auto make_duration(temporal::Duration value, ObjectId prototype) -> Result<Root, HeapError> {
        auto result = rstd_try(make_object(Some(prototype)));
        rstd_try(storage_.get()->resolve(result.value().as_Object().id))->data =
            ObjectData::Duration(make_rc<temporal::Duration>(value));
        storage_.get()->account_allocation(usize(sizeof(temporal::Duration)));
        return Ok(rstd::move(result));
    }
    auto duration_value(const Value &value) const -> Option<temporal::Duration> {
        if (!value.is_Object())
            return None();
        auto object = storage_.get()->resolve(value.as_Object().id);
        if (object.is_err())
            return None();
        const auto &data = object.unwrap()->data;
        if (!data.is_Duration())
            return None();
        return Some(temporal::Duration(*data.as_Duration().value));
    }
    auto make_plain_time(temporal::PlainTime value, ObjectId prototype) -> Result<Root, HeapError> {
        auto result = rstd_try(make_object(Some(prototype)));
        rstd_try(storage_.get()->resolve(result.value().as_Object().id))->data =
            ObjectData::PlainTime(value);
        return Ok(rstd::move(result));
    }
    auto plain_time_value(const Value &value) const -> Option<temporal::PlainTime> {
        if (!value.is_Object())
            return None();
        auto object = storage_.get()->resolve(value.as_Object().id);
        if (object.is_err())
            return None();
        const auto &data = object.unwrap()->data;
        if (!data.is_PlainTime())
            return None();
        return Some(temporal::PlainTime(data.as_PlainTime().value));
    }
    auto make_zoned_date_time(temporal::ZonedDateTime value, ObjectId prototype)
        -> Result<Root, HeapError> {
        auto result = rstd_try(make_object(Some(prototype)));
        rstd_try(storage_.get()->resolve(result.value().as_Object().id))->data =
            ObjectData::ZonedDateTime(value);
        return Ok(rstd::move(result));
    }
    auto zoned_date_time_value(const Value &value) const -> Option<temporal::ZonedDateTime> {
        if (!value.is_Object())
            return None();
        auto object = storage_.get()->resolve(value.as_Object().id);
        if (object.is_err())
            return None();
        const auto &data = object.unwrap()->data;
        if (!data.is_ZonedDateTime())
            return None();
        return Some(temporal::ZonedDateTime(data.as_ZonedDateTime().value));
    }

    auto make_plain_year_month(temporal::ReferenceDate value, ObjectId prototype)
        -> Result<Root, HeapError> {
        auto result = rstd_try(make_object(Some(prototype)));
        rstd_try(storage_.get()->resolve(result.value().as_Object().id))->data =
            ObjectData::PlainYearMonth(value);
        return Ok(rstd::move(result));
    }
    auto plain_year_month_value(const Value &value) const -> Option<temporal::ReferenceDate> {
        if (!value.is_Object())
            return None();
        auto object = storage_.get()->resolve(value.as_Object().id);
        if (object.is_err())
            return None();
        const auto &data = object.unwrap()->data;
        if (!data.is_PlainYearMonth())
            return None();
        return Some(temporal::ReferenceDate(data.as_PlainYearMonth().value));
    }
    auto make_plain_month_day(temporal::ReferenceDate value, ObjectId prototype)
        -> Result<Root, HeapError> {
        auto result = rstd_try(make_object(Some(prototype)));
        rstd_try(storage_.get()->resolve(result.value().as_Object().id))->data =
            ObjectData::PlainMonthDay(value);
        return Ok(rstd::move(result));
    }
    auto plain_month_day_value(const Value &value) const -> Option<temporal::ReferenceDate> {
        if (!value.is_Object())
            return None();
        auto object = storage_.get()->resolve(value.as_Object().id);
        if (object.is_err())
            return None();
        const auto &data = object.unwrap()->data;
        if (!data.is_PlainMonthDay())
            return None();
        return Some(temporal::ReferenceDate(data.as_PlainMonthDay().value));
    }
    auto make_plain_date_time(temporal::PlainDateTime value, ObjectId prototype)
        -> Result<Root, HeapError> {
        auto result = rstd_try(make_object(Some(prototype)));
        rstd_try(storage_.get()->resolve(result.value().as_Object().id))->data =
            ObjectData::PlainDateTime(value);
        return Ok(rstd::move(result));
    }
    auto plain_date_time_value(const Value &value) const -> Option<temporal::PlainDateTime> {
        if (!value.is_Object())
            return None();
        auto object = storage_.get()->resolve(value.as_Object().id);
        if (object.is_err())
            return None();
        const auto &data = object.unwrap()->data;
        if (!data.is_PlainDateTime())
            return None();
        return Some(temporal::PlainDateTime(data.as_PlainDateTime().value));
    }
    auto make_plain_date(temporal::PlainDate value, ObjectId prototype) -> Result<Root, HeapError> {
        auto result = rstd_try(make_object(Some(prototype)));
        rstd_try(storage_.get()->resolve(result.value().as_Object().id))->data =
            ObjectData::PlainDate(value);
        return Ok(rstd::move(result));
    }
    auto plain_date_value(const Value &value) const -> Option<temporal::PlainDate> {
        if (!value.is_Object())
            return None();
        auto object = storage_.get()->resolve(value.as_Object().id);
        if (object.is_err())
            return None();
        const auto &data = object.unwrap()->data;
        if (!data.is_PlainDate())
            return None();
        return Some(temporal::PlainDate(data.as_PlainDate().value));
    }
    auto make_instant(temporal::Instant value, ObjectId prototype) -> Result<Root, HeapError> {
        auto result = rstd_try(make_object(Some(prototype)));
        rstd_try(storage_.get()->resolve(result.value().as_Object().id))->data =
            ObjectData::Instant(value);
        return Ok(rstd::move(result));
    }
    auto instant_value(const Value &value) const -> Option<temporal::Instant> {
        if (!value.is_Object())
            return None();
        auto object = storage_.get()->resolve(value.as_Object().id);
        if (object.is_err())
            return None();
        const auto &data = object.unwrap()->data;
        if (!data.is_Instant())
            return None();
        return Some(temporal::Instant(data.as_Instant().value));
    }

  private:
    auto allocate_date(double value, Option<ObjectId> prototype) -> Result<ObjectId, HeapError> {
        return allocate_initialized(Object::DateInitializer{rstd::move(prototype), value});
    }

  public:
    auto make_date(double value, Option<ObjectId> prototype = None()) -> Result<Root, HeapError> {
        auto id = rstd_try(allocate_date(value, rstd::move(prototype)));
        return Ok(Root(storage_, Value::Object(id)));
    }
    auto date_value(ObjectId id) const -> Result<Option<double>, HeapError> {
        const auto &data = rstd_try(storage_.get()->resolve(id))->data;
        return Ok(data.is_Date() ? Some(double(data.as_Date().value)) : None<double>());
    }
    auto set_date_value(ObjectId id, double value) -> Result<bool, HeapError> {
        auto &data = rstd_try(storage_.get()->resolve(id))->data;
        if (!data.is_Date())
            return Ok(false);
        data.as_Date().value = value;
        return Ok(true);
    }
    auto make_string(JsString value, Option<ObjectId> prototype = None())
        -> Result<Root, HeapError> {
        auto root = rstd_try(make_object(prototype));
        auto id = root.value().as_Object().id;
        auto length = string_length_value(value);
        rstd_try(storage_.get()->resolve(id))->data = ObjectData::String(rstd::move(value));
        (void)rstd_try(ordinary_define(id, JsString::from_utf8("length"_str),
                                       {.value = Some(rstd::move(length)),
                                        .writable = Some(false),
                                        .enumerable = Some(false),
                                        .configurable = Some(false)}));
        return Ok(rstd::move(root));
    }
    auto make_symbol(JsSymbol value, Option<ObjectId> prototype = None())
        -> Result<Root, HeapError> {
        auto root = rstd_try(make_object(prototype));
        rstd_try(storage_.get()->resolve(root.value().as_Object().id))->data =
            ObjectData::Symbol(rstd::move(value));
        return Ok(rstd::move(root));
    }
    auto primitive_value(ObjectId id) const -> Result<Option<Value>, HeapError> {
        const auto &data = rstd_try(storage_.get()->resolve(id))->data;
        if (data.is_Boolean())
            return Ok(Some(Value::Boolean(data.as_Boolean().value)));
        if (data.is_Number())
            return Ok(Some(Value::Number(data.as_Number().value)));
        if (data.is_BigInt())
            return Ok(Some(Value::BigInt(data.as_BigInt().value)));
        if (data.is_Symbol())
            return Ok(Some(Value::Symbol(data.as_Symbol().value)));
        if (data.is_String())
            return Ok(Some(Value::String(data.as_String().value)));
        return Ok(None<Value>());
    }
    auto make_display_names(ObjectId prototype, DisplayNamesState state)
        -> Result<Root, HeapError> {
        auto root = rstd_try(make_object(Some(prototype)));
        rstd_try(storage_.get()->resolve(root.value().as_Object().id))->data =
            ObjectData::IntlDisplayNames(allocate_payload(rstd::move(state)));
        return Ok(rstd::move(root));
    }
    auto display_names(const Value &value) const -> const DisplayNamesState * {
        if (!value.is_Object())
            return nullptr;
        const auto &data = storage_.get()->resolve(value.as_Object().id).unwrap()->data;
        return data.is_IntlDisplayNames() ? &*data.as_IntlDisplayNames().state : nullptr;
    }
    auto make_duration_format(ObjectId prototype, liintl::DurationFormat state)
        -> Result<Root, HeapError> {
        auto root = rstd_try(make_object(Some(prototype)));
        rstd_try(storage_.get()->resolve(root.value().as_Object().id))->data =
            ObjectData::IntlDurationFormat(allocate_payload(rstd::move(state)));
        return Ok(rstd::move(root));
    }
    auto make_relative_time_format(ObjectId prototype, liintl::RelativeTimeFormat state)
        -> Result<Root, HeapError> {
        auto root = rstd_try(make_object(Some(prototype)));
        rstd_try(storage_.get()->resolve(root.value().as_Object().id))->data =
            ObjectData::IntlRelativeTimeFormat(allocate_payload(rstd::move(state)));
        return Ok(rstd::move(root));
    }
    auto relative_time_format(const Value &value) const -> const liintl::RelativeTimeFormat * {
        if (!value.is_Object())
            return nullptr;
        const auto &data = storage_.get()->resolve(value.as_Object().id).unwrap()->data;
        return data.is_IntlRelativeTimeFormat() ? &*data.as_IntlRelativeTimeFormat().state
                                                : nullptr;
    }
    auto make_segmenter(ObjectId prototype, SegmenterState state) -> Result<Root, HeapError> {
        auto root = rstd_try(make_object(Some(prototype)));
        rstd_try(storage_.get()->resolve(root.value().as_Object().id))->data =
            ObjectData::IntlSegmenter(allocate_payload(rstd::move(state)));
        return Ok(rstd::move(root));
    }
    auto segmenter(const Value &value) const -> const SegmenterState * {
        if (!value.is_Object())
            return nullptr;
        const auto &data = storage_->resolve(value.as_Object().id).unwrap()->data;
        return data.is_IntlSegmenter() ? &*data.as_IntlSegmenter().state : nullptr;
    }
    auto make_segments(ObjectId prototype, SegmentList list) -> Result<Root, HeapError> {
        auto root = rstd_try(make_object(Some(prototype)));
        rstd_try(storage_.get()->resolve(root.value().as_Object().id))->data =
            ObjectData::IntlSegments(make_rc<SegmentList>(rstd::move(list)));
        return Ok(rstd::move(root));
    }
    auto segments(const Value &value) const -> Option<Rc<SegmentList>> {
        if (!value.is_Object())
            return None();
        const auto &data = storage_->resolve(value.as_Object().id).unwrap()->data;
        if (!data.is_IntlSegments())
            return None();
        return Some(Rc<SegmentList>(data.as_IntlSegments().list));
    }
    auto make_segment_iterator(ObjectId prototype, Rc<SegmentList> list)
        -> Result<Root, HeapError> {
        auto root = rstd_try(make_object(Some(prototype)));
        rstd_try(storage_.get()->resolve(root.value().as_Object().id))->data =
            ObjectData::IntlSegmentIterator(rstd::move(list), usize());
        return Ok(rstd::move(root));
    }
    auto next_segment(const Value &value, usize &index) -> Option<Rc<SegmentList>> {
        if (!value.is_Object())
            return None();
        auto &data = storage_.get()->resolve(value.as_Object().id).unwrap()->data;
        if (!data.is_IntlSegmentIterator())
            return None();
        auto &it = data.as_IntlSegmentIterator();
        index = it.cursor;
        if (index + usize(1) < it.list->boundaries.len())
            ++it.cursor;
        return Some(Rc<SegmentList>(it.list));
    }
    auto make_list_format(ObjectId prototype, liintl::ListFormat state) -> Result<Root, HeapError> {
        auto root = rstd_try(make_object(Some(prototype)));
        rstd_try(storage_.get()->resolve(root.value().as_Object().id))->data =
            ObjectData::IntlListFormat(allocate_payload(rstd::move(state)));
        return Ok(rstd::move(root));
    }
    auto duration_format(const Value &value) const -> const liintl::DurationFormat * {
        if (!value.is_Object())
            return nullptr;
        const auto &data = storage_.get()->resolve(value.as_Object().id).unwrap()->data;
        return data.is_IntlDurationFormat() ? &*data.as_IntlDurationFormat().state : nullptr;
    }
    auto list_format(const Value &value) const -> const liintl::ListFormat * {
        if (!value.is_Object())
            return nullptr;
        const auto &data = storage_.get()->resolve(value.as_Object().id).unwrap()->data;
        return data.is_IntlListFormat() ? &*data.as_IntlListFormat().state : nullptr;
    }
    auto make_plural_rules(ObjectId prototype, PluralRulesState state) -> Result<Root, HeapError> {
        auto root = rstd_try(make_object(Some(prototype)));
        rstd_try(storage_.get()->resolve(root.value().as_Object().id))->data =
            ObjectData::IntlPluralRules(allocate_payload(rstd::move(state)));
        return Ok(rstd::move(root));
    }
    auto plural_rules(const Value &value) const -> const PluralRulesState * {
        if (!value.is_Object())
            return nullptr;
        const auto &data = storage_.get()->resolve(value.as_Object().id).unwrap()->data;
        return data.is_IntlPluralRules() ? &*data.as_IntlPluralRules().state : nullptr;
    }
    auto make_locale(ObjectId prototype, liintl::Locale locale) -> Result<Root, HeapError> {
        auto root = rstd_try(make_object(Some(prototype)));
        rstd_try(storage_.get()->resolve(root.value().as_Object().id))->data =
            ObjectData::IntlLocale(allocate_payload(rstd::move(locale)));
        return Ok(rstd::move(root));
    }
    auto locale(const Value &value) const -> const liintl::Locale * {
        if (!value.is_Object())
            return nullptr;
        const auto &data = storage_.get()->resolve(value.as_Object().id).unwrap()->data;
        return data.is_IntlLocale() ? &*data.as_IntlLocale().locale : nullptr;
    }
    auto make_collator(ObjectId prototype, CollatorState state) -> Result<Root, HeapError> {
        auto root = rstd_try(make_object(Some(prototype)));
        rstd_try(storage_.get()->resolve(root.value().as_Object().id))->data =
            ObjectData::IntlCollator(allocate_payload(rstd::move(state)));
        return Ok(rstd::move(root));
    }
    auto collator(const Value &value) -> CollatorState * {
        if (!value.is_Object())
            return nullptr;
        auto &data = storage_.get()->resolve(value.as_Object().id).unwrap()->data;
        return data.is_IntlCollator() ? &*data.as_IntlCollator().state : nullptr;
    }
    auto make_date_time_format(ObjectId prototype, DateTimeFormatState state)
        -> Result<Root, HeapError> {
        auto root = rstd_try(make_object(Some(prototype)));
        rstd_try(storage_.get()->resolve(root.value().as_Object().id))->data =
            ObjectData::DateTimeFormat(allocate_payload(rstd::move(state)));
        return Ok(rstd::move(root));
    }
    auto date_time_format(const Value &value) -> DateTimeFormatState * {
        if (!value.is_Object())
            return nullptr;
        auto &data = storage_.get()->resolve(value.as_Object().id).unwrap()->data;
        return data.is_DateTimeFormat() ? &*data.as_DateTimeFormat().state : nullptr;
    }
    auto make_shadow_realm(ObjectId prototype, RealmId realm) -> Result<Root, HeapError> {
        auto root = rstd_try(make_object(Some(prototype)));
        rstd_try(storage_.get()->resolve(root.value().as_Object().id))->data =
            ObjectData::ShadowRealm(realm);
        return Ok(rstd::move(root));
    }
    auto shadow_realm(const Value &value) const -> Option<RealmId> {
        if (!value.is_Object())
            return None();
        const auto &data = storage_->resolve(value.as_Object().id).unwrap()->data;
        if (!data.is_ShadowRealm())
            return None();
        return Some(RealmId(data.as_ShadowRealm().realm));
    }
    auto make_number_format(ObjectId prototype, NumberFormatState state)
        -> Result<Root, HeapError> {
        auto root = rstd_try(make_object(Some(prototype)));
        rstd_try(storage_.get()->resolve(root.value().as_Object().id))->data =
            ObjectData::NumberFormat(allocate_payload(rstd::move(state)));
        return Ok(rstd::move(root));
    }
    auto number_format(const Value &value) -> NumberFormatState * {
        if (!value.is_Object())
            return nullptr;
        auto &data = storage_.get()->resolve(value.as_Object().id).unwrap()->data;
        return data.is_NumberFormat() ? &*data.as_NumberFormat().state : nullptr;
    }
    auto make_disposable(ObjectId prototype, bool async) -> Result<Root, HeapError> {
        auto root = rstd_try(make_object(Some(prototype)));
        DisposableState state;
        state.async = async;
        rstd_try(storage_.get()->resolve(root.value().as_Object().id))->data =
            ObjectData::Disposable(allocate_payload(rstd::move(state)));
        return Ok(rstd::move(root));
    }
    auto disposable_state(const Value &value) -> DisposableState * {
        if (!value.is_Object())
            return nullptr;
        auto &data = storage_.get()->resolve(value.as_Object().id).unwrap()->data;
        return data.is_Disposable() ? &*data.as_Disposable().state : nullptr;
    }
    auto error_stack(ObjectId id) const -> Value {
        const auto &data = storage_.get()->resolve(id).unwrap()->data;
        return data.is_Error() ? Value::String(data.as_Error().stack) : Value{};
    }
    auto is_error(const Value &value) const -> bool {
        return value.is_Object() &&
               storage_.get()->resolve(value.as_Object().id).unwrap()->data.is_Error();
    }
    auto make_raw_json(JsString text) -> Result<Root, HeapError> {
        auto root = rstd_try(make_object(None()));
        auto id = root.value().as_Object().id;
        rstd_try(storage_.get()->resolve(id))->data = ObjectData::RawJson();
        (void)rstd_try(
            define_data_property(id, {JsString::from_utf8("rawJSON"_str),
                                      Value::String(rstd::move(text)), false, true, false}));
        (void)rstd_try(prevent_extensions(id));
        return Ok(rstd::move(root));
    }
    auto is_raw_json(Value value) const -> bool {
        return value.is_Object() &&
               storage_.get()->resolve(value.as_Object().id).unwrap()->data.is_RawJson();
    }
    auto make_error(ObjectId prototype, JsString stack = {}) -> Result<Root, HeapError> {
        auto root = rstd_try(make_object(Some(prototype)));
        rstd_try(storage_.get()->resolve(root.value().as_Object().id))->data =
            ObjectData::Error(rstd::move(stack));
        return Ok(rstd::move(root));
    }
    auto make_array_buffer(ArrayBufferData buffer, Option<ObjectId> prototype)
        -> Result<Root, HeapError> {
        auto root = rstd_try(make_object(prototype));
        auto length = buffer.byte_length();
        rstd_try(storage_.get()->resolve(root.value().as_Object().id))->data =
            ObjectData::ArrayBuffer(rstd::move(buffer));
        storage_.get()->account_allocation(length);
        return Ok(rstd::move(root));
    }
    auto make_array_buffer(usize length, Option<usize> maximum, Option<ObjectId> prototype)
        -> Result<Root, HeapError> {
        if (maximum.is_some() && length > *maximum)
            return Err(HeapError::InvalidArrayBufferLength);
        return make_array_buffer(ArrayBufferData(length, maximum), prototype);
    }
    auto make_shared_array_buffer(SharedArrayBufferData buffer, Option<ObjectId> prototype)
        -> Result<Root, HeapError> {
        auto root = rstd_try(make_object(prototype));
        rstd_try(storage_.get()->resolve(root.value().as_Object().id))->data =
            ObjectData::SharedArrayBuffer(rstd::move(buffer));
        return Ok(rstd::move(root));
    }
    auto make_shared_array_buffer(usize length, Option<usize> maximum, Option<ObjectId> prototype)
        -> Result<Root, HeapError> {
        if (maximum.is_some() && length > *maximum)
            return Err(HeapError::InvalidArrayBufferLength);
        auto buffer =
            rstd_try(make_shared_array_buffer(SharedArrayBufferData(length, maximum), prototype));
        storage_.get()->account_allocation(maximum.is_some() ? *maximum : length);
        return Ok(rstd::move(buffer));
    }
    auto shared_array_buffer_data(ObjectId id) const
        -> Result<Option<SharedArrayBufferData>, HeapError> {
        const auto &data = rstd_try(storage_.get()->resolve(id))->data;
        return Ok(data.is_SharedArrayBuffer() ? Some(data.as_SharedArrayBuffer().value.share())
                                              : None<SharedArrayBufferData>());
    }
    auto shared_array_buffer_snapshot(ObjectId id) const
        -> Result<Option<SharedArrayBufferSnapshot>, HeapError> {
        const auto &data = rstd_try(storage_.get()->resolve(id))->data;
        return Ok(data.is_SharedArrayBuffer() ? Some(data.as_SharedArrayBuffer().value.snapshot())
                                              : None<SharedArrayBufferSnapshot>());
    }
    auto grow_shared_array_buffer(ObjectId id, usize length) -> Result<bool, HeapError> {
        const auto &data = rstd_try(storage_.get()->resolve(id))->data;
        return Ok(data.is_SharedArrayBuffer() && data.as_SharedArrayBuffer().value.grow(length));
    }
    auto buffer_snapshot(ObjectId id) const -> Result<Option<BufferSnapshot>, HeapError> {
        const auto &data = rstd_try(storage_.get()->resolve(id))->data;
        if (data.is_SharedArrayBuffer()) {
            auto buffer = data.as_SharedArrayBuffer().value.snapshot();
            return Ok(Some(BufferSnapshot{buffer.byte_length, buffer.max_byte_length,
                                          buffer.growable, false, true}));
        }
        auto buffer = rstd_try(array_buffer_snapshot(id));
        if (buffer.is_none())
            return Ok(None<BufferSnapshot>());
        return Ok(Some(BufferSnapshot{buffer->byte_length, buffer->max_byte_length,
                                      buffer->resizable, buffer->detached, false}));
    }
    auto array_buffer_snapshot(ObjectId id) const
        -> Result<Option<ArrayBufferSnapshot>, HeapError> {
        const auto &data = rstd_try(storage_.get()->resolve(id))->data;
        if (!data.is_ArrayBuffer())
            return Ok(None<ArrayBufferSnapshot>());
        const auto &buffer = data.as_ArrayBuffer().value;
        return Ok(Some(ArrayBufferSnapshot{buffer.byte_length(), buffer.max_byte_length(),
                                           buffer.resizable(), buffer.detached()}));
    }
    auto is_immutable(ObjectId id) const -> bool {
        const auto &data = storage_.get()->resolve(id).unwrap()->data;
        return data.is_ArrayBuffer() && data.as_ArrayBuffer().value.immutable();
    }
    auto make_immutable(ObjectId id) -> Result<rstd::empty, HeapError> {
        auto &data = rstd_try(storage_.get()->resolve(id))->data;
        if (!data.is_ArrayBuffer() || data.as_ArrayBuffer().value.detached() ||
            data.as_ArrayBuffer().value.resizable())
            return Err(HeapError::InvalidArrayBufferLength);
        data.as_ArrayBuffer().value.make_immutable();
        return Ok(rstd::empty{});
    }
    auto resize_array_buffer(ObjectId id, usize length) -> Result<bool, HeapError> {
        auto &data = rstd_try(storage_.get()->resolve(id))->data;
        if (!data.is_ArrayBuffer())
            return Ok(false);
        auto &buffer = data.as_ArrayBuffer().value;
        auto previous = buffer.byte_length();
        if (!buffer.resize(length))
            return Ok(false);
        if (length > previous)
            storage_.get()->account_allocation(length - previous);
        return Ok(true);
    }
    auto detach_array_buffer(ObjectId id) -> Result<bool, HeapError> {
        auto &data = rstd_try(storage_.get()->resolve(id))->data;
        if (!data.is_ArrayBuffer())
            return Ok(false);
        if (data.as_ArrayBuffer().value.immutable())
            return Ok(false);
        data.as_ArrayBuffer().value.detach();
        return Ok(true);
    }
    auto read_array_buffer(ObjectId id, usize index) const -> Result<Option<u8>, HeapError> {
        const auto &data = rstd_try(storage_.get()->resolve(id))->data;
        if (data.is_SharedArrayBuffer())
            return Ok(data.as_SharedArrayBuffer().value.read(index));
        if (!data.is_ArrayBuffer())
            return Ok(None<u8>());
        return Ok(data.as_ArrayBuffer().value.read(index));
    }
    auto write_array_buffer(ObjectId id, usize index, u8 value) -> Result<bool, HeapError> {
        auto &data = rstd_try(storage_.get()->resolve(id))->data;
        if (data.is_SharedArrayBuffer())
            return Ok(data.as_SharedArrayBuffer().value.write(index, value));
        if (!data.is_ArrayBuffer())
            return Ok(false);
        return Ok(data.as_ArrayBuffer().value.write(index, value));
    }
    auto read_array_buffer_bits(ObjectId id, usize offset, unsigned width, bool little_endian) const
        -> Result<Option<rstd::uint64_t>, HeapError> {
        const auto &data = rstd_try(storage_.get()->resolve(id))->data;
        if (data.is_SharedArrayBuffer())
            return Ok(data.as_SharedArrayBuffer().value.read_bits(offset, width, little_endian));
        if (!data.is_ArrayBuffer())
            return Ok(None<rstd::uint64_t>());
        return Ok(data.as_ArrayBuffer().value.read_bits(offset, width, little_endian));
    }
    auto write_array_buffer_bits(ObjectId id, usize offset, unsigned width, bool little_endian,
                                 rstd::uint64_t bits) -> Result<bool, HeapError> {
        auto &data = rstd_try(storage_.get()->resolve(id))->data;
        if (data.is_SharedArrayBuffer())
            return Ok(
                data.as_SharedArrayBuffer().value.write_bits(offset, width, little_endian, bits));
        if (!data.is_ArrayBuffer())
            return Ok(false);
        return Ok(data.as_ArrayBuffer().value.write_bits(offset, width, little_endian, bits));
    }
    auto atomic_buffer_access(ObjectId id, usize offset, unsigned width, AtomicOperation operation,
                              rstd::uint64_t operand = 0, rstd::uint64_t expected = 0)
        -> Result<Option<rstd::uint64_t>, HeapError> {
        auto &data = rstd_try(storage_.get()->resolve(id))->data;
        if (data.is_SharedArrayBuffer())
            return Ok(data.as_SharedArrayBuffer().value.atomic_access(
                offset, width, true, operation, operand, expected));
        if (data.is_ArrayBuffer())
            return Ok(data.as_ArrayBuffer().value.atomic_access(offset, width, true, operation,
                                                                operand, expected));
        return Ok(None<rstd::uint64_t>());
    }
    auto prepare_atomic_wait(ObjectId id, usize offset, unsigned width, rstd::uint64_t expected,
                             Option<Duration> timeout,
                             Option<AtomicWaitTarget> target = None<AtomicWaitTarget>())
        -> Result<Option<SharedArrayBufferData::WaitHandle>, HeapError> {
        const auto &data = rstd_try(storage_.get()->resolve(id))->data;
        if (!data.is_SharedArrayBuffer())
            return Ok(None<SharedArrayBufferData::WaitHandle>());
        return Ok(data.as_SharedArrayBuffer().value.prepare_wait(offset, width, true, expected,
                                                                 timeout, rstd::move(target)));
    }
    auto notify_atomic_waiters(ObjectId id, usize offset, usize count) -> Result<usize, HeapError> {
        const auto &data = rstd_try(storage_.get()->resolve(id))->data;
        return Ok(data.is_SharedArrayBuffer()
                      ? data.as_SharedArrayBuffer().value.notify(offset, count)
                      : usize());
    }
    auto notify_atomic_waiters(ObjectId id, usize offset, usize count, const AgentEventQueue &agent)
        -> Result<AtomicNotification, HeapError> {
        const auto &data = rstd_try(storage_.get()->resolve(id))->data;
        return Ok(data.is_SharedArrayBuffer()
                      ? data.as_SharedArrayBuffer().value.notify_agent(offset, count, agent)
                      : AtomicNotification{});
    }
    auto make_data_view(ObjectId buffer, usize offset, Option<usize> length,
                        Option<ObjectId> prototype) -> Result<Root, HeapError> {
        auto source = rstd_try(buffer_snapshot(buffer));
        if (source.is_none() || source->detached || offset > source->byte_length ||
            (length.is_some() && *length > source->byte_length - offset))
            return Err(HeapError::InvalidDataView);
        auto root = rstd_try(make_object(prototype));
        rstd_try(storage_.get()->resolve(root.value().as_Object().id))->data =
            ObjectData::DataView(DataViewSnapshot{buffer, offset, length});
        return Ok(rstd::move(root));
    }
    auto data_view_snapshot(ObjectId id) const -> Result<Option<DataViewSnapshot>, HeapError> {
        const auto &data = rstd_try(storage_.get()->resolve(id))->data;
        return Ok(data.is_DataView() ? Some(DataViewSnapshot(data.as_DataView().value))
                                     : None<DataViewSnapshot>());
    }
    auto data_view_bounds(ObjectId id) const -> Result<Option<DataViewBounds>, HeapError> {
        auto view = rstd_try(data_view_snapshot(id));
        if (view.is_none())
            return Ok(None<DataViewBounds>());
        auto buffer = rstd_try(buffer_snapshot(view->buffer));
        if (buffer.is_none())
            return Err(HeapError::InvalidDataView);
        if (buffer->detached || view->byte_offset > buffer->byte_length)
            return Ok(Some(DataViewBounds{view->buffer, view->byte_offset, usize(), true}));
        auto available = buffer->byte_length - view->byte_offset;
        if (view->byte_length.is_some() && *view->byte_length > available)
            return Ok(Some(DataViewBounds{view->buffer, view->byte_offset, usize(), true}));
        return Ok(Some(DataViewBounds{view->buffer, view->byte_offset,
                                      view->byte_length.is_some() ? *view->byte_length : available,
                                      false}));
    }
    auto make_typed_array(ObjectId buffer, binary_numeric::ElementType type, usize offset,
                          Option<usize> length, Option<ObjectId> prototype)
        -> Result<Root, HeapError> {
        auto source = rstd_try(buffer_snapshot(buffer));
        auto width = binary_numeric::size(type);
        if (source.is_none() || source->detached || offset > source->byte_length ||
            offset.to_primitive() % width || (length.is_none() && !source->variable_length) ||
            (length.is_some() && *length > (source->byte_length - offset) / usize(width)))
            return Err(HeapError::InvalidTypedArray);
        auto root = rstd_try(make_object(prototype));
        rstd_try(storage_.get()->resolve(root.value().as_Object().id))->data =
            ObjectData::TypedArray(TypedArraySnapshot{buffer, type, offset, length});
        return Ok(rstd::move(root));
    }
    auto typed_array_snapshot(ObjectId id) const -> Result<Option<TypedArraySnapshot>, HeapError> {
        const auto &data = rstd_try(storage_.get()->resolve(id))->data;
        return Ok(data.is_TypedArray() ? Some(TypedArraySnapshot(data.as_TypedArray().value))
                                       : None<TypedArraySnapshot>());
    }
    auto typed_array_bounds(ObjectId id) const -> Result<Option<TypedArrayBounds>, HeapError> {
        const auto &data = rstd_try(storage_->resolve(id))->data;
        if (!data.is_TypedArray())
            return Ok(None<TypedArrayBounds>());
        const auto &view = data.as_TypedArray().value;
        const auto &source = rstd_try(storage_->resolve(view.buffer))->data;
        auto result = TypedArrayBounds{view.buffer, view.type, view.byte_offset, usize(), true};
        usize length{};
        if (source.is_SharedArrayBuffer()) {
            // Shared buffers never shrink. A fixed view stays valid after construction.
            if (view.length.is_some())
                return Ok(Some(TypedArrayBounds{view.buffer, view.type, view.byte_offset,
                                                *view.length, false}));
            length = source.as_SharedArrayBuffer().value.snapshot().byte_length;
        } else if (source.is_ArrayBuffer()) {
            const auto &buffer = source.as_ArrayBuffer().value;
            if (buffer.detached())
                return Ok(Some(result));
            length = buffer.byte_length();
        } else
            return Err(HeapError::InvalidTypedArray);
        if (view.byte_offset > length)
            return Ok(Some(result));
        auto available = (length - view.byte_offset) / usize(binary_numeric::size(view.type));
        if (view.length.is_some() && *view.length > available)
            return Ok(Some(result));
        result.length = view.length.is_some() ? *view.length : available;
        result.out_of_bounds = false;
        return Ok(Some(result));
    }
    auto typed_array_numeric_index(ObjectId id, const PropertyKey &key) const
        -> Result<Option<double>, HeapError> {
        const auto &data = rstd_try(storage_.get()->resolve(id))->data;
        return Ok(typed_array_numeric_key(data, key));
    }
    auto copy_bytes(ObjectId id, usize maximum) const -> Result<Option<Vec<u8>>, HeapError> {
        auto buffer = id;
        usize offset{};
        usize length{};
        if (auto bytes = rstd_try(buffer_snapshot(id)); bytes.is_some()) {
            if (bytes->detached)
                return Err(HeapError::InvalidArrayBufferLength);
            length = bytes->byte_length;
        } else if (auto typed = rstd_try(typed_array_bounds(id)); typed.is_some()) {
            if (typed->out_of_bounds)
                return Err(HeapError::InvalidTypedArray);
            buffer = typed->buffer;
            offset = typed->byte_offset;
            length = typed->length * usize(binary_numeric::size(typed->type));
        } else if (auto view = rstd_try(data_view_bounds(id)); view.is_some()) {
            if (view->out_of_bounds)
                return Err(HeapError::InvalidDataView);
            buffer = view->buffer;
            offset = view->byte_offset;
            length = view->byte_length;
        } else {
            return Ok(None<Vec<u8>>());
        }
        if (length > maximum)
            return Err(HeapError::ByteLimit);
        Vec<u8> result;
        result.reserve(length);
        const auto &data = rstd_try(storage_.get()->resolve(buffer))->data;
        for (usize i{}; i < length; ++i) {
            auto byte = data.is_SharedArrayBuffer()
                            ? data.as_SharedArrayBuffer().value.read(offset + i)
                            : data.as_ArrayBuffer().value.read(offset + i);
            if (byte.is_none())
                return Err(HeapError::InvalidArrayBufferLength);
            result.push(u8(*byte));
        }
        return Ok(Some(rstd::move(result)));
    }

  private:
    static auto integer_index(double numeric) -> Option<usize> {
        if (!(numeric >= 0 && numeric < double(usize::MAX.to_primitive())) ||
            f64(numeric).is_sign_negative() || f64(numeric).trunc().to_primitive() != numeric)
            return None();
        return Some(usize(static_cast<rstd::size_t>(numeric)));
    }

  public:
    auto typed_array_integer_index(ObjectId id, double numeric) const
        -> Result<Option<usize>, HeapError> {
        auto bounds = rstd_try(typed_array_bounds(id));
        if (bounds.is_none())
            return Err(HeapError::InvalidTypedArray);
        auto index = integer_index(numeric);
        if (bounds->out_of_bounds || index.is_none() || *index >= bounds->length)
            return Ok(None<usize>());
        return Ok(rstd::move(index));
    }
    auto read_typed_array_index(ObjectId id, double numeric) const
        -> Result<Option<Value>, HeapError> {
        auto index = integer_index(numeric);
        return index.is_some() ? read_typed_array_element(id, *index) : Ok(None<Value>());
    }
    auto write_typed_array_index(ObjectId id, double numeric, const Value &value)
        -> Result<bool, HeapError> {
        auto index = integer_index(numeric);
        return index.is_some() ? write_typed_array_element(id, *index, value) : Ok(false);
    }
    auto read_typed_array_element(ObjectId id, usize index) const
        -> Result<Option<Value>, HeapError> {
        auto bounds = rstd_try(typed_array_bounds(id));
        if (bounds.is_none())
            return Err(HeapError::InvalidTypedArray);
        if (bounds->out_of_bounds || index >= bounds->length)
            return Ok(None<Value>());
        auto width = binary_numeric::size(bounds->type);
        auto bits = rstd_try(read_array_buffer_bits(
            bounds->buffer, bounds->byte_offset + index * usize(width), width, true));
        if (bits.is_none())
            return Ok(None<Value>());
        return Ok(Some(binary_numeric::decode(bounds->type, *bits)));
    }
    auto write_typed_array_element(ObjectId id, usize index, const Value &numeric)
        -> Result<bool, HeapError> {
        auto bounds = rstd_try(typed_array_bounds(id));
        if (bounds.is_none())
            return Err(HeapError::InvalidTypedArray);
        if (binary_numeric::bigint(bounds->type) ? !numeric.is_BigInt() : !numeric.is_Number())
            return Err(HeapError::InvalidTypedArray);
        if (bounds->out_of_bounds || index >= bounds->length)
            return Ok(false);
        auto width = binary_numeric::size(bounds->type);
        return write_array_buffer_bits(bounds->buffer, bounds->byte_offset + index * usize(width),
                                       width, true, binary_numeric::encode(bounds->type, numeric));
    }
    auto is_array_buffer_view(const Value &value) const -> Result<bool, HeapError> {
        if (!value.is_Object())
            return Ok(false);
        const auto &data = rstd_try(storage_.get()->resolve(value.as_Object().id))->data;
        return Ok(data.is_DataView() || data.is_TypedArray());
    }
    auto same_buffer_data(ObjectId source, ObjectId target) const -> Result<bool, HeapError> {
        const auto &first = rstd_try(storage_.get()->resolve(source))->data;
        const auto &second = rstd_try(storage_.get()->resolve(target))->data;
        if (first.is_SharedArrayBuffer() && second.is_SharedArrayBuffer())
            return Ok(
                first.as_SharedArrayBuffer().value.same_data(second.as_SharedArrayBuffer().value));
        return Ok(source == target && first.is_ArrayBuffer());
    }
    auto copy_array_buffer(ObjectId source, ObjectId target, usize source_offset,
                           usize target_offset, usize length) -> Result<bool, HeapError> {
        auto *source_object = rstd_try(storage_.get()->resolve(source));
        auto *target_object = rstd_try(storage_.get()->resolve(target));
        if (source_object->data.is_ArrayBuffer() && target_object->data.is_ArrayBuffer())
            return Ok(source_object->data.as_ArrayBuffer().value.copy_to(
                target_object->data.as_ArrayBuffer().value, source_offset, target_offset, length));
        auto first = rstd_try(buffer_snapshot(source));
        auto second = rstd_try(buffer_snapshot(target));
        if (first.is_none() || second.is_none() || first->detached || second->detached ||
            source_offset > first->byte_length || length > first->byte_length - source_offset ||
            target_offset > second->byte_length || length > second->byte_length - target_offset)
            return Ok(false);
        bool backward = rstd_try(same_buffer_data(source, target)) &&
                        target_offset > source_offset && target_offset - source_offset < length;
        for (usize i{}; i < length; ++i) {
            auto index = backward ? length - i - usize(1) : i;
            auto byte = rstd_try(read_array_buffer(source, source_offset + index)).unwrap();
            (void)rstd_try(write_array_buffer(target, target_offset + index, byte));
        }
        return Ok(true);
    }
    struct ArrayAppend {
        rstd::uint32_t length{};
        rstd::uint64_t lookups{};
    };
    auto try_append_array(ObjectId id, slice<Value> arguments, rstd::uint64_t max_lookups)
        -> ArrayAppend {
        auto found = storage_.get()->resolve(id);
        if (found.is_err() || arguments.is_empty())
            return {};
        auto &object = *found.unwrap();
        if (!object.packed_elements())
            return {};
        auto &values = object.data.as_Array().elements.as_Packed().values;
        const auto &length = object.array_length();
        const auto count = arguments.len().to_primitive();
        if (!length.writable || length.value.as_Number().value != values.len().to_primitive() ||
            count > 0xffffffffu - values.len().to_primitive())
            return {};
        const auto lookups = append_lookups(object);
        if (!lookups || lookups > max_lookups / count)
            return {};
        for (const auto &value : arguments)
            if (storage_->validate(value).is_err())
                return {};
        if (count == 1)
            values.push(Value(arguments[usize()]));
        else
            values.extend_from_slice(arguments);
        object.set_array_length(values.len());
        return {static_cast<rstd::uint32_t>(values.len().to_primitive()), lookups * count};
    }
    auto try_pop_array(ObjectId id) -> Option<Value> {
        auto found = storage_.get()->resolve(id);
        if (found.is_err())
            return None();
        auto &object = *found.unwrap();
        if (!object.packed_elements())
            return None();
        auto &values = object.data.as_Array().elements.as_Packed().values;
        const auto &length = object.array_length();
        if (!length.writable || values.is_empty() ||
            length.value.as_Number().value != values.len().to_primitive())
            return None();
        auto value = values.pop();
        object.set_array_length(values.len());
        return value;
    }
    // The callback can only write through the supplied function. No reentry or collection.
    template <class Write> inline void with_array_writer(ObjectId id, Write write) {
        auto found = storage_.get()->resolve(id);
        if (found.is_err())
            return;
        auto &object = *found.unwrap();
        if (!object.packed_elements())
            return;
        auto &values = object.data.as_Array().elements.as_Packed().values;
        rstd::uint64_t lookups{};
        write([&](double key, const Value &value, rstd::uint64_t max_lookups) -> rstd::uint64_t {
            const auto index = array_index(key);
            if (index.is_none() || !max_lookups || storage_->validate(value).is_err())
                return 0;
            if (usize(*index) < values.len()) {
                values[usize(*index)] = value;
                return 1;
            }
            if (usize(*index) != values.len())
                return 0;
            const auto &length = object.array_length();
            const bool grow = *index >= length.value.as_Number().value;
            if (grow && !length.writable)
                return 0;
            if (!lookups)
                lookups = append_lookups(object);
            if (!lookups || lookups > max_lookups)
                return 0;
            values.push(Value(value));
            if (grow)
                object.set_array_length(values.len());
            return lookups;
        });
    }
    auto try_store_array_element(ObjectId id, double key, const Value &value,
                                 rstd::uint64_t max_lookups) -> rstd::uint64_t {
        rstd::uint64_t count{};
        with_array_writer(id, [&](auto store) { count = store(key, value, max_lookups); });
        return count;
    }
    auto borrow_dense_array_element(const ObjectId &id, double key) const -> const Value * {
        auto index = array_index(key);
        if (index.is_none())
            return nullptr;
        auto found = storage_->resolve(id);
        if (found.is_err())
            return nullptr;
        const auto *object = found.unwrap();
        if (!object->data.is_Array())
            return nullptr;
        const auto &elements = object->data.as_Array().elements;
        if (elements.is_Packed()) {
            const auto &values = elements.as_Packed().values;
            return usize(*index) < values.len() ? &values[usize(*index)] : nullptr;
        }
        if (usize(*index) >= elements.as_Table().dense_prefix)
            return nullptr;
        return object->properties().borrow_data_value(usize(*index) + usize(1));
    }
    auto is_ordinary_object(ObjectId id) const -> Result<bool, HeapError> {
        const auto *object = rstd_try(storage_.get()->resolve(id));
        return Ok(object->data.is_Ordinary() && !object->callable.is_some());
    }
    auto is_array(const Value &value) const -> Result<bool, HeapError> {
        if (!value.is_Object())
            return Ok(false);
        auto id = value.as_Object().id;
        for (;;) {
            const auto &data = rstd_try(storage_.get()->resolve(id))->data;
            if (!data.is_Proxy())
                return Ok(data.is_Array());
            const auto &proxy = data.as_Proxy().value;
            if (proxy.revoked())
                return Err(HeapError::RevokedProxy);
            id = proxy.target.as_Object().id;
        }
    }
    auto has_regexp_matcher(const Value &value) const -> bool {
        if (!value.is_Object())
            return false;
        auto resolved = storage_.get()->resolve(value.as_Object().id);
        return resolved.is_ok() && resolved.unwrap()->data.is_RegExp();
    }
    auto builtin_tag(ObjectId id) const -> Result<ref<str>, HeapError> {
        auto *object = rstd_try(storage_.get()->resolve(id));
        if (object->callable.is_some())
            return Ok("Function"_str);
        switch (object->data.tag()) {
        case ObjectData::Tag::Array:
            return Ok("Array"_str);
        case ObjectData::Tag::RegExp:
            return Ok("RegExp"_str);
        case ObjectData::Tag::ArrayBuffer:
        case ObjectData::Tag::SharedArrayBuffer:
        case ObjectData::Tag::DataView:
        case ObjectData::Tag::TypedArray:
            return Ok("Object"_str);
        case ObjectData::Tag::Proxy:
            return Ok(object->data.as_Proxy().value.callable ? "Function"_str : "Object"_str);
        case ObjectData::Tag::Arguments:
            return Ok("Arguments"_str);
        case ObjectData::Tag::Error:
            return Ok("Error"_str);
        case ObjectData::Tag::Set:
        case ObjectData::Tag::SetIterator:
        case ObjectData::Tag::FinalizationRegistry:
        case ObjectData::Tag::WeakRef:
        case ObjectData::Tag::WeakMap:
        case ObjectData::Tag::WeakSet:
        case ObjectData::Tag::Map:
        case ObjectData::Tag::MapIterator:
        case ObjectData::Tag::Symbol:
        case ObjectData::Tag::BigInt:
        case ObjectData::Tag::Iterator:
        case ObjectData::Tag::RawJson:
        case ObjectData::Tag::IntlCollator:
        case ObjectData::Tag::DateTimeFormat:
        case ObjectData::Tag::ShadowRealm:
        case ObjectData::Tag::IntlLocale:
        case ObjectData::Tag::IntlPluralRules:
        case ObjectData::Tag::IntlDisplayNames:
        case ObjectData::Tag::IntlDurationFormat:
        case ObjectData::Tag::IntlSegmenter:
        case ObjectData::Tag::IntlSegments:
        case ObjectData::Tag::IntlSegmentIterator:
        case ObjectData::Tag::IntlListFormat:
        case ObjectData::Tag::IntlRelativeTimeFormat:
        case ObjectData::Tag::NumberFormat:
        case ObjectData::Tag::Disposable:
        case ObjectData::Tag::AsyncFromSyncIterator:
        case ObjectData::Tag::IteratorWrapper:
        case ObjectData::Tag::Promise:
        case ObjectData::Tag::AsyncGenerator:
        case ObjectData::Tag::AsyncExecution:
        case ObjectData::Tag::Generator:
        case ObjectData::Tag::IteratorHelper:
        case ObjectData::Tag::ModuleSource:
        case ObjectData::Tag::ModuleNamespace:
        case ObjectData::Tag::Duration:
        case ObjectData::Tag::PlainTime:
        case ObjectData::Tag::ZonedDateTime:
        case ObjectData::Tag::PlainYearMonth:
        case ObjectData::Tag::PlainMonthDay:
        case ObjectData::Tag::PlainDateTime:
        case ObjectData::Tag::PlainDate:
        case ObjectData::Tag::Instant:
        case ObjectData::Tag::Host:
        case ObjectData::Tag::Ordinary:
            return Ok("Object"_str);
        case ObjectData::Tag::Boolean:
            return Ok("Boolean"_str);
        case ObjectData::Tag::Number:
            return Ok("Number"_str);
        case ObjectData::Tag::Date:
            return Ok("Date"_str);
        case ObjectData::Tag::String:
            return Ok("String"_str);
        }
        rstd::unreachable();
    }

  private:
    // Own the input before publishing the new object in the caller's slot.
    auto make_single_into(Value &slot, ObjectId prototype, const JsString &name, Value value)
        -> Result<rstd::empty, HeapError> {
        rstd_try(storage_.get()->validate(value));
        auto id =
            rstd_try(allocate_initialized(Object::SingleInitializer{Some(prototype), name, value}));
        slot.replace_Object(id);
        return Ok(rstd::empty{});
    }
    static auto fresh_ordinary_receiver(const Object &object) -> bool {
        return object.data.is_Ordinary() && object.extensible && !object.linked_paths &&
               object.property_storage.is_Local() && object.properties().pristine();
    }
    auto try_initialize_field(ObjectId id, NamedPropertyLink &link, const Value &value,
                              rstd::uint64_t max_lookups) -> Result<rstd::uint64_t, HeapError> {
        auto *object = rstd_try(storage_.get()->resolve(id));
        if (!max_lookups || !fresh_ordinary_receiver(*object) || !link.key_.is_string())
            return Ok(rstd::uint64_t{});
        const auto steps = rstd_try(ordinary_append_lookups(object, link.key_, max_lookups, &link));
        if (!steps)
            return Ok(rstd::uint64_t{});
        rstd_try(storage_.get()->validate(value));
        object->index_state = Object::IndexState::Unknown;
        object->property_storage.replace_Single(JsString(link.key_.string()), value, false);
        return Ok(steps);
    }
    // The layout has distinct keys. Check the entire sequence before publishing any property.
    template <class Field>
    auto try_initialize_fields(ObjectId id, const Rc<LiteralLayout> &layout,
                               slice<const Value *> inputs, Field field, rstd::uint64_t max_lookups)
        -> Result<rstd::uint64_t, HeapError> {
        auto *object = rstd_try(storage_.get()->resolve(id));
        if (!fresh_ordinary_receiver(*object))
            return Ok(rstd::uint64_t{});
        rstd_assert(inputs.len() == layout->size());
        rstd::uint64_t total{};
        for (usize i{}; i < inputs.len(); ++i) {
            if (total == max_lookups)
                return Ok(rstd::uint64_t{});
            auto &link = field(i);
            const auto lookups =
                rstd_try(ordinary_append_lookups(object, link.key_, max_lookups - total, &link));
            if (!lookups)
                return Ok(rstd::uint64_t{});
            total += lookups;
        }
        rstd_try(define_initial_fields(id, layout, inputs));
        return Ok(total);
    }

    // Only the charged prefix is visible when a field falls back to generic evaluation.
    auto define_initial_fields(ObjectId id, const Rc<LiteralLayout> &layout,
                               slice<const Value *> inputs) -> Result<rstd::empty, HeapError> {
        auto *object = rstd_try(storage_.get()->resolve(id));
        rstd_assert(object->property_storage.is_Local() && !object->linked_paths &&
                    inputs.len() <= layout->size() &&
                    layout->size() <= usize(LiteralLayout::limit));
        for (const auto *input : inputs)
            rstd_try(storage_.get()->validate(*input));
        object->index_state = Object::IndexState::Unknown;
        object->property_storage.initialize_literal(object->data, layout, inputs);
        return Ok(rstd::empty{});
    }

    // The verified literal prefix has distinct keys and cannot expose the object or run user code.
    auto define_initial_field(ObjectId id, const JsString &name, Value value, unsigned count)
        -> Result<rstd::empty, HeapError> {
        auto *object = rstd_try(storage_.get()->resolve(id));
        rstd_try(storage_.get()->validate(value));
        rstd_assert(object->property_storage.is_Local() && !object->linked_paths);
        object->index_state = Object::IndexState::Unknown;
        object->properties().append_initial({name, rstd::move(value)}, usize(count));
        return Ok(rstd::empty{});
    }

  public:
    auto define_data_property(ObjectId id, DataProperty property) -> Result<bool, HeapError> {
        auto *object = rstd_try(storage_.get()->resolve(id));
        if (object->data.is_Ordinary() && object->extensible &&
            object->properties().find(property.key).is_none()) {
            rstd_try(storage_.get()->validate(property.value));
            append_ordinary_property(*object, rstd::move(property));
            return Ok(true);
        }
        return define_own_property(id, property.key,
                                   {Some(rstd::move(property.value)), Some(property.writable),
                                    None(), None(), Some(property.enumerable),
                                    Some(property.configurable)});
    }
    auto define_accessor_property(ObjectId id, AccessorProperty property)
        -> Result<bool, HeapError> {
        return define_own_property(id, property.key,
                                   {None(), None(), Some(rstd::move(property.getter)),
                                    Some(rstd::move(property.setter)), Some(property.enumerable),
                                    Some(property.configurable)});
    }

    struct BorrowedProperty {
        const Value *value;
        rstd::uint64_t steps;
    };
    // The value may be borrowed across read-only lookups, until mutation or GC.
    auto borrow_named_property(const ObjectId &id, const NamedPropertyLink &link) const
        -> BorrowedProperty {
        if (!link.property_ || id.heap != storage_->id || link.base_ != id ||
            link.path_version_ != storage_->property_path_version(id))
            return {};
        return {&link.property_->value, link.steps_};
    }

  private:
    template <bool Transient>
    inline auto lookup_named_or_own_data(const ObjectId &id, const NamedPropertyLink &link) const
        -> BorrowedProperty {
        const auto linked = borrow_named_property(id, link);
        return linked.value ? linked : lookup_own_data<Transient>(id, link);
    }

    template <bool Transient>
    [[gnu::noinline]] auto lookup_own_data(const ObjectId &id, const NamedPropertyLink &link) const
        -> BorrowedProperty {
        if (!link.key_.is_string())
            return {};
        auto found = storage_->resolve(id);
        if (found.is_err())
            return {};
        const auto *object = found.unwrap();
        if (!object->data.is_Ordinary())
            return {};
        if constexpr (Transient)
            if (object->property_storage.is_Single() || object->property_storage.is_Literal())
                return {object->initial_value(link.key_, false), 1};
        const auto &properties = object->properties();
        auto index = properties.find(link.key_);
        const auto *value = index.is_some() ? properties.borrow_data_value(*index) : nullptr;
        return value ? BorrowedProperty{value, 1} : BorrowedProperty{};
    }

  public:
    inline auto borrow_named_or_own_data(const ObjectId &id, const NamedPropertyLink &link) const
        -> BorrowedProperty {
        return lookup_named_or_own_data<false>(id, link);
    }

    // The consumer must copy the value before any further heap access.
    template <class Read>
    inline auto read_named_or_own_data(const ObjectId &id, const NamedPropertyLink &link,
                                       Read read) const -> bool {
        auto result = lookup_named_or_own_data<true>(id, link);
        return result.value && read(*result.value, result.steps);
    }

    // The callback may decline the load, but must not re-enter the heap.
    template <class Write>
    inline auto try_load_named_property(const ObjectId &id, const NamedPropertyLink &link,
                                        Write write) const -> bool {
        const auto property = borrow_named_property(id, link);
        if (property.value)
            return write(*property.value, property.steps);
        auto found = storage_->resolve(id);
        if (found.is_err())
            return false;
        const auto &object = *found.unwrap();
        if (const auto *value = object.initial_value(link.key_, true))
            return write(*value, 1);
        if (const auto *value = object.property_storage.iterator_value(link.key_))
            return write(*value, 1);
        if (const auto *prototype = object.shared_lookup_prototype()) {
            const auto inherited = borrow_named_property(*prototype, link);
            return inherited.value && write(*inherited.value, inherited.steps + 1);
        }
        return false;
    }

    class NamedPropertyRead {
        ObjectId base_;
        ObjectId object_;
        const PropertyKey &key_;
        NamedPropertyLink *link_;
        rstd::uint64_t steps_{1};
        rstd::uint64_t path_version_{};
        friend class Heap;

      public:
        NamedPropertyRead(ObjectId base, NamedPropertyLink &link)
            : base_(base), object_(base), key_(link.key()), link_(&link) {}
        auto object() const -> ObjectId { return object_; }
    };

  private:
    template <class Read, class Other>
    auto inspect_property(ObjectId id, const PropertyKey &key, PropertyQuery query, Read read,
                          Other other, NamedPropertyRead *path = nullptr) const
        -> Result<decltype(read(Value{})), HeapError> {
        const auto &object = *rstd_try(storage_.get()->resolve(id));
        const auto &data = object.data;
        const bool named = query == PropertyQuery::ReadNamed && key.is_string();
        // Indexed writes can only shadow an inherited index. Named properties still
        // invalidate their paths through the ordinary table.
        const bool ordinary_named =
            named && (data.is_Ordinary() ||
                      (data.is_Array() && key.string_property_kind() !=
                                              PropertyKey::StringPropertyKind::PossibleIndex));
        if (!ordinary_named) {
            if (data.is_Proxy())
                return Ok(other(PropertyLookup::Proxy(data.as_Proxy().value)));
            if (data.is_ModuleNamespace() && key.is_string()) {
                if (query == PropertyQuery::Has)
                    return Ok(other(PropertyLookup::Presence(
                        find_namespace_export(data, key.string()) != nullptr)));
                return Ok(other(PropertyLookup::ModuleNamespace()));
            }
            if (auto numeric = typed_array_numeric_key(data, key); numeric.is_some()) {
                if (query == PropertyQuery::Has)
                    return Ok(other(PropertyLookup::Presence(
                        rstd_try(typed_array_integer_index(id, *numeric)).is_some())));
                auto value = rstd_try(read_typed_array_index(id, *numeric));
                return Ok(read(value.is_some() ? rstd::move(*value) : Value{}));
            }
        }
        if (const auto *element = object.packed_element(key))
            return Ok(query == PropertyQuery::Has ? other(PropertyLookup::Presence(true))
                                                  : read(*element));
        // Only synchronous reads can consume initial values. Materialization replaces them.
        if (const auto *value = object.initial_value(key, named && path && path->link_))
            return Ok(query == PropertyQuery::Has ? other(PropertyLookup::Presence(true))
                                                  : read(*value));
        if (object.property_storage.is_IteratorResult() && key.is_string()) {
            const auto &result = object.property_storage.as_IteratorResult();
            if (const auto *value = object.property_storage.iterator_value(key))
                return Ok(query == PropertyQuery::Has ? other(PropertyLookup::Presence(true))
                                                      : read(*value));
            if (key.string() == result.done_key)
                return Ok(query == PropertyQuery::Has ? other(PropertyLookup::Presence(true))
                                                      : read(Value::Boolean(result.done)));
        }
        auto index = object.properties().find(key);
        if (index.is_some()) {
            if (query == PropertyQuery::Has)
                return Ok(other(PropertyLookup::Presence(true)));
            const auto &property = object.properties()[*index];
            if (property.accessor)
                return Ok(other(PropertyLookup::Getter(property.getter)));
            if (!object.arguments.is_empty())
                return Ok(read(property_value(object, property)));
            if (path && path->link_ && named && !data.is_TypedArray() && !data.is_Arguments()) {
                // The holder invalidates this path on relocation, kind change or reclamation.
                auto version =
                    storage_->watch_property_path(path->base_, object, *index + usize(1));
                auto &link = *path->link_;
                link.base_ = path->base_;
                link.property_ = &property;
                link.steps_ = path->steps_;
                link.path_version_ = path->steps_ == 1 ? version : path->path_version_;
            }
            return Ok(read(property.value));
        }
        if (!ordinary_named) {
            if (auto property = string_property(object, key); property.is_some()) {
                if (query == PropertyQuery::Has)
                    return Ok(other(PropertyLookup::Presence(true)));
                return Ok(read(rstd::move(property->value)));
            }
        }
        if (path && object.prototype.is_some()) {
            // A fresh receiver checks its own table and current prototype on every read.
            // The shared link starts at the prototype, including its step count.
            if (path->link_ && path->steps_ == 1 && object.shared_lookup_prototype()) {
                path->base_ = path->object_ = *object.prototype;
                return Ok(other(PropertyLookup::Prototype(object.prototype)));
            }
            if (!ordinary_named)
                path->link_ = nullptr;
            if (path->link_) {
                auto version = storage_->watch_property_path(path->base_, object);
                if (path->steps_ == 1)
                    path->path_version_ = version;
                ++path->steps_;
            }
            path->object_ = *object.prototype;
        }
        return Ok(other(PropertyLookup::Prototype(object.prototype)));
    }

  public:
    auto lookup_property(ObjectId id, const PropertyKey &key, PropertyQuery query) const
        -> Result<PropertyLookup, HeapError> {
        return inspect_property(
            id, key, query,
            [](auto &&value) {
                return PropertyLookup::Value(rstd::forward<decltype(value)>(value));
            },
            [](PropertyLookup lookup) { return lookup; });
    }

  private:
    // The write callback consumes a borrowed value without re-entering the heap.
    template <class Write>
    auto load_named_property(ObjectId id, const PropertyKey &key, Write &write,
                             NamedPropertyRead *path) const
        -> Result<Option<PropertyLookup>, HeapError> {
        return inspect_property(
            id, key, PropertyQuery::ReadNamed,
            [&](auto &&value) -> Option<PropertyLookup> {
                write(rstd::forward<decltype(value)>(value));
                return None();
            },
            [](PropertyLookup lookup) { return Some(rstd::move(lookup)); }, path);
    }

  public:
    template <class Write>
    auto load_named_property(ObjectId id, const PropertyKey &key, Write write) const
        -> Result<Option<PropertyLookup>, HeapError> {
        return load_named_property(id, key, write, nullptr);
    }
    template <class Write>
    auto load_named_property(NamedPropertyRead &path, Write write) const
        -> Result<Option<PropertyLookup>, HeapError> {
        return load_named_property(path.object_, path.key_, write, &path);
    }
    auto get_access(ObjectId id, const PropertyKey &key) const -> Result<PropertyRead, HeapError> {
        for (;;) {
            auto lookup = rstd_try(lookup_property(id, key, PropertyQuery::Read));
            switch (lookup.tag()) {
            case PropertyLookup::Tag::Value:
                return Ok(PropertyRead::Value(rstd::move(lookup.as_Value().value)));
            case PropertyLookup::Tag::Getter:
                return Ok(PropertyRead::Getter(rstd::move(lookup.as_Getter().function)));
            case PropertyLookup::Tag::Proxy:
            case PropertyLookup::Tag::ModuleNamespace:
                return Err(HeapError::RequiresCall);
            case PropertyLookup::Tag::Prototype:
                if (lookup.as_Prototype().object.is_none())
                    return Ok(PropertyRead::Value(Value{}));
                id = *lookup.as_Prototype().object;
                break;
            case PropertyLookup::Tag::Presence:
                rstd::unreachable();
            }
        }
    }
    auto get(ObjectId id, const PropertyKey &key) const -> Result<Value, HeapError> {
        auto access = rstd_try(get_access(id, key));
        if (access.is_Getter())
            return Err(HeapError::RequiresCall);
        return Ok(Value(access.as_Value().value));
    }
    auto has(ObjectId id, const PropertyKey &key) const -> Result<bool, HeapError> {
        for (;;) {
            auto lookup = rstd_try(lookup_property(id, key, PropertyQuery::Has));
            if (lookup.is_Presence())
                return Ok(bool(lookup.as_Presence().found));
            if (lookup.is_Proxy())
                return Err(HeapError::RequiresCall);
            const auto &proto = lookup.as_Prototype().object;
            if (proto.is_none())
                return Ok(false);
            id = *proto;
        }
    }

  private:
    auto define_for_set(ObjectId id, const PropertyKey &key, const PropertyDescriptor &descriptor)
        -> Result<PropertyWrite, HeapError> {
        auto result = rstd_try(define_property(id, key, descriptor));
        if (result.is_Defined())
            return Ok(PropertyWrite::Stored(result.as_Defined().success));
        if (result.is_TypedArrayElement()) {
            auto &request = result.as_TypedArrayElement();
            return Ok(PropertyWrite::TypedArrayElement(request.object, request.index));
        }
        auto &request = result.as_ArrayLength();
        return Ok(PropertyWrite::ArrayLength(request.object, rstd::move(request.descriptor)));
    }

  public:
    auto set_access(ObjectId id, const PropertyKey &key, Value value, Value receiver)
        -> Result<PropertyWrite, HeapError> {
        rstd_try(storage_.get()->validate(value));
        rstd_try(storage_.get()->validate(receiver));
        for (;;) {
            if (rstd_try(is_module_namespace(id)))
                return Ok(PropertyWrite::Stored(false));
            if (auto numeric = rstd_try(typed_array_numeric_index(id, key)); numeric.is_some()) {
                if (receiver.is_Object() && receiver.as_Object().id == id)
                    return Ok(PropertyWrite::TypedArrayElement(id, *numeric));
                if (rstd_try(typed_array_integer_index(id, *numeric)).is_none())
                    return Ok(PropertyWrite::Stored(true));
            }
            auto property = rstd_try(own_property(id, key));
            if (property.is_some()) {
                if (property->accessor)
                    return Ok(PropertyWrite::Setter(property->setter));
                if (!property->writable)
                    return Ok(PropertyWrite::Stored(false));
                break;
            }
            auto proto = rstd_try(prototype(id));
            if (proto.is_none())
                break;
            id = *proto;
        }
        if (!receiver.is_Object())
            return Ok(PropertyWrite::Stored(false));
        auto target = receiver.as_Object().id;
        auto own = rstd_try(own_property(target, key));
        if (own.is_some()) {
            if (own->accessor || !own->writable)
                return Ok(PropertyWrite::Stored(false));
            return define_for_set(target, key, {.value = Some(rstd::move(value))});
        }
        return define_for_set(target, key,
                              {.value = Some(rstd::move(value)),
                               .writable = Some(true),
                               .enumerable = Some(true),
                               .configurable = Some(true)});
    }
    auto set_access(ObjectId id, const PropertyKey &key, Value value)
        -> Result<PropertyWrite, HeapError> {
        return set_access(id, key, rstd::move(value), Value::Object(id));
    }
    auto set(ObjectId id, const PropertyKey &key, Value value) -> Result<bool, HeapError> {
        auto access = rstd_try(set_access(id, key, rstd::move(value)));
        if (access.is_Setter())
            return Err(HeapError::RequiresCall);
        if (access.is_ArrayLength() || access.is_TypedArrayElement())
            return Err(HeapError::RequiresConversion);
        return Ok(bool(access.as_Stored().success));
    }
    auto delete_property(ObjectId id, const PropertyKey &key) -> Result<bool, HeapError> {
        auto *object = rstd_try(storage_.get()->resolve(id));
        const bool ordinary = object->data.is_Ordinary();
        if (!ordinary) {
            if (object->data.is_Proxy())
                return Err(HeapError::RequiresCall);
            if (object->data.is_ModuleNamespace() && key.is_string())
                return Ok(rstd_try(module_namespace_export(id, key)).is_none());
            if (auto numeric = rstd_try(typed_array_numeric_index(id, key)); numeric.is_some())
                return Ok(rstd_try(typed_array_integer_index(id, *numeric)).is_none());
        }
        if (object->data.is_Array() && object->data.as_Array().elements.is_Packed()) {
            auto &values = object->data.as_Array().elements.as_Packed().values;
            if (auto index = array_index(key); index.is_some()) {
                const auto at = usize(*index);
                if (at >= values.len())
                    return Ok(true);
                if (at + usize(1) == values.len()) {
                    values.truncate(at);
                    return Ok(true);
                }
                materialize_elements(*object);
            }
        }
        auto &properties = object->properties();
        auto index = properties.find_for_delete(key);
        if (index.is_none())
            return Ok(ordinary || string_property(*object, key).is_none());
        if (!properties[*index].configurable)
            return Ok(false);
        if (!object->arguments.is_empty()) {
            auto mapping = argument_index(*object, key);
            if (mapping.is_some())
                (void)object->arguments.remove(*mapping);
        }
        storage_.get()->invalidate_property_paths(*object, properties.preserved_on_remove(*index));
        if (object->data.is_Array() && object->data.as_Array().elements.is_Table()) {
            // Compaction preserves the order of all slots before the deletion.
            auto &dense = object->data.as_Array().elements.as_Table().dense_prefix;
            if (*index <= dense)
                dense = *index - usize(1);
        }
        object->index_state = Object::IndexState::Unknown;
        properties.remove(*index);
        return Ok(true);
    }

    auto prototype(ObjectId id) const -> Result<Option<ObjectId>, HeapError> {
        auto object = rstd_try(storage_.get()->resolve(id));
        if (object->data.is_Proxy())
            return Err(HeapError::RequiresCall);
        return Ok(Option<ObjectId>(object->prototype));
    }

    auto set_prototype(ObjectId id, Option<ObjectId> prototype) -> Result<bool, HeapError> {
        auto *object = rstd_try(storage_.get()->resolve(id));
        if (object->data.is_Proxy())
            return Err(HeapError::RequiresCall);
        if (prototype.is_some())
            rstd_try(storage_.get()->resolve(*prototype));
        if (object->prototype == prototype)
            return Ok(true);
        if (object->immutable_prototype || !object->extensible)
            return Ok(false);
        auto ancestor = prototype;
        while (ancestor.is_some()) {
            if (*ancestor == id)
                return Ok(false);
            auto parent = rstd_try(storage_.get()->resolve(*ancestor));
            if (parent->data.is_Proxy())
                break;
            ancestor = parent->prototype;
        }
        storage_.get()->invalidate_property_paths(*object);
        object->prototype = prototype;
        return Ok(true);
    }

    auto make_prototype_immutable(ObjectId id) -> Result<rstd::empty, HeapError> {
        rstd_try(storage_.get()->resolve(id))->immutable_prototype = true;
        return Ok(rstd::empty{});
    }

    auto prevent_extensions(ObjectId id) -> Result<bool, HeapError> {
        auto object = rstd_try(storage_.get()->resolve(id));
        if (object->data.is_Proxy())
            return Err(HeapError::RequiresCall);
        if (object->data.is_TypedArray()) {
            const auto &view = object->data.as_TypedArray().value;
            auto source = rstd_try(buffer_snapshot(view.buffer)).unwrap();
            if (view.length.is_none() || (source.variable_length && !source.shared))
                return Ok(false);
        }
        object->extensible = false;
        return Ok(true);
    }

    auto extensible(ObjectId id) const -> Result<bool, HeapError> {
        auto object = rstd_try(storage_.get()->resolve(id));
        if (object->data.is_Proxy())
            return Err(HeapError::RequiresCall);
        return Ok(bool(object->extensible));
    }

    auto own_keys(ObjectId id) const -> Result<Vec<PropertyKey>, HeapError> {
        auto *object = rstd_try(storage_.get()->resolve(id));
        if (object->data.is_Proxy())
            return Err(HeapError::RequiresCall);
        Vec<PropertyKey> keys;
        if (object->data.is_ModuleNamespace()) {
            for (const auto &entry : object->data.as_ModuleNamespace().exports)
                keys.push(PropertyKey(entry.name));
            object->properties().for_each([&](const Property &property) {
                if (!property.key.is_string())
                    keys.push(PropertyKey(property.key));
            });
            return Ok(rstd::move(keys));
        }
        if (object->data.is_TypedArray()) {
            auto bounds = rstd_try(typed_array_bounds(id)).unwrap();
            if (!bounds.out_of_bounds)
                for (usize i{}; i < bounds.length; ++i)
                    keys.push(number::to_string(double(i.to_primitive())));
        }
        if (object->data.is_String()) {
            for (usize i; i < object->data.as_String().value.length(); ++i)
                keys.push(number::to_string(static_cast<double>(i.to_primitive())));
        }
        if (const auto *values = object->packed_elements())
            for (usize i{}; i < values->len(); ++i)
                keys.push(number::to_string(static_cast<double>(i.to_primitive())));
        auto fixed = keys.len();
        object->properties().for_each([&](const Property &property) {
            auto index = array_index(property.key);
            if (index.is_none())
                return;
            keys.push(PropertyKey(property.key));
            for (auto i = keys.len() - usize(1); i > fixed; --i) {
                if (*array_index(keys[i - usize(1)]) < *index)
                    break;
                rstd::swap(keys[i], keys[i - usize(1)]);
            }
        });
        object->properties().for_each([&](const Property &property) {
            if (property.key.is_string() && array_index(property.key).is_none())
                keys.push(PropertyKey(property.key));
        });
        object->properties().for_each([&](const Property &property) {
            if (!property.key.is_string())
                keys.push(PropertyKey(property.key));
        });
        return Ok(rstd::move(keys));
    }

    auto live_objects() const -> usize {
        usize count;
        const auto &objects = storage_->objects;
        for (usize i{}; i < objects.len(); ++i)
            if (objects[i].object.is_some())
                ++count;
        return count;
    }

    // Visitors must not mutate or collect this heap while its edges are borrowed.
    template <class V, class E>
    auto trace_object(ObjectId id, V &value, E &environment) const
        -> Result<rstd::empty, HeapError> {
        auto object = rstd_try(storage_.get()->resolve(id));
        auto visit_object = [&](ObjectId target) { value(Value::Object(target)); };
        object->trace(value, environment, visit_object);
        return Ok(rstd::empty{});
    }

    inline auto identity() const -> rstd::uint64_t { return storage_->id; }
    inline auto collection_due() const -> bool {
        return storage_->bytes_until_collection == usize();
    }

    void collect_if_needed() {
        if (collection_due())
            collect();
    }

    void collect() {
        auto &storage = *storage_.get();
        SymbolMarking symbols;
        auto candidate = [&](const JsSymbol::Weak &symbol) { symbols.candidate(symbol); };
        Vec<usize> weak;
        const auto scan = storage.has_weak_objects ? storage.objects.len() : usize();
        for (usize i{}; i < scan; ++i) {
            const auto &slot = storage.objects[i];
            if (slot.object.is_none())
                continue;
            const auto &data = slot.object->data;
            if (!data.is_WeakRef() && !data.is_WeakMap() && !data.is_WeakSet() &&
                !data.is_FinalizationRegistry())
                continue;
            weak.push(usize(i));
            if (data.is_FinalizationRegistry())
                data.as_FinalizationRegistry().value.visit_weak_symbols(candidate);
            if (data.is_WeakRef() && data.as_WeakRef().target.is_some())
                data.as_WeakRef().target->visit_symbol(candidate);
            if (data.is_WeakMap())
                data.as_WeakMap().value.visit_symbol_keys(candidate);
            if (data.is_WeakSet())
                data.as_WeakSet().value.visit_symbol_keys(candidate);
        }
        const bool has_weak_symbols = symbols.has_candidates();
        if (has_weak_symbols) {
            auto owned = [&](const JsSymbol &symbol) { symbols.owned(symbol); };
            auto shared = [&](const void *identity, usize references, const auto &trace) {
                symbols.shared(identity, references, trace);
            };
            for (usize i{}; i < storage.objects.len(); ++i) {
                const auto &slot = storage.objects[i];
                if (slot.object.is_some())
                    slot.object->visit_symbol_ownership(owned, shared);
            }
            for (const auto &slot : storage.environments)
                if (slot.environment.is_some())
                    slot.environment->visit_owned_symbols(owned);
            symbols.mark_external();
        }
        MarkQueue work(storage, symbols);
        auto mark_value = [&](const Value &value) { work.mark(value); };
        for (usize i{}; i < storage.environments.len(); ++i) {
            const auto &slot = storage.environments[i];
            if (slot.roots)
                work.mark(EnvironmentId{storage.id, i, slot.generation});
        }
        for (const auto &root : storage.roots)
            if (root.is_some())
                work.mark(*root);
        for (const auto &root : storage.scoped_roots)
            work.mark(root);
        for (auto *source = storage.active_roots; source; source = source->previous)
            source->trace(source->state, work);
        auto alive = [&](collection::WeakIdentity identity) {
            auto id = identity.value;
            if (id.heap == 0)
                return symbols.marked(id.generation);
            auto index = storage_.get()->object_index(id);
            return index.is_ok() && storage_.get()->objects[index.unwrap()].marked;
        };
        for (;;) {
            auto revision = symbols.revision();
            work.drain();
            for (auto index : weak) {
                const auto &slot = storage.objects[index];
                if (slot.marked && slot.object->data.is_WeakMap())
                    slot.object->data.as_WeakMap().value.trace_values(alive, mark_value);
            }
            if (work.is_empty() && symbols.revision() == revision)
                break;
        }
        storage.has_weak_objects = false;
        for (auto index : weak) {
            auto &slot = storage.objects[index];
            if (!slot.marked)
                continue;
            storage.has_weak_objects = true;
            if (slot.object->data.is_FinalizationRegistry())
                slot.object->data.as_FinalizationRegistry().value.sweep(alive);
            if (slot.object->data.is_WeakRef()) {
                auto &target = slot.object->data.as_WeakRef().target;
                if (target.is_some() && !alive(target->identity()))
                    target = None();
            }
            if (slot.object->data.is_WeakMap())
                slot.object->data.as_WeakMap().value.sweep(alive);
            if (slot.object->data.is_WeakSet())
                slot.object->data.as_WeakSet().value.sweep(alive);
        }
        // A trace callback can still obtain call links during marking.
        if (++storage.function_link_version == 0)
            rstd::panic("function link version exhausted");
        for (auto &link : storage.native_links)
            link.id = {};
        usize live_object_bytes{};
        storage.next_object = storage.objects.len();
        for (usize i{}; i < storage.objects.len(); ++i) {
            auto &slot = storage.objects[i];
            if (slot.object.is_some() && !slot.marked) {
                storage.invalidate_property_paths(*slot.object);
                if (slot.object->callable.is_some())
                    callables_.release(rstd::move(slot.object->callable));
                slot.object = None();
                slot.generation &= ~ObjectId::html_dda_flag;
                if (++slot.generation == ObjectId::html_dda_flag)
                    slot.generation = ~rstd::uint64_t(0);
            }
            if (slot.object.is_some())
                live_object_bytes += usize(sizeof(ObjectSlot)) + slot.object->payload_bytes();
            else if (i < storage.next_object && slot.generation != ~rstd::uint64_t(0))
                storage.next_object = i;
            slot.marked = false;
        }
        callables_.trim();
        usize live_environment_bytes{};
        bool reclaimed_linked_environment = false;
        storage.next_environment = storage.environments.len();
        for (usize i{}; i < storage.environments.len(); ++i) {
            auto &slot = storage.environments[i];
            if (slot.environment.is_some() && !slot.marked) {
                reclaimed_linked_environment |= slot.linked;
                slot.linked = false;
                slot.binding_identity = 0;
                if (slot.environment->is_Declarative())
                    slot.environment->as_Declarative().record.recycle_bindings(binding_buffers_);
                slot.environment = None();
                if (slot.generation != ~rstd::uint64_t(0))
                    ++slot.generation;
            }
            if (slot.environment.is_some())
                live_environment_bytes += usize(sizeof(EnvironmentSlot));
            else if (i < storage.next_environment && slot.generation != ~rstd::uint64_t(0))
                storage.next_environment = i;
            slot.marked = false;
        }
        if (reclaimed_linked_environment)
            storage.invalidate_binding_links();
        const auto growth_budget = (live_object_bytes + live_environment_bytes) / usize(2);
        storage.bytes_until_collection = growth_budget > HeapStorage::minimum_collection_budget
                                             ? growth_budget
                                             : HeapStorage::minimum_collection_budget;
    }
};

} // namespace vecjs
