// Seed-регистрация встроенных типов: identity/группа и минимальный невыразимый в `.src` интерфейс.
// Порядок регистрации — часть контракта: он задаёт registry_index встроенных типов.
#include "types/registry/builtin_core_builder.hpp"

#include "types/registry/builtin_seed_zones.hpp"

#include "types/group.hpp"
#include "types/names/type_names.hpp"
#include "types/registry/method_table.hpp"
#include "types/registry/named_type_registrar.hpp"
#include "types/registry/structural_interner.hpp"
#include "types/registry/type_store.hpp"
#include "types/type_read.hpp"

namespace trust {

void BuiltinCoreBuilder::registerBuiltinTypes(BuiltinSeedZones& z) {
    // Concrete builtin types (Data ≠ 0); TypeClass — явный факт жизненного цикла (см. registerBuiltinType).
    registerBuiltinType(z, type::Void, Group::kVoid, 1);
    registerBuiltinType(z, type::None, Group::kVoid, 2);
    registerBuiltinType(z, type::Bool, Group::kLogical, 1, "bool");
    registerBuiltinType(z, type::Int8, Group::kIntegers, 8, "int8_t");
    registerBuiltinType(z, type::Int16, Group::kIntegers, 16, "int16_t");
    registerBuiltinType(z, type::Int32, Group::kIntegers, 32, "int32_t");
    registerBuiltinType(z, type::Int64, Group::kIntegers, 64, "int64_t");
    auto uint8Id = registerBuiltinType(z, type::UInt8, Group::kUnsigned, 8, "uint8_t");
    auto uint16Id = registerBuiltinType(z, type::UInt16, Group::kUnsigned, 16, "uint16_t");
    auto uint32Id = registerBuiltinType(z, type::UInt32, Group::kUnsigned, 32, "uint32_t");
    auto uint64Id = registerBuiltinType(z, type::UInt64, Group::kUnsigned, 64, "uint64_t");
    registerBuiltinType(z, type::Float16, Group::kNumbers, 16);
    auto float32Id = registerBuiltinType(z, type::Float32, Group::kNumbers, 32, "float");
    auto float64Id = registerBuiltinType(z, type::Float64, Group::kNumbers, 64, "double");
    registerBuiltinType(z, type::BFloat16, Group::kBFloat, 16);
    // Complex32/64: ПРЕДОБЪЯВЛЕНИЕ (интерфейс) БЕЗ реализации и БЕЗ C++-имени. C++-имя и include
    // приходят из stdlib/builtin/complex.src (`Complex32 = %std::complex<float> { };`).
    registerBuiltinType(z, type::Complex32, Group::kComplex, 32);
    registerBuiltinType(z, type::Complex64, Group::kComplex, 64);
    // Символьные семейства: ПРЕДОБЪЯВЛЕНИЕ (интерфейс) БЕЗ реализации и БЕЗ C++-имени.
    // Одна группа kChars; Data = код семейства (1=Char, 2=Char8, 3=Char16, 4=Char32, 5=WChar,
    // 6=TChar), а НЕ ширина; ширина — `TargetContract::charWidthOf`.
    auto charId = registerBuiltinType(z, type::Char, Group::kChars, kStringFamilyChar, "char");
    auto char8Id = registerBuiltinType(z, type::Char8, Group::kChars, kStringFamilyChar8, "char8_t");
    auto char16Id = registerBuiltinType(z, type::Char16, Group::kChars, kStringFamilyChar16, "char16_t");
    auto char32Id = registerBuiltinType(z, type::Char32, Group::kChars, kStringFamilyChar32, "char32_t");
    auto wcharId = registerBuiltinType(z, type::WChar, Group::kChars, kStringFamilyWChar, "wchar_t");
    // TChar: предобъявление БЕЗ C++-типа (как Rational/Dict): реализацию `TChar = %…` даёт программа.
    auto tcharId = registerBuiltinType(z, type::TChar, Group::kChars, kStringFamilyTChar);

    // Типовой параметр-якорь (`Group::kTemplateParam`) — структурная сигнатура `TemplateParam`.
    registerBuiltinType(z, type_category::TemplateParam, Group::kTemplateParam);

    // Строки — ЕДИНЫЙ TrustLang-шаблон `Str<Elem>`: абстрактный builtin-маркер + структурные
    // инстансы (Group::kStrings, Data = код семейства элемента). Плоские `StrChar…` — имена
    // инстансов семейств; реализации `=` живут на абстрактном `:Str` и подставляются по элементу.
    registerBuiltinType(z, type::Str, Group::kStrings, 0, {}, false, TypeClass::kNonTrivial);
    // API строк (c_str/data/size/length/empty и методы класса) объявляет builtin/string.src
    // (`=`-тело): .src — ЕДИНСТВЕННЫЙ источник API встроенных типов.
    // Инстансы семейств: имена принадлежат общему ядру (process pool), поэтому переживают Context.
    const TypeId strCharId = z.interner.getOrCreateStringType(charId, type::StrChar, /*processPool=*/true);
    z.interner.getOrCreateStringType(char8Id, type::StrChar8, /*processPool=*/true);
    z.interner.getOrCreateStringType(char16Id, type::StrChar16, /*processPool=*/true);
    z.interner.getOrCreateStringType(char32Id, type::StrChar32, /*processPool=*/true);
    const TypeId strWCharId = z.interner.getOrCreateStringType(wcharId, type::StrWChar, /*processPool=*/true);
    z.interner.getOrCreateStringType(tcharId, type::StrTChar, /*processPool=*/true);
    // Системные типы — алиасы широких (wchar_t/std::wstring), всегда фиксированы.
    z.registrar.registerBuiltinAlias(type::SysChar, wcharId);
    z.registrar.registerBuiltinAlias(type::StrSysChar, strWCharId);
    // Rational/BigInteger: предобъявление БЕЗ реализации и C++-имени; C++-имя, include и методы
    // приходят из stdlib/builtin/rational.src.
    registerBuiltinType(z, type::Rational, Group::kArbitraryPrecision, 1, {}, false, TypeClass::kNonTrivial);
    // BigInteger: arbitrary-precision integer; Rational is built on it (numerator/denominator).
    // Живёт в той же группе kArbitraryPrecision (Data: Rational=1, BigInteger=2).
    registerBuiltinType(z, type::BigInteger, Group::kArbitraryPrecision, 2, {}, false, TypeClass::kNonTrivial);
    // Dict: предобъявление БЕЗ реализации и C++-имени; C++-имя/заголовок и методы — dict.src.
    // Dictionary — каноническое базовое имя (алиас).
    auto dictId = registerBuiltinType(z, type::Dict, Group::kDicts, 1, {}, false, TypeClass::kNonTrivial);
    z.registrar.registerBuiltinAlias(type::Dictionary, dictId);

    // Политики доступа/владения: ПРЕДОБЪЯВЛЕНИЕ (интерфейс) БЕЗ реализации, cppName и include
    // приходят из stdlib/core/mem.src (`AccessMutex = %trust::AccessMutex { };` и т.п.).
    // Признак HasAttrsFlag (markAttrs) - «тип несёт атрибуты» (политика `sync`) - задаётся здесь,
    // он ортогонален cppName/include. Имя в реестре = РЕАЛЬНОЕ имя класса (без алиасов):
    // 2-й аргумент reftype (`@[reftype("shared", AccessMutex)@]`) резолвится через findType.
    registerBuiltinType(z, type::AccessMutex, Group::kAccessPolicy, 1, {}, /*markAttrs=*/true, TypeClass::kNonTrivial);
    registerBuiltinType(z, type::AccessRwMutex, Group::kAccessPolicy, 2, {}, /*markAttrs=*/true, TypeClass::kNonTrivial);
    registerBuiltinType(z, type::AccessSingleThread, Group::kAccessPolicy, 3, {}, /*markAttrs=*/true, TypeClass::kNonTrivial);
    // Обёртка синхронизированной сильной ссылки (НЕ политика: Data=4 вне диапазона политик 1..3).
    registerBuiltinType(z, type::AccessShared, Group::kAccessPolicy, 4, {}, false, TypeClass::kNonTrivial);
    // Обёртка статического эксклюзивного владения `unique` (Data=7 - НЕ политика).
    registerBuiltinType(z, type::StaticUnique, Group::kAccessPolicy, 7, {}, false, TypeClass::kNonTrivial);

    // Deleter-типы ресурсов: ПРЕДОБЪЯВЛЕНИЕ БЕЗ реализации, cppName/include - из mem.src.
    // Обычный тип-функтор, используемый как аргумент `@[deleter(FreeDeleter)]` (резолвится через
    // findType; распознавание - isDeleterPolicyType).
    registerBuiltinType(z, type::FreeDeleter, Group::kDeleterPolicy, 1);
    registerBuiltinType(z, type::FileDeleter, Group::kDeleterPolicy, 2);

    // Runtime symbols (целевые факты: C++-символ + заголовки trust-runtime) вынесены в компонент
    // `target` (`target/runtime_symbols.hpp`, единый X-macro источник); ядро типов их не хранит (R37).

    // Ellipsis types
    registerBuiltinType(z, type_category::EllipsisAny, Group::kEllipsis, 1);
    registerBuiltinType(z, type_category::EllipsisTyped, Group::kEllipsis, 2);

    // Aliases - register as separate types based on existing concrete types
    z.registrar.registerBuiltinAlias(type::Byte, uint8Id);
    z.registrar.registerBuiltinAlias(type::Word, uint16Id);
    z.registrar.registerBuiltinAlias(type::DWord, uint32Id);
    z.registrar.registerBuiltinAlias(type::DDWord, uint64Id);
    z.registrar.registerBuiltinAlias(type::Single, float32Id);
    z.registrar.registerBuiltinAlias(type::Double, float64Id);

    // String alias for StrChar
    z.registrar.registerBuiltinAlias(type::String, strCharId);

    // Integer alias for Int64 (generic integer → largest supported)
    auto int64Id = z.read.getType(type::Int64);
    z.registrar.registerBuiltinAlias(type::Integer, int64Id);

    // Abstract group types (Data = 0 → TypeClass::kNonTrivial)
    // Auto: ВНУТРЕННИЙ sentinel «тип не выведен» (НЕ пользовательский тип; до кодогена не доходит).
    registerBuiltinType(z, type_generic::Auto, Group::kAuto, 0);
    // Any (`std::any`): ПРЕДОБЪЯВЛЕНИЕ БЕЗ реализации/имени — cppName/include из builtin/any.src.
    // Верхний тип (принимает любой) и материализуемый RTTI-тип: грузится ЯВНО (`\std();`/`\any();`).
    registerBuiltinType(z, type_generic::Any, Group::kAny, 0);
    registerBuiltinType(z, type_category::Struct, Group::kStructured);
    registerBuiltinType(z, type_category::Enum, Group::kStructured);
    registerBuiltinType(z, type_category::Variant, Group::kStructured);
    registerBuiltinType(z, type_category::Tuple, Group::kStructured);
    // `Optional<T>` — встроенный нативный шаблон (арность 1): языковой ключ хранится в
    // NativeTemplateTypeData, C++-имя `std::optional` — целевой факт seed-таблицы `target`.
    // Builtin-ness определяется позицией в ядре (`TypeStore::isBuiltinType`), отдельный флаг не нужен.
    z.registrar.registerNativeTemplate(type_category::Optional, {}, std::nullopt, /*process_pool=*/true);
    registerBuiltinType(z, type_category::Expected, Group::kStructured);
    registerBuiltinType(z, type_category::Function, Group::kCallable);
    registerBuiltinType(z, type_category::Closure, Group::kCallable);
    registerBuiltinType(z, type_category::Coroutine, Group::kCallable);
    registerBuiltinType(z, type_category::Generator, Group::kCallable);
    registerBuiltinType(z, type_category::Method, Group::kCallable);
    registerBuiltinType(z, type_category::Delegate, Group::kCallable);
    registerBuiltinType(z, type_category::Class, Group::kClasses);
    registerBuiltinType(z, type_category::Interface, Group::kClasses);
    registerBuiltinType(z, type_category::Range, Group::kRanges);
    registerBuiltinType(z, type_category::Slice, Group::kRanges);
    registerBuiltinType(z, type_category::View, Group::kRanges);
    registerBuiltinType(z, type_category::Forward, Group::kIterators);
    registerBuiltinType(z, type_category::Bidirectional, Group::kIterators);
    registerBuiltinType(z, type_category::RandomAccess, Group::kIterators);
    registerBuiltinType(z, type_category::Duration, Group::kDateTime);
    registerBuiltinType(z, type_category::TimePoint, Group::kDateTime);
    registerBuiltinType(z, type_category::Future, Group::kAsync);
    registerBuiltinType(z, type_category::Awaitable, Group::kAsync);
    registerBuiltinType(z, type_category::Thread, Group::kSync);
    registerBuiltinType(z, type_category::Mutex, Group::kSync);
    registerBuiltinType(z, type_category::Condition, Group::kSync);
    registerBuiltinType(z, type_category::Exception, Group::kExceptions);
    registerBuiltinType(z, type_category::Error, Group::kExceptions);
    // Outcomes: OutcomeAny - база, OutcomePlus - возврат, OutcomeMinus - ошибка. ПРЕДОБЪЯВЛЕНИЕ БЕЗ
    // реализации: cppName/include приходят из stdlib/core/exceptions.src (заголовок outcomes.hpp).
    registerBuiltinType(z, type::OutcomeAny, Group::kExceptions, 0);
    registerBuiltinType(z, type::OutcomePlus, Group::kExceptions, 0);
    registerBuiltinType(z, type::OutcomeMinus, Group::kExceptions, 0);
    // Отмена асинхронной операции: реализация (`trust::OperationCancelled`) — в async-модуле stdlib.
    registerBuiltinType(z, type::OperationCancelled, Group::kExceptions, 0);
    // Базовый C++-класс исключений: catch(:StdException) → `catch (std::exception&)`.
    // Обобщённый catch - ловит любое std::exception-производное (ошибки конверсии и т.п.),
    // а не только исхода trust. Инклуд <stdexcept> обязателен (std::exception).
    registerBuiltinType(z, type::StdException, Group::kExceptions, 0);
    // TypeInfo: значение рантайм-дескриптора типа (тип значения `:$0` = `typeid(*this)`).
    // ПРЕДОБЪЯВЛЕНИЕ БЕЗ реализации: cppName/include приходят из stdlib/core/builtin/typeinfo.src
    // (`TypeInfo = %trust::RuntimeTypeInfo { };`, заголовок `@trust/type_info.hpp`).
    // `kNativeClass` (Data=0) — конкретная группа нативных классов (как у `%cpp { }`-классов);
    // абстрактная категория `kNative` (Data=0) занята маркером `type_category::Native`.
    registerBuiltinType(z, type::TypeInfo, Group::kNativeClass, 0);
    registerBuiltinType(z, type_category::Arithmetics, Group::kArithmetics);
    registerBuiltinType(z, type_category::Native, Group::kNative);

    // Array: ФИКСИРОВАННЫЙ массив (C++ std::array<Elem,N>). Структурные `Array<Elem,[N]>` —
    // getOrCreateArrayType (Group::kContainers, Data=1, SequenceContainerKind::kArray). Здесь —
    // абстрактный `:Array` (Data=0); его API объявляет builtin/array.src.
    registerBuiltinType(z, type::Array, Group::kContainers);
    // Vector: ДИНАМИЧЕСКИЙ массив (C++ std::vector<Elem>). Структурные `Vector<Elem>` —
    // getOrCreateVectorType (тот же Group::kContainers, вид в ArrayShapeTag). API (включая рост)
    // объявляет builtin/vector.src; `:Array` роста не имеет.
    registerBuiltinType(z, type::Vector, Group::kContainers);

    // Типовой параметр-якорь зарегистрирован заранее (структурные сигнатуры `TemplateParam`).

    // Generalized types (Data = 0)
    registerBuiltinType(z, type_generic::Integers, Group::kIntegers);
    registerBuiltinType(z, type_generic::Numbers, Group::kNumbers);
    registerBuiltinType(z, type_generic::Strings, Group::kStrings);
    registerBuiltinType(z, type_generic::Tensors, Group::kTensors);

    // Tensor: Core-тип с провайдером. Абстрактные `:Tensor`/`:SparseTensor` (Data=0); конкретные
    // `Tensor<Elem, shape>` создаются getOrCreateTensorType (Data=1 dense / 2 sparse). API (кроме
    // невыразимого в `.src` `shape`) объявляет модуль tensor стандартной библиотеки.
    // `DenseTensor` — алиас `:Tensor`.
    auto tensorId = registerBuiltinType(z, type::Tensor, Group::kTensors, 0);
    z.registrar.registerBuiltinAlias(type::DenseTensor, tensorId);
    auto sparseTensorId = registerBuiltinType(z, type::SparseTensor, Group::kTensors, 0);
    // МИНИМАЛЬНЫЙ программный интерфейс (единственное исключение из «API в `.src`»):
    // `shape^(): Vector<Int64>` — динамический builtin-контейнер `Vector<Elem>` НЕ имеет
    // поверхностного синтаксиса типа, поэтому точный return-тип нельзя объявить в `tensor.src`;
    // без него `t.shape()` в анализе кода терял бы тип. Реализация (`%shape`) — по-прежнему в `.src`.
    const TypeId shapeVec = z.interner.getOrCreateVectorType(int64Id);
    z.methods.addMethod(tensorId, "shape^", z.interner.getOrCreateFunctionType(shapeVec, {}));
    z.methods.addMethod(sparseTensorId, "shape^", z.interner.getOrCreateFunctionType(shapeVec, {}));
}

} // namespace trust
