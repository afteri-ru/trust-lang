// Seed-регистрация встроенных типов: identity/группа и минимальный невыразимый в `.src` интерфейс.
// Порядок регистрации — часть контракта: он задаёт registry_index встроенных типов.
#include "types/registry/builtin_core_builder.hpp"

#include "types/registry/builtin_seed_zones.hpp"

#include "analysis/builtin_catalog.hpp"
#include "types/access_policy.hpp"
#include "types/group.hpp"
#include "types/names/type_names.hpp"
#include "types/registry/method_table.hpp"
#include "types/registry/named_type_registrar.hpp"
#include "types/registry/structural_interner.hpp"
#include "types/registry/type_store.hpp"
#include "types/type/method_key.hpp"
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
    // Комплексные числа — встроенный шаблон `std::complex<T>` (C++ `std::complex`, canonical-имя,
    // как `std::basic_string` у строк): абстрактный builtin-МАРКЕР; интерфейс и реализацию-алиас C++
    // задаёт `stdcpp/complex.src`, алиасы `:Complex32`/`:Complex64` — инстансы Float32/Float64.
    registerBuiltinType(z, type::Complex, Group::kComplex, 0, {}, false, TypeClass::kNonTrivial, /*templateMarker=*/true);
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

    // Строки — ЕДИНЫЙ встроенный TrustLang-шаблон `std::basic_string<Elem, Traits, Alloc>`:
    // абстрактный builtin-маркер + структурные инстансы (Group::kStrings, Data = код семейства
    // элемента). Канонические имена инстансов — `std::string`/`std::wstring`/… (namespace `std`),
    // реализация (методы, cppTemplate, include) приходит из явного модуля `<string>`. Traits/Alloc —
    // целевые нативные шаблоны (дефолты `std::char_traits<Elem>`/`std::allocator<Elem>`),
    // регистрируются ДО строковых инстансов (они ссылаются на них).
    const TypeId allocatorTplId = z.registrar.registerNativeTemplate(type_category::Allocator, {}, std::nullopt, /*process_pool=*/true);
    const TypeId charTraitsTplId = z.registrar.registerNativeTemplate(type_category::CharTraits, {}, std::nullopt, /*process_pool=*/true);
    const TypeId strTplId = registerBuiltinType(z, type::BasicString, Group::kStrings, 0, {}, false, TypeClass::kNonTrivial, /*templateMarker=*/true);
    // API строк (c_str/data/size/length/empty и методы класса) объявляет stdcpp/string.src
    // (`=`-тело): .src — ЕДИНСТВЕННЫЙ источник API встроенных типов.
    // Инстансы семейств: имена принадлежат общему ядру (process pool), поэтому переживают Context.
    // Traits/Alloc передаются ЯВНО (2-й/3-й аргументы) — во время seed `builtinIdByName` ещё недоступен
    // (ядро строится), а дефолтная ветка инстанциатора опирается на него.
    const auto strArgs = [&](TypeId elem) {
        return std::vector<TypeId>{elem, z.interner.getOrCreateNativeTemplateType(charTraitsTplId, {elem}),
                                   z.interner.getOrCreateNativeTemplateType(allocatorTplId, {elem})};
    };
    z.interner.getOrCreateNativeTemplateType(strTplId, strArgs(charId), type::String, /*processPool=*/true);
    z.interner.getOrCreateNativeTemplateType(strTplId, strArgs(char8Id), type::U8String, /*processPool=*/true);
    z.interner.getOrCreateNativeTemplateType(strTplId, strArgs(char16Id), type::U16String, /*processPool=*/true);
    z.interner.getOrCreateNativeTemplateType(strTplId, strArgs(char32Id), type::U32String, /*processPool=*/true);
    z.interner.getOrCreateNativeTemplateType(strTplId, strArgs(wcharId), type::WString, /*processPool=*/true);
    // TChar-строка — канонический инстанс без пользовательского имени: в C++ отдельного
    // класса для выбираемого семейства нет; адресуется как `std::basic_string<TChar>`.
    z.tcharStringId = z.interner.getOrCreateNativeTemplateType(strTplId, strArgs(tcharId), {}, /*processPool=*/true);
    // Системный символ — алиас широкого (wchar_t), всегда фиксирован.
    z.registrar.registerBuiltinAlias(type::SysChar, wcharId);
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

    // Политики доступа: ПРЕДОБЪЯВЛЕНИЕ (интерфейс) БЕЗ реализации, cppName и include
    // приходят из stdlib/core/mem.src (`AccessMutex = %trust::AccessMutex { };` и т.п.).
    // Признак HasAttrsFlag (markAttrs) - «тип несёт атрибуты» (политика `sync`).
    // ЕДИНЫЙ перечень политик — X-macro `TRUST_ACCESS_POLICY_TABLE` (types/access_policy.hpp):
    // регистрация и capability-таблица строятся из одного источника.
#define TRUST_REGISTER_ACCESS_POLICY(name, data, threadSafe, singleThread) \
    registerBuiltinType(z, type::name, Group::kAccessPolicy, data, {}, /*markAttrs=*/true, TypeClass::kNonTrivial);
    TRUST_ACCESS_POLICY_TABLE(TRUST_REGISTER_ACCESS_POLICY)
