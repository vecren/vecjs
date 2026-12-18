module;
#include <rstd/enum.hpp>

export module vecjs:core.function.core;
export import :execution.modules.script;
export import :execution.environment.private_scope;
export import :core.function.native_closure;
export import :core.function.host;
export import :execution.realm.id;
import :execution.bytecode.code;
import :execution.bytecode.image;
import rstd;

using rstd::rc::make_rc;
using rstd::rc::Rc;
using namespace rstd::prelude;

export namespace vecjs {
enum class ConstructorKind { Base, Derived };

class ScriptBytecode {
    friend class Runtime;

    struct PreparedCall {
        Rc<bytecode::Code> body;
        bool strict{};
        bool lexical_this{};
    };
    struct Body {
        bool prepared{};
        bool prepared_entry{};
        bool strict{};
        bool lexical_this{};
        Option<Rc<bytecode::Code>> code;

        void prepare(Option<Rc<bytecode::Code>> compiled, const FunctionInfo *function) {
            code = rstd::move(compiled);
            prepared = true;
            if (!function || code.is_none() ||
                ((**code).needs_function_environment() && !function->simple_parameters))
                return;
            const auto kind = function->kind;
            strict = function->strict;
            lexical_this = is_arrow(kind);
            const auto mode = (**code).suspension_mode();
            if (mode == bytecode::SuspensionMode::None) {
                prepared_entry = kind == FunctionKind::Ordinary || kind == FunctionKind::Method ||
                                 kind == FunctionKind::Arrow || kind == FunctionKind::Getter ||
                                 kind == FunctionKind::Setter;
            } else if (mode == bytecode::SuspensionMode::Yield) {
                prepared_entry =
                    (**code).needs_function_environment() &&
                    (kind == FunctionKind::Generator || kind == FunctionKind::GeneratorMethod);
            }
        }

        auto retain_code() const -> Option<Rc<bytecode::Code>> {
            return code.is_some() ? Some(Rc<bytecode::Code>(*code)) : None<Rc<bytecode::Code>>();
        }
    };

    struct Modes {
        Body plain;
        Body optimized;
    };

    Script script_;
    mutable Rc<bytecode::image::Indexed> indexed_;
    mutable Vec<Modes> functions_;
    mutable Modes top_level_;

    auto body(Option<FunctionId> function, bool optimize) const -> Body & {
        auto *modes = &top_level_;
        if (function.is_some()) {
            while (functions_.len() <= function->index)
                functions_.push(Modes{});
            modes = &functions_[function->index];
        }
        return optimize ? modes->optimized : modes->plain;
    }

    static inline auto accepts_receiver(bool strict, bool lexical_this, const Value &receiver)
        -> bool {
        return strict || lexical_this || receiver.is_Object() || receiver.is_Null() ||
               receiver.is_Undefined();
    }
    inline auto retained_call(const Script &script, FunctionId function, bool optimize,
                              const Value &receiver) const -> PreparedCall {
        if (!script_.same_identity(script) || function.index >= functions_.len())
            return {};
        const auto &modes = functions_[function.index];
        const auto &body = optimize ? modes.optimized : modes.plain;
        if (!body.prepared_entry || (!optimize && (**body.code).needs_function_environment()) ||
            !accepts_receiver(body.strict, body.lexical_this, receiver))
            return {};
        return {Rc<bytecode::Code>(*body.code), body.strict, body.lexical_this};
    }

  public:
    explicit ScriptBytecode(Script script) : script_(rstd::move(script)) {}
    auto script() const -> const Script & { return script_; }
};

struct FunctionCode {
    Script script;
    FunctionId function;
    EnvironmentId environment;
    bool constructible{true};
    Option<ObjectId> home_object;
    ConstructorKind constructor_kind{ConstructorKind::Base};
    Option<Span> class_source{};
    JsString field_initializer_name{};
    PrivateEnvironment private_environment{};
    Option<RealmId> realm{};
    Option<ScriptOrModule> script_or_module{};
    Rc<ScriptBytecode> bytecode;
    FunctionCode(Script script, FunctionId function, EnvironmentId environment,
                 bool constructible = true, Option<ObjectId> home_object = None(),
                 ConstructorKind constructor_kind = ConstructorKind::Base,
                 Option<Span> class_source = None(), JsString field_initializer_name = {},
                 PrivateEnvironment private_environment = {}, Option<RealmId> realm = None(),
                 Option<ScriptOrModule> script_or_module = None(), Rc<ScriptBytecode> bytecode = {})
        : script(rstd::move(script)), function(function), environment(environment),
          constructible(constructible), home_object(home_object),
          constructor_kind(constructor_kind), class_source(class_source),
          field_initializer_name(rstd::move(field_initializer_name)),
          private_environment(rstd::move(private_environment)), realm(realm),
          script_or_module(rstd::move(script_or_module)), bytecode(rstd::move(bytecode)) {}
    FunctionCode(const FunctionCode &other)
        : FunctionCode(
              Script(other.script), other.function, other.environment, other.constructible,
              other.home_object, other.constructor_kind, other.class_source,
              JsString(other.field_initializer_name), other.private_environment, other.realm,
              other.script_or_module.is_some() ? Some(ScriptOrModule(*other.script_or_module))
                                               : None<ScriptOrModule>(),
              other.bytecode) {}
    FunctionCode(FunctionCode &&) = default;
    auto operator=(FunctionCode &&) -> FunctionCode & = default;
    auto operator=(const FunctionCode &other) -> FunctionCode & {
        auto copy = FunctionCode(other);
        *this = rstd::move(copy);
        return *this;
    }
    auto is_class_constructor() const -> bool {
        auto kind = script.function(function).kind;
        return kind == FunctionKind::ClassConstructor ||
               kind == FunctionKind::DefaultClassConstructor;
    }
};
class BoundFunctionCode {
    Value target_;
    Value receiver_;
    Rc<Vec<Value>> arguments_;
    bool constructible_;

  public:
    BoundFunctionCode(Value target, Value receiver, Vec<Value> arguments, bool constructible)
        : target_(rstd::move(target)), receiver_(rstd::move(receiver)),
          arguments_(make_rc<Vec<Value>>(rstd::move(arguments))), constructible_(constructible) {}
    template <class Owned, class Shared>
    void visit_symbol_ownership(Owned &owned, Shared &shared) const {
        if (target_.is_Symbol())
            owned(target_.as_Symbol().value);
        if (receiver_.is_Symbol())
            owned(receiver_.as_Symbol().value);
        shared(arguments_.get(), arguments_.strong_count(), [&](auto &visit) {
            for (const auto &value : *arguments_)
                if (value.is_Symbol())
                    visit(value.as_Symbol().value);
        });
    }
    auto target() const -> Value { return target_; }
    auto receiver() const -> Value { return receiver_; }
    auto arguments() const -> slice<Value> { return arguments_->as_slice(); }
    auto constructible() const -> bool { return constructible_; }
};
enum class NativeFunction {
    Empty,
    Closure,
    Promise,
    PromiseResolve,
    PromiseReject,
    PromiseThen,
    PromiseCatch,
    PromiseFinally,
    PromiseWithResolvers,
    PromiseTry,
    PromiseAll,
    PromiseAllSettled,
    PromiseAllKeyed,
    PromiseAllSettledKeyed,
    PromiseAny,
    PromiseRace,
    PromiseSpecies,
    GeneratorFunction,
    AsyncFunction,
    AsyncGeneratorFunction,
    AsyncFromSyncNext,
    AsyncFromSyncReturn,
    AsyncFromSyncThrow,
    AsyncGeneratorNext,
    AsyncGeneratorReturn,
    AsyncGeneratorThrow,
    GeneratorNext,
    GeneratorReturn,
    GeneratorThrow,
    ThrowTypeError,
    LegacyCaller,
    LegacyArguments,
    AbstractModuleSource,
    ModuleSourceTag,
    Call,
    Apply,
    Bind,
    FunctionToString,
    Function,
    Eval,
    JsonParse,
    JsonStringify,
    JsonRaw,
    JsonIsRaw,
    ArrayBuffer,
    ArrayBufferIsView,
    ArrayBufferSpeciesGet,
    ArrayBufferByteLengthGet,
    ArrayBufferDetachedGet,
    ArrayBufferMaxByteLengthGet,
    ArrayBufferResizableGet,
    ArrayBufferResize,
    ArrayBufferSlice,
    ArrayBufferTransfer,
    ArrayBufferImmutableGet,
    ArrayBufferTransferToImmutable,
    ArrayBufferSliceToImmutable,
    ArrayBufferTransferToFixedLength,
    SharedArrayBuffer,
    SharedArrayBufferSpeciesGet,
    SharedArrayBufferByteLengthGet,
    SharedArrayBufferMaxByteLengthGet,
    SharedArrayBufferGrowableGet,
    SharedArrayBufferGrow,
    SharedArrayBufferSlice,
    AtomicsLoad,
    AtomicsStore,
    AtomicsExchange,
    AtomicsCompareExchange,
    AtomicsAdd,
    AtomicsSub,
    AtomicsAnd,
    AtomicsOr,
    AtomicsXor,
    AtomicsPause,
    AtomicsIsLockFree,
    AtomicsWait,
    AtomicsWaitAsync,
    AtomicsNotify,
    DataView,
    DataViewBufferGet,
    DataViewByteLengthGet,
    DataViewByteOffsetGet,
    DataViewGetInt8,
    DataViewGetUint8,
    DataViewGetInt16,
    DataViewGetUint16,
    DataViewGetInt32,
    DataViewGetUint32,
    DataViewGetFloat16,
    DataViewGetFloat32,
    DataViewGetFloat64,
    DataViewGetBigInt64,
    DataViewGetBigUint64,
    DataViewSetInt8,
    DataViewSetUint8,
    DataViewSetInt16,
    DataViewSetUint16,
    DataViewSetInt32,
    DataViewSetUint32,
    DataViewSetFloat16,
    DataViewSetFloat32,
    DataViewSetFloat64,
    DataViewSetBigInt64,
    DataViewSetBigUint64,
    TypedArray,
    TypedArrayFrom,
    TypedArrayOf,
    TypedArraySpeciesGet,
    TypedArrayBufferGet,
    TypedArrayByteLengthGet,
    TypedArrayByteOffsetGet,
    TypedArrayLengthGet,
    TypedArrayTagGet,
    TypedArrayAt,
    TypedArrayKeys,
    TypedArrayValues,
    TypedArrayEntries,
    TypedArrayForEach,
    TypedArrayEvery,
    TypedArraySome,
    TypedArrayFill,
    TypedArrayReverse,
    TypedArrayCopyWithin,
    TypedArraySet,
    TypedArraySubarray,
    TypedArraySlice,
    TypedArrayMap,
    TypedArrayFilter,
    TypedArrayFind,
    TypedArrayFindIndex,
    TypedArrayFindLast,
    TypedArrayFindLastIndex,
    TypedArrayReduce,
    TypedArrayReduceRight,
    TypedArrayIncludes,
    TypedArrayIndexOf,
    TypedArrayLastIndexOf,
    TypedArrayJoin,
    TypedArrayToLocaleString,
    TypedArrayToReversed,
    TypedArrayWith,
    TypedArraySort,
    TypedArrayToSorted,
    Uint8ArrayFromBase64,
    Uint8ArrayFromHex,
    Uint8ArraySetFromBase64,
    Uint8ArraySetFromHex,
    Uint8ArrayToBase64,
    Uint8ArrayToHex,
    Int8Array,
    Uint8Array,
    Uint8ClampedArray,
    Int16Array,
    Uint16Array,
    Int32Array,
    Uint32Array,
    Float16Array,
    Float32Array,
    Float64Array,
    BigInt64Array,
    BigUint64Array,
    Object,
    Array,
    Error,
    EvalError,
    RangeError,
    ReferenceError,
    SyntaxError,
    TypeError,
    URIError,
    AggregateError,
    SuppressedError,
    ErrorIsError,
    ErrorGetStack,
    ErrorSetStack,
    IntlNumberFormat,
    NumberFormatSupportedLocalesOf,
    NumberFormatResolvedOptions,
    NumberFormatGetFormat,
    NumberFormatFormat,
    NumberFormatToParts,
    NumberFormatRange,
    NumberFormatRangeToParts,
    DisposableStack,
    StackDisposed,
    StackUse,
    StackAdopt,
    StackDefer,
    StackMove,
    StackDispose,
    AsyncDisposableStack,
    AsyncStackDisposed,
    AsyncStackUse,
    AsyncStackAdopt,
    AsyncStackDefer,
    AsyncStackMove,
    AsyncStackDispose,
    AsyncIteratorDispose,
    IntlCollator,
    CollatorSupportedLocalesOf,
    CollatorResolvedOptions,
    CollatorGetCompare,
    CollatorCompare,
    IntlDateTimeFormat,
    DateTimeFormatSupportedLocalesOf,
    DateTimeFormatResolvedOptions,
    DateTimeFormatGetFormat,
    DateTimeFormatFormat,
    DateTimeFormatToParts,
    DateTimeFormatRange,
    DateTimeFormatRangeToParts,
    ShadowRealm,
    ShadowRealmEvaluate,
    ShadowRealmImportValue,
    IntlGetCanonicalLocales,
    IntlSupportedValuesOf,
    IntlLocale,
    LocaleBaseName,
    LocaleLanguage,
    LocaleScript,
    LocaleRegion,
    LocaleVariants,
    LocaleCalendar,
    LocaleCollation,
    LocaleFirstDayOfWeek,
    LocaleHourCycle,
    LocaleCaseFirst,
    LocaleNumeric,
    LocaleNumberingSystem,
    LocaleGetCalendars,
    LocaleGetCollations,
    LocaleGetHourCycles,
    LocaleGetNumberingSystems,
    LocaleGetTextInfo,
    LocaleGetTimeZones,
    LocaleGetWeekInfo,
    LocaleMaximize,
    LocaleMinimize,
    LocaleToString,
    IntlPluralRules,
    PluralRulesSupportedLocalesOf,
    PluralRulesResolvedOptions,
    PluralRulesSelect,
    PluralRulesSelectRange,
    IntlDisplayNames,
    DisplayNamesSupportedLocalesOf,
    DisplayNamesResolvedOptions,
    DisplayNamesOf,
    IntlDurationFormat,
    DurationFormatSupportedLocalesOf,
    DurationFormatResolvedOptions,
    DurationFormatFormat,
    DurationFormatToParts,
    IntlSegmenter,
    SegmenterSupportedLocalesOf,
    SegmenterResolvedOptions,
    SegmenterSegment,
    SegmentsContaining,
    SegmentsIterator,
    SegmentIteratorNext,
    IntlListFormat,
    ListFormatSupportedLocalesOf,
    ListFormatResolvedOptions,
    ListFormatFormat,
    ListFormatToParts,
    IntlRelativeTimeFormat,
    RelativeTimeFormatSupportedLocalesOf,
    RelativeTimeFormatResolvedOptions,
    RelativeTimeFormatFormat,
    RelativeTimeFormatToParts,
    ObjectValueOf,
    ObjectToString,
    HasOwnProperty,
    PropertyIsEnumerable,
    IsPrototypeOf,
    ToLocaleString,
    ObjectCreate,
    DefineProperty,
    DefineProperties,
    GetOwnPropertyDescriptor,
    GetPrototypeOf,
    SetPrototypeOf,
    PreventExtensions,
    IsExtensible,
    OwnPropertyNames,
    OwnPropertySymbols,
    ObjectKeys,
    Symbol,
    SymbolFor,
    SymbolKeyFor,
    SymbolDescription,
    SymbolValueOf,
    SymbolToString,
    SymbolToPrimitive,
    HasInstance,
    ObjectIs,
    ObjectSeal,
    ObjectFreeze,
    ObjectIsSealed,
    ObjectIsFrozen,
    ObjectAssign,
    ObjectValues,
    ObjectEntries,
    ObjectGetOwnPropertyDescriptors,
    ObjectHasOwn,
    ObjectFromEntries,
    ObjectGroupBy,
    FinalizationRegistry,
    FinalizationRegister,
    FinalizationUnregister,
    Proxy,
    ProxyRevocable,
    RegExp,
    RegExpEscape,
    RegExpExec,
    RegExpTest,
    RegExpSearch,
    RegExpMatch,
    RegExpReplace,
    RegExpSplit,
    RegExpMatchAll,
    RegExpStringIteratorNext,
    RegExpSourceGet,
    RegExpFlagsGet,
    RegExpHasIndicesGet,
    RegExpGlobalGet,
    RegExpIgnoreCaseGet,
    RegExpMultilineGet,
    RegExpDotAllGet,
    RegExpUnicodeGet,
    RegExpUnicodeSetsGet,
    RegExpStickyGet,
    RegExpToString,
    RegExpSpeciesGet,
    RegExpCompile,
    RegExpInputGet,
    RegExpInputSet,
    RegExpLastMatchGet,
    RegExpLastParenGet,
    RegExpLeftContextGet,
    RegExpRightContextGet,
    RegExpCapture1Get,
    RegExpCapture2Get,
    RegExpCapture3Get,
    RegExpCapture4Get,
    RegExpCapture5Get,
    RegExpCapture6Get,
    RegExpCapture7Get,
    RegExpCapture8Get,
    RegExpCapture9Get,
    WeakRef,
    WeakRefDeref,
    WeakMap,
    WeakMapDelete,
    WeakMapGet,
    WeakMapGetOrInsert,
    WeakMapGetOrInsertComputed,
    WeakMapHas,
    WeakMapSet,
    WeakSet,
    WeakSetAdd,
    WeakSetDelete,
    WeakSetHas,
    Map,
    MapClear,
    MapDelete,
    MapGet,
    MapGetOrInsert,
    MapGetOrInsertComputed,
    MapHas,
    MapSet,
    MapSize,
    MapKeys,
    MapValues,
    MapEntries,
    MapForEach,
    MapGroupBy,
    MapSpecies,
    MapIteratorNext,
    Set,
    SetAdd,
    SetClear,
    SetDelete,
    SetHas,
    SetSize,
    SetValues,
    SetEntries,
    SetForEach,
    SetSpecies,
    SetIteratorNext,
    SetDifference,
    SetIntersection,
    SetUnion,
    SetSymmetricDifference,
    SetIsDisjointFrom,
    SetIsSubsetOf,
    SetIsSupersetOf,
    ReflectApply,
    ReflectConstruct,
    ReflectDefineProperty,
    ReflectDeleteProperty,
    ReflectGet,
    ReflectGetOwnPropertyDescriptor,
    ReflectGetPrototypeOf,
    ReflectHas,
    ReflectIsExtensible,
    ReflectOwnKeys,
    ReflectPreventExtensions,
    ReflectSet,
    ReflectSetPrototypeOf,
    ArrayIsArray,
    ArrayFromAsync,
    ArrayFrom,
    ArrayOf,
    ArraySpeciesGet,
    ArrayKeys,
    ArrayValues,
    ArrayEntries,
    ArrayIteratorNext,
    StringIterator,
    StringIteratorNext,
    IteratorIdentity,
    Iterator,
    IteratorConstructorGet,
    IteratorConstructorSet,
    IteratorTagGet,
    IteratorTagSet,
    IteratorFrom,
    IteratorConcat,
    IteratorZip,
    IteratorZipKeyed,
    IteratorDispose,
    IteratorWrapperNext,
    IteratorWrapperReturn,
    IteratorHelperNext,
    IteratorHelperReturn,
    IteratorMap,
    IteratorFilter,
    IteratorTake,
    IteratorDrop,
    IteratorFlatMap,
    IteratorChunks,
    IteratorWindows,
    IteratorReduce,
    IteratorIncludes,
    IteratorJoin,
    IteratorToArray,
    IteratorForEach,
    IteratorSome,
    IteratorEvery,
    IteratorFind,
    ArrayToLocaleString,
    ArrayJoin,
    ArrayToString,
    ArrayPush,
    ArrayPop,
    ArrayIndexOf,
    ArrayLastIndexOf,
    ArrayIncludes,
    ArrayForEach,
    ArrayEvery,
    ArraySome,
    ArrayFind,
    ArrayFindIndex,
    ArrayFindLast,
    ArrayFindLastIndex,
    ArrayReduce,
    ArrayReduceRight,
    ArrayMap,
    ArrayFilter,
    ArraySlice,
    ArraySplice,
    ArrayConcat,
    ArrayFlat,
    ArrayFlatMap,
    ArrayAt,
    ArrayFill,
    ArrayCopyWithin,
    ArrayReverse,
    ArrayShift,
    ArrayUnshift,
    ArraySort,
    ArrayToSorted,
    ArrayToReversed,
    ArrayToSpliced,
    ArrayWith,
    StringFromCharCode,
    StringFromCodePoint,
    StringRaw,
    StringAt,
    StringCharAt,
    StringCharCodeAt,
    StringCodePointAt,
    StringConcat,
    StringEndsWith,
    StringIncludes,
    StringIndexOf,
    StringLastIndexOf,
    StringSlice,
    StringStartsWith,
    StringSubstring,
    StringSubstr,
    StringSearch,
    StringMatch,
    StringReplace,
    StringReplaceAll,
    StringSplit,
    StringMatchAll,
    StringRepeat,
    StringPadStart,
    StringPadEnd,
    StringTrim,
    StringTrimStart,
    StringTrimEnd,
    StringIsWellFormed,
    StringToWellFormed,
    StringToLowerCase,
    StringToUpperCase,
    StringLocaleCompare,
    StringToLocaleLowerCase,
    StringToLocaleUpperCase,
    StringNormalize,
    StringAnchor,
    StringBig,
    StringBlink,
    StringBold,
    StringFixed,
    StringFontColor,
    StringFontSize,
    StringItalics,
    StringLink,
    StringSmall,
    StringStrike,
    StringSub,
    StringSup,
    MathAbs,
    MathCeil,
    MathFloor,
    MathTrunc,
    MathRound,
    MathSign,
    MathPow,
    MathMin,
    MathMax,
    MathClz32,
    MathImul,
    MathFround,
    MathF16round,
    MathSqrt,
    MathAcos,
    MathAcosh,
    MathAsin,
    MathAsinh,
    MathAtan,
    MathAtanh,
    MathAtan2,
    MathCbrt,
    MathCos,
    MathCosh,
    MathExp,
    MathExpm1,
    MathHypot,
    MathLog,
    MathLog1p,
    MathLog10,
    MathLog2,
    MathSin,
    MathSinh,
    MathTan,
    MathTanh,
    MathRandom,
    MathSumPrecise,
    ErrorToString,
    Boolean,
    Number,
    BigInt,
    TemporalInstant,
    InstantFrom,
    InstantFromEpochMilliseconds,
    InstantFromEpochNanoseconds,
    InstantCompare,
    InstantEpochMilliseconds,
    InstantEpochNanoseconds,
    InstantEquals,
    InstantValueOf,
    InstantRound,
    InstantToJSON,
    InstantToString,
    InstantToLocaleString,
    NowInstant,
    InstantAdd,
    InstantSubtract,
    InstantUntil,
    InstantSince,
    TemporalDuration,
    DurationFrom,
    DurationCompare,
    DurationRound,
    DurationTotal,
    DurationWith,
    DurationAbs,
    DurationNegated,
    DurationSign,
    DurationBlank,
    DurationValueOf,
    DurationToString,
    DurationToJSON,
    DurationToLocaleString,
    DurationAdd,
    DurationSubtract,
    DurationYears,
    DurationMonths,
    DurationWeeks,
    DurationDays,
    DurationHours,
    DurationMinutes,
    DurationSeconds,
    DurationMilliseconds,
    DurationMicroseconds,
    DurationNanoseconds,
    TemporalPlainDate,
    PlainDateFrom,
    PlainDateCompare,
    PlainDateAdd,
    PlainDateSubtract,
    PlainDateWith,
    PlainDateWithCalendar,
    PlainDateEquals,
    PlainDateUntil,
    PlainDateSince,
    PlainDateToString,
    PlainDateToJSON,
    PlainDateToLocaleString,
    PlainDateValueOf,
    PlainDateCalendarId,
    PlainDateEra,
    PlainDateEraYear,
    PlainDateYear,
    PlainDateMonth,
    PlainDateMonthCode,
    PlainDateDay,
    PlainDateDayOfWeek,
    PlainDateDayOfYear,
    PlainDateWeekOfYear,
    PlainDateYearOfWeek,
    PlainDateDaysInWeek,
    PlainDateDaysInMonth,
    PlainDateDaysInYear,
    PlainDateMonthsInYear,
    PlainDateInLeapYear,
    PlainDateToPlainDateTime,
    TemporalPlainTime,
    PlainTimeFrom,
    PlainTimeCompare,
    PlainTimeAdd,
    PlainTimeSubtract,
    PlainTimeWith,
    PlainTimeEquals,
    PlainTimeUntil,
    PlainTimeSince,
    PlainTimeRound,
    PlainTimeToString,
    PlainTimeToJSON,
    PlainTimeToLocaleString,
    PlainTimeValueOf,
    PlainTimeHour,
    PlainTimeMinute,
    PlainTimeSecond,
    PlainTimeMillisecond,
    PlainTimeMicrosecond,
    PlainTimeNanosecond,
    TemporalPlainDateTime,
    PlainDateTimeFrom,
    PlainDateTimeCompare,
    PlainDateTimeAdd,
    PlainDateTimeSubtract,
    PlainDateTimeWith,
    PlainDateTimeEquals,
    PlainDateTimeUntil,
    PlainDateTimeSince,
    PlainDateTimeRound,
    PlainDateTimeToString,
    PlainDateTimeToJSON,
    PlainDateTimeToLocaleString,
    PlainDateTimeValueOf,
    PlainDateTimeHour,
    PlainDateTimeMinute,
    PlainDateTimeSecond,
    PlainDateTimeMillisecond,
    PlainDateTimeMicrosecond,
    PlainDateTimeNanosecond,
    PlainDateTimeCalendarId,
    PlainDateTimeEra,
    PlainDateTimeEraYear,
    PlainDateTimeYear,
    PlainDateTimeMonth,
    PlainDateTimeMonthCode,
    PlainDateTimeDay,
    PlainDateTimeDayOfWeek,
    PlainDateTimeDayOfYear,
    PlainDateTimeWeekOfYear,
    PlainDateTimeYearOfWeek,
    PlainDateTimeDaysInWeek,
    PlainDateTimeDaysInMonth,
    PlainDateTimeDaysInYear,
    PlainDateTimeMonthsInYear,
    PlainDateTimeInLeapYear,
    PlainDateTimeWithCalendar,
    PlainDateTimeWithPlainTime,
    PlainDateTimeToPlainTime,
    PlainDateTimeToPlainDate,
    TemporalZonedDateTime,
    ZonedDateTimeFrom,
    ZonedDateTimeCompare,
    ZonedDateTimeAdd,
    ZonedDateTimeSubtract,
    ZonedDateTimeWith,
    ZonedDateTimeEquals,
    ZonedDateTimeUntil,
    ZonedDateTimeSince,
    ZonedDateTimeRound,
    ZonedDateTimeToString,
    ZonedDateTimeToJSON,
    ZonedDateTimeToLocaleString,
    ZonedDateTimeValueOf,
    ZonedDateTimeHour,
    ZonedDateTimeMinute,
    ZonedDateTimeSecond,
    ZonedDateTimeMillisecond,
    ZonedDateTimeMicrosecond,
    ZonedDateTimeNanosecond,
    ZonedDateTimeCalendarId,
    ZonedDateTimeEra,
    ZonedDateTimeEraYear,
    ZonedDateTimeYear,
    ZonedDateTimeMonth,
    ZonedDateTimeMonthCode,
    ZonedDateTimeDay,
    ZonedDateTimeDayOfWeek,
    ZonedDateTimeDayOfYear,
    ZonedDateTimeWeekOfYear,
    ZonedDateTimeYearOfWeek,
    ZonedDateTimeDaysInWeek,
    ZonedDateTimeDaysInMonth,
    ZonedDateTimeDaysInYear,
    ZonedDateTimeMonthsInYear,
    ZonedDateTimeInLeapYear,
    ZonedDateTimeWithCalendar,
    ZonedDateTimeWithPlainTime,
    ZonedDateTimeToPlainTime,
    ZonedDateTimeToPlainDate,
    ZonedDateTimeWithTimeZone,
    ZonedDateTimeToInstant,
    ZonedDateTimeToPlainDateTime,
    ZonedDateTimeStartOfDay,
    ZonedDateTimeGetTimeZoneTransition,
    ZonedDateTimeHoursInDay,
    ZonedDateTimeOffset,
    ZonedDateTimeOffsetNanoseconds,
    ZonedDateTimeTimeZoneId,
    ZonedDateTimeEpochMilliseconds,
    ZonedDateTimeEpochNanoseconds,
    InstantToZonedDateTimeISO,
    PlainDateToZonedDateTime,
    PlainDateTimeToZonedDateTime,
    NowPlainDateISO,
    NowPlainTimeISO,
    NowPlainDateTimeISO,
    NowTimeZoneId,
    NowZonedDateTimeISO,
    TemporalPlainYearMonth,
    PlainYearMonthFrom,
    PlainYearMonthCompare,
    PlainYearMonthCalendarId,
    PlainYearMonthEra,
    PlainYearMonthEraYear,
    PlainYearMonthYear,
    PlainYearMonthMonth,
    PlainYearMonthMonthCode,
    PlainYearMonthDaysInMonth,
    PlainYearMonthDaysInYear,
    PlainYearMonthMonthsInYear,
    PlainYearMonthInLeapYear,
    PlainYearMonthWith,
    PlainYearMonthEquals,
    PlainYearMonthToPlainDate,
    PlainYearMonthToString,
    PlainYearMonthToJSON,
    PlainYearMonthToLocaleString,
    PlainYearMonthValueOf,
    PlainYearMonthAdd,
    PlainYearMonthSubtract,
    PlainYearMonthUntil,
    PlainYearMonthSince,
    TemporalPlainMonthDay,
    PlainMonthDayFrom,
    PlainMonthDayCalendarId,
    PlainMonthDayMonthCode,
    PlainMonthDayDay,
    PlainMonthDayWith,
    PlainMonthDayEquals,
    PlainMonthDayToPlainDate,
    PlainMonthDayToString,
    PlainMonthDayToJSON,
    PlainMonthDayToLocaleString,
    PlainMonthDayValueOf,
    PlainDateToPlainYearMonth,
    PlainDateToPlainMonthDay,
    DateToTemporalInstant,
    Date,
    DateNow,
    DateParse,
    DateUTC,
    DateValueOf,
    DateToString,
    DateToDateString,
    DateToTimeString,
    DateToLocaleDateString,
    DateToLocaleTimeString,
    DateToLocaleString,
    DateToISOString,
    DateToJSON,
    DateToUTCString,
    DateToPrimitive,
    DateGetTime,
    DateGetYear,
    DateGetTimezoneOffset,
    DateGetUTCFullYear,
    DateGetUTCMonth,
    DateGetUTCDate,
    DateGetUTCDay,
    DateGetUTCHours,
    DateGetUTCMinutes,
    DateGetUTCSeconds,
    DateGetUTCMilliseconds,
    DateGetFullYear,
    DateGetMonth,
    DateGetDate,
    DateGetDay,
    DateGetHours,
    DateGetMinutes,
    DateGetSeconds,
    DateGetMilliseconds,
    DateSetTime,
    DateSetYear,
    DateSetFullYear,
    DateSetMonth,
    DateSetDate,
    DateSetHours,
    DateSetMinutes,
    DateSetSeconds,
    DateSetMilliseconds,
    DateSetUTCFullYear,
    DateSetUTCMonth,
    DateSetUTCDate,
    DateSetUTCHours,
    DateSetUTCMinutes,
    DateSetUTCSeconds,
    DateSetUTCMilliseconds,
    BigIntAsIntN,
    BigIntAsUintN,
    String,
    BooleanValueOf,
    BooleanToString,
    NumberValueOf,
    NumberToString,
    NumberToFixed,
    NumberToExponential,
    NumberToPrecision,
    BigIntValueOf,
    BigIntToString,
    BigIntToLocaleString,
    StringValueOf,
    StringToString,
    NumberIsFinite,
    NumberIsInteger,
    NumberToLocaleString,
    GlobalIsFinite,
    GlobalIsNaN,
    ParseFloat,
    ParseInt,
    NumberIsNaN,
    NumberIsSafeInteger,
    EncodeURI,
    EncodeURIComponent,
    DecodeURI,
    DecodeURIComponent,
    Escape,
    Unescape,
    ObjectProtoGet,
    ObjectProtoSet,
    ObjectDefineGetter,
    ObjectDefineSetter,
    ObjectLookupGetter,
    ObjectLookupSetter
};
inline auto native_constructor(NativeFunction function) -> bool {
    switch (function) {
    case NativeFunction::AbstractModuleSource:
    case NativeFunction::ArrayBuffer:
    case NativeFunction::SharedArrayBuffer:
    case NativeFunction::DataView:
    case NativeFunction::TypedArray:
    case NativeFunction::Int8Array:
    case NativeFunction::Uint8Array:
    case NativeFunction::Uint8ClampedArray:
    case NativeFunction::Int16Array:
    case NativeFunction::Uint16Array:
    case NativeFunction::Int32Array:
    case NativeFunction::Uint32Array:
    case NativeFunction::Float16Array:
    case NativeFunction::Float32Array:
    case NativeFunction::Float64Array:
    case NativeFunction::BigInt64Array:
    case NativeFunction::BigUint64Array:
    case NativeFunction::Proxy:
    case NativeFunction::RegExp:
    case NativeFunction::Set:
    case NativeFunction::FinalizationRegistry:
    case NativeFunction::WeakRef:
    case NativeFunction::WeakMap:
    case NativeFunction::WeakSet:
    case NativeFunction::Map:
    case NativeFunction::Promise:
    case NativeFunction::GeneratorFunction:
    case NativeFunction::AsyncGeneratorFunction:
    case NativeFunction::AsyncFunction:
    case NativeFunction::Function:
    case NativeFunction::Iterator:
    case NativeFunction::Boolean:
    case NativeFunction::Number:
    case NativeFunction::BigInt:
    case NativeFunction::TemporalDuration:
    case NativeFunction::TemporalPlainTime:
    case NativeFunction::TemporalZonedDateTime:
    case NativeFunction::TemporalPlainYearMonth:
    case NativeFunction::TemporalPlainMonthDay:
    case NativeFunction::TemporalPlainDateTime:
    case NativeFunction::TemporalPlainDate:
    case NativeFunction::TemporalInstant:
    case NativeFunction::Date:
    case NativeFunction::String:
    case NativeFunction::Symbol:
    case NativeFunction::Object:
    case NativeFunction::Array:
    case NativeFunction::Error:
    case NativeFunction::EvalError:
    case NativeFunction::RangeError:
    case NativeFunction::ReferenceError:
    case NativeFunction::SyntaxError:
    case NativeFunction::TypeError:
    case NativeFunction::URIError:
    case NativeFunction::AggregateError:
    case NativeFunction::SuppressedError:
    case NativeFunction::IntlNumberFormat:
    case NativeFunction::DisposableStack:
    case NativeFunction::AsyncDisposableStack:
    case NativeFunction::IntlCollator:
    case NativeFunction::IntlDateTimeFormat:
    case NativeFunction::ShadowRealm:
    case NativeFunction::IntlLocale:
    case NativeFunction::IntlPluralRules:
    case NativeFunction::IntlDisplayNames:
    case NativeFunction::IntlDurationFormat:
    case NativeFunction::IntlSegmenter:
    case NativeFunction::IntlListFormat:
    case NativeFunction::IntlRelativeTimeFormat:
        return true;
    default:
        return false;
    }
}
class NumericBuiltin {
  public:
    using Unary = double (*)(double);
    using Binary = double (*)(double, double);