#undef TRUST_REGISTER_ACCESS_POLICY
    // Обёртка синхронизированной сильной ссылки (НЕ политика: Data=4 вне диапазона политик 1..3).
    registerBuiltinType(z, type::AccessShared, Group::kAccessPolicy, 4, {}, false, TypeClass::kNonTrivial);
    // Владельцы handle-API ref-kind (`shared`/`weak`): маркеры для .src-реализаций методов
    // ссылочных обёрток (`has_value`/`expired`/`reset`); не номинальные шаблоны (см. REFType.md).
    registerBuiltinType(z, type::SharedHandle, Group::kStructured);
    registerBuiltinType(z, type::WeakHandle, Group::kStructured);

    // Deleter-типы ресурсов: ПРЕДОБЪЯВЛЕНИЕ БЕЗ реализации, cppName/include - из mem.src.
    // Обычный тип-функтор, используемый как аргумент `@[deleter(FreeDeleter)@]` (резолвится через
    // findType; распознавание - isDeleterPolicyType).
    registerBuiltinType(z, type::FreeDeleter, Group::kDeleterPolicy, 1);
    registerBuiltinType(z, type::FileDeleter, Group::kDeleterPolicy, 2);

    // Runtime symbols (целевые факты: C++-символ + заголовки trust-runtime) вынесены в компонент
    // `target` (`target/runtime_symbols.hpp`, единый X-macro источник); ядро типов их не хранит ([target.facts-owner]).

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
    z.registrar.registerNativeTemplate(type::Optional, {}, std::nullopt, /*process_pool=*/true);
    registerBuiltinType(z, type_category::Function, Group::kCallable);
    registerBuiltinType(z, type_category::Closure, Group::kCallable);
    registerBuiltinType(z, type_category::Coroutine, Group::kCallable);
    registerBuiltinType(z, type_category::Generator, Group::kCallable);
    registerBuiltinType(z, type_category::Method, Group::kCallable);
    registerBuiltinType(z, type_category::Delegate, Group::kCallable);
    registerBuiltinType(z, type_category::Class, Group::kClasses);
    registerBuiltinType(z, type_category::Interface, Group::kClasses);
    // Range: `Range<Elem>` — абстрактный native-ШАБЛОН (как `:Vector`/`:Array`). Интерфейс + именованный
    // параметр объявляет builtin/range.src; инстансы — ЕДИНЫЙ `getOrCreateNativeTemplateType`.
    registerBuiltinType(z, type_category::Range, Group::kRanges, 0, {}, false, TypeClass::kNonTrivial, /*templateMarker=*/true);
    registerBuiltinType(z, type_category::Forward, Group::kIterators);
    registerBuiltinType(z, type_category::Bidirectional, Group::kIterators);
    registerBuiltinType(z, type_category::RandomAccess, Group::kIterators);
    registerBuiltinType(z, type_category::Future, Group::kAsync);
    registerBuiltinType(z, type_category::Awaitable, Group::kAsync);
    registerBuiltinType(z, type_category::Thread, Group::kSync);
    registerBuiltinType(z, type_category::Mutex, Group::kSync);
    registerBuiltinType(z, type_category::Condition, Group::kSync);
    // Базовый C++-класс исключений (Group kExceptions): каноническое имя — C++ `std::exception`
    // (как `std::basic_string` у строк); интерфейс и реализацию-алиас C++ задаёт stdlib-модуль
    // `<exception>` (`stdlib/core/stdcpp/exception.src`); `Exception`/`exception` — его алиасы.
    registerBuiltinType(z, type_category::Exception, Group::kExceptions);
    // Отмена асинхронной операции: реализация (`trust::OperationCancelled`) — в async-модуле stdlib.
    registerBuiltinType(z, type::OperationCancelled, Group::kExceptions, 0);
    // TypeInfo: значение рантайм-дескриптора типа (тип значения `:$0` = `typeid(*this)`).
    // ПРЕДОБЪЯВЛЕНИЕ БЕЗ реализации: cppName/include приходят из stdlib/core/builtin/typeinfo.src
    // (`TypeInfo = %trust::RuntimeTypeInfo { };`, заголовок `@trust/type_info.hpp`).
    // `kNativeClass` (Data=0) — конкретная группа нативных классов (как у `%cpp { }`-классов);
    // абстрактная категория `kNative` (Data=0) занята маркером `type_category::Native`.
    registerBuiltinType(z, type::TypeInfo, Group::kNativeClass, 0);
    // MetaInfo: единое значение статической рефлексии (аналог `std::meta::info`). ПРЕДОБЪЯВЛЕНИЕ
    // БЕЗ реализации: cppName/include приходят из stdlib/core/builtin/meta.src
    // (`MetaInfo = %trust::MetaInfo { };`, заголовок `@trust/meta_info.hpp`).
    registerBuiltinType(z, type::MetaInfo, Group::kNativeClass, 0);
    registerBuiltinType(z, type_category::Arithmetics, Group::kArithmetics);
    registerBuiltinType(z, type_category::Native, Group::kNative);

    // Array: ФИКСИРОВАННЫЙ массив (C++ std::array<Elem,N>). Абстрактный builtin-МАРКЕР нативного
    // шаблона (как `std::basic_string`/`std::optional`): интерфейс объявляет `stdcpp/array.src`; инстансы
    // `std::array<Elem,[N]>` создаёт ЕДИНЫЙ `getOrCreateNativeTemplateType` (аргументы: элемент + value-узел размерности).
    registerBuiltinType(z, type::Array, Group::kContainers, 0, {}, false, TypeClass::kNonTrivial, /*templateMarker=*/true);
    // Vector: ДИНАМИЧЕСКИЙ массив (C++ std::vector<Elem>) — абстрактный builtin-МАРКЕР нативного
    // шаблона. Инстансы `std::vector<Elem>` — getOrCreateNativeTemplateType(:std::vector, {Elem}). API (включая рост)
    // объявляет `stdcpp/vector.src`; `:Array` роста не имеет (разные абстрактные шаблоны).
    const TypeId vectorId = registerBuiltinType(z, type::Vector, Group::kContainers, 0, {}, false, TypeClass::kNonTrivial, /*templateMarker=*/true);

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
    // КАНОНИЧЕСКАЯ форма инстанса `Vector` включает ОБЪЯВЛЕННЫЙ дефолт аллокатора
    // (`<Elem, Alloc = :allocator<:Elem>>`) — иначе seed-инстанс (1 аргумент) разошёлся бы с
    // пользовательским `Vector<Int64>` (дефолт-филл до 2 аргументов после загрузки `.src`).
    const TypeId shapeAlloc = z.interner.getOrCreateNativeTemplateType(allocatorTplId, {int64Id});
    const TypeId shapeVec = z.interner.getOrCreateNativeTemplateType(vectorId, {int64Id, shapeAlloc});
    // [call.single-entity-and-axes]: программный core-метод получает синтетическую идентичность (DeclId) — целевое имя
    // `shape` регистрируется в `DeclCppFacts` (seed в Pipeline/тестовом фикстуре).
    EXPECT(builtinTensorShapeDeclId(/*sparse=*/false) != builtinTensorShapeDeclId(/*sparse=*/true) && "builtin tensor shape synthetic DeclId collision");
    z.methods.addMethod(tensorId, "shape^", z.interner.getOrCreateFunctionType(shapeVec, {}), builtinTensorShapeDeclId(/*sparse=*/false), {}, {}, {},
                        Visibility::Public);
    z.methods.addMethod(sparseTensorId, "shape^", z.interner.getOrCreateFunctionType(shapeVec, {}), builtinTensorShapeDeclId(/*sparse=*/true), {}, {}, {},
                        Visibility::Public);
    // Shape-зависимые tensor-методы (`sum`/`matmul`/`reshape`/…): обычные методы абстрактных
    // `:Tensor`/`:SparseTensor` в `MethodTable` ([call.single-resolver]: кандидаты — проекции владельцев, выбор —
    // общий `resolveCall`). Сигнатура зависит от статической формы и аргументов, поэтому запись
    // помечена `signatureDependent` (прототип `Auto(...) -> Auto`); конкретную сигнатуру вычисляет
    // единый вычислитель семантики (`semantic/typer/tensor_method_signature`) в общем method-пути.
    const TypeId autoType = z.read.getType(type_generic::Auto);
    EXPECT(autoType != INVALID_TYPE_ID && "builtin seed: Auto type is required for dependent signatures");
    const TypeId dependentSignature = z.interner.getOrCreateFunctionType(autoType, {}, autoType);
    for (const std::string_view name : builtinTensorMethodNames()) {
        CallableOverload method{dependentSignature, {}, builtinTensorMethodDeclId(name)};
        method.signatureDependent = true;
        method.isConst = true;
        const MethodKey key = methodKeyFromSpelling(std::string(name) + "^");
        z.methods.addMethod(tensorId, key, method);
        z.methods.addMethod(sparseTensorId, key, method);
    }

    // Системные интерфейсы-core: стандартная функциональность на INTRINSIC-операторах языка —
    // ядро знает их как встроенные маркеры. Наличие требования проверяется общим путём
    // (intrinsic-оператор + объявленные операторы/свободные операторы), без перечисления типов.
    // Регистрируются ПОСЛЕДНИМИ, чтобы не сдвигать registry_index ранее зарегистрированных builtin.
    registerBuiltinType(z, type_category::IComparable, Group::kClasses);
    registerBuiltinType(z, type_category::IEquatable, Group::kClasses);

    // `std::span<Elem>` — встроенный нативный шаблон-view (Slice-результат `Array`/строка, C++20).
    // Интерфейс (методы, cppTemplate, include) объявляет `stdcpp/span.src`.
    // Регистрируется ПОСЛЕДНИМ (не сдвигает registry_index ранее зарегистрированных builtin).
    registerBuiltinType(z, type::Span, Group::kContainers, 0, {}, false, TypeClass::kNonTrivial, /*templateMarker=*/true);
}

} // namespace trust