  private:
    Unary unary_{};
    Binary binary_{};
    struct NumberCall {
        Unary unary;
        Binary binary;
        double first;
        double second;

        inline auto invoke() const -> double {
            return binary ? binary(first, second) : unary(first);
        }
    };

  public:
    explicit NumericBuiltin(Unary function) : unary_(function) {}
    explicit NumericBuiltin(Binary function) : binary_(function) {}

    auto unary() const -> Unary { return unary_; }
    auto binary() const -> Binary { return binary_; }
    inline auto arity() const -> unsigned { return binary_ ? 2 : 1; }
    inline auto match_binary(const Value &first, const Value &second) const -> Option<NumberCall> {
        if (!binary_ || !first.is_Number() || !second.is_Number())
            return None<NumberCall>();
        return Some(NumberCall{unary_, binary_, first.as_Number().value, second.as_Number().value});
    }
    inline auto match_numbers(slice<Value> arguments) const -> Option<NumberCall> {
        if (arguments.len() < usize(arity()))
            return None<NumberCall>();
        if (binary_)
            return match_binary(arguments[usize()], arguments[usize(1)]);
        if (!arguments[usize()].is_Number())
            return None<NumberCall>();
        return Some(NumberCall{unary_, binary_, arguments[usize()].as_Number().value, 0.0});
    }
    inline auto accepts_numbers(slice<Value> arguments) const -> bool {
        return match_numbers(arguments).is_some();
    }
    inline auto invoke_numbers(slice<Value> arguments) const -> double {
        return match_numbers(arguments).unwrap().invoke();
    }
};

class Callable {
    RSTD_ENUM(Callable, (ECMAScript, (FunctionCode code;)),
              (Native, (NativeFunction function; JsString initial_name{};
                        NativeClosure closure{NativeClosure::Empty()}; Option<RealmId> realm{};
                        Option<NumericBuiltin> numeric{};)),
              (Bound, (BoundFunctionCode code;)),
              (Host, (HostFunctionCode code; Option<RealmId> realm{};)))

  public:
    auto creation_realm() const -> Option<RealmId> {
        if (is_ECMAScript())
            return as_ECMAScript().code.realm;
        if (is_Native())
            return as_Native().realm;
        if (is_Host())
            return as_Host().realm;
        return None();
    }
};
} // namespace vecjs
