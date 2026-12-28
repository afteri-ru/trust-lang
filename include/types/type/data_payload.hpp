#pragma once
// Payload-структуры TypeData (простые/функция/шаблон/массив/тензор/член/ссылка/pack/кортеж/enum/variant/native/record/типовой параметр).
// Часть модели данных типов: самостоятельным контрактом НЕ является (umbrella —
// types/type_data.hpp). Набор include повторяет umbrella, чтобы часть компилировалась
// независимо от порядка включения.

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#include "attrs/attr.hpp"
#include "location/decl_id.hpp"
#include "location/location.hpp"
#include "location/module_index.hpp"
#include "types/call/callable_info.hpp"
#include "types/group.hpp"
#include "types/type/ref_type.hpp"
#include "types/type_id.hpp"
#include "types/visibility.hpp"

namespace trust {

// 1. Простой тип (примитив/алиас) - дополнительных данных не нужно
struct SimpleTypeData {};

// 2. Функция / прототип вызова: return + параметры + variadic type
struct FunctionTypeData {
    // Все TypeId-поля — identity (getUnqualifiedType): occurrence-квалификаторы (const/inferred)
    // принадлежат QualType и не входят в функциональный тип.
    TypeId returnType;
    std::vector<TypeId> paramTypes;
    TypeId variadicType{INVALID_TYPE_ID}; // INVALID = не variadic,
                                          // AnyId = variadic с любым типом,
                                          // иначе = variadic только этого типа
    // Типовой пакет параметров (`f<T...>(xs: T...)`): pattern (обычно TemplateParam T).
    // INVALID - пакета нет. Отдельное поле, чтобы существующие потребители paramTypes
    // (перегрузка/методы/кодоген) не видели PackExpansion как конкретный тип.
    TypeId paramPackType{INVALID_TYPE_ID};
    // Позиция пакета: 0 = нет пакета, 1 = trailing (единственная поддерживаемая форма).
    uint8_t paramPackPosition{0};
};

// 2b. Тип ЗАМЫКАНИЯ (лямбда): НОМИНАЛЬНЫЙ тип, как closure class в C++. `signature` — сигнатура
// call-оператора (для generic-лямбды содержит TemplateParam-ВХОЖДЕНИЯ — шаблонный operator());
// `nominal` — устойчивая идентичность лямбды (`DeclId`), различающая даже одинаковые по форме
// замыкания. Захваты — факт AST (в тип не входят, как поля closure-класса не входят в его
// идентичность сверх уникальности класса).
struct ClosureTypeData {
    TypeId signature{INVALID_TYPE_ID};
    uint64_t nominal{0};

    friend bool operator==(const ClosureTypeData&, const ClosureTypeData&) = default;
};

// 3. Контейнеры Array/Vector/Range — абстрактные native-шаблоны `:Array`/`:Vector`/`:Range`
//    (NativeTemplateTypeData); инстансы — ЕДИНЫЙ getOrCreateNativeTemplateType
//    (аргументы: элемент [+ value-узел размерности]).

// 4a. Тензор: тип элемента + статическая форма (пусто = динамическая/неизвестная).
// Вид хранения (dense/sparse) закодирован в Data TypeKind (1 = dense, 2 = sparse), поэтому
// отдельного поля нет - единственный источник истины.
struct TensorTypeData {
    TypeId elementType;
    std::vector<uint64_t> shape;
};

// 5. Указатель на член структуры
struct MemberPointerTypeData {
    TypeId classType;  // класс/структура
    TypeId memberType; // тип члена
};

// 6. Ссылочный/указательный составной тип (вложенность). Первая ссылка на тип без
//    признака - fast-path бит (withRefType); ссылка на уже ссылочный тип (вложенность,
//    например shared<ptr<Int32>>) - узел с pointeeType-ребёнком. Вид ссылки несёт
//    сам TypeKind (RefType узла), pointeeType - тип, на который ссылаются.
//    deleterType - deleter внешнего ресурса (`@[deleter(D)@]`), только для unique
//    (`std::unique_ptr<T,D>`: D - часть типа, узел интернируется с D в детях). Для прочих
//    видов остаётся INVALID_TYPE_ID (для shared D стирается и в тип не входит).
//    accessPolicyType - РЕАЛЬНЫЙ тип политики доступа (Group::kAccessPolicy) для
//    guarded shared/weak (`@[reftype("shared"/"weak", <Policy>)@]` -> trust::AccessShared<T,Policy>`/`Weak<...>`).
//    Часть ТИПА: входит в children/TypeKey (`shared<T,P1> != shared<T,P2>`). Иначе INVALID_TYPE_ID.
//    implType - класс реализации механизма доступа (3-й аргумент `@[reftype("<kind>", <policy>, <impl>)@]`):
//    механизм поверх политики-семантики. Часть ТИПА: входит в children/TypeKey
//    (`shared<T,P,I1> != shared<T,P,I2>`). Иначе INVALID_TYPE_ID.
//    `shared`/`weak`/`unique` лоуэрятся в стандартные типы C++ (`std::shared_ptr`/`std::weak_ptr`/
//    `std::unique_ptr`); guarded-вариант задаёт accessPolicy. Доступ к осям — через
//    `types/type/ref_modifiers.hpp`.
struct RefTypeData {
    TypeId pointeeType;                        // тип, на который ссылается этот узел
    TypeId deleterType = INVALID_TYPE_ID;      // deleter ресурса (только unique; иначе INVALID)
    TypeId accessPolicyType = INVALID_TYPE_ID; // политика доступа (shared/weak); иначе INVALID
    TypeId implType = INVALID_TYPE_ID;         // класс реализации механизма доступа; иначе INVALID
};

// 7. Pack expansion (variadic template параметры)
struct PackExpansionTypeData {
    TypeId pattern; // тип, который повторяется
};

// Tuple/Enum/Variant: синтаксическая форма членов — в AST (DictLiteralNode.m_body); здесь —
// канонические семантические данные (разрешённые TypeId, вычисленные значения Enum). Живут в
// реестре, а не в AST: реестр интернирован/иммутабелен и переживает границу модуля, AST —
// пер-файловый, мутабельный вход семантики. Чтение члена — напрямую из ElementMember.

// 8. Кортеж (структурный тип): упорядоченные элементы (имя, тип). Имя "" - позиционный
// элемент. Имена входят в структурную идентичность (см. getOrCreateTupleType / TypeKeyChild::name).
// Значения-выражения элементов - в AST (dict.m_body), как у Dict; здесь только разрешённый тип.
// `type` - ОБЪЯВЛЕННЫЙ тип элемента/поля: QualType (identity + const/inferred), поэтому
// квалификатор объявленного члена (например `x:Int32^`) доезжает до типизации доступа и
// кодогенерации. Identity-проекция - `type.getTypeId()`; в TypeKey входит только она
// (квалификаторы не являются частью ключа интернирования).
struct TupleElementData {
    std::string name;
    QualType type;
    /// C++-доступ ЧЛЕНА класса (`class`/`struct` тела класса; Public по умолчанию). Для
    /// структурных кортежей/словарей/проекций всегда Public. Ставит семантика из
    /// `AstNodeBase::visibility` объявления поля; читает проверка доступа.
    Visibility access{Visibility::Public};
    /// Ключ связи формы с ОБЪЯВЛЕНИЕМ поля ([fact.no-ordinal-coupling]/[identity.declaration-determinism]): `DeclId` члена AST. Ставит семантика при
    /// `defineRecord`; связывает запись формы с членом дерева ПО КЛЮЧУ, а не по индексу.
    /// Невалиден у структурных кортежей/словарей (у них объявления-члена нет).
    DeclId declId{};
};
struct TupleTypeData {
    std::vector<TupleElementData> elements;
};

// 8b. Диапазон `Range<Elem>` — ИНСТАНС абстрактного native-шаблона `:Range` (NativeTemplateTypeData),
// интернируемый по (templateOf=:Range, args=[Elem]); элемент читается из args[0] (единый механизм
// нативных шаблонов, как Vector/Array). Методы Range объявлены ОДИН раз на абстрактном `:Range`
// (именованный параметр `Elem`) и подставляются при резолве для конкретного `Range<Elem>`.

// 9. Типобезопасное перечисление (enum): единый тип значений + упорядоченный список членов.
//    valueType - тип значений членов (может быть нечисловым, напр. std::string); члены хранятся в
//    порядке объявления (порядок = ordinal). Универсальное имя типа значений - вложенный алиас
//    `Color.Value` (аналог underlying_type). Члены - static constexpr константы типа enum;
//    вся работа с enum идёт ТОЛЬКО через имя типа (см. MEMORY.md, осознанное решение).
//    В отличие от Variant/Dict/Tuple, значение члена Enum - ВЫЧИСЛЯЕМЫЙ скаляр (автоинкремент/
//    ординал/единый тип значений), он не привязан к AST-выражению и нормализуется сюда
//    (EnumMemberData.value). Синтаксическая форма членов - DictLiteralNode.m_body (см. принцип
//    выше, раздел 8). Реестр хранит тип значений и вычисленные значения; AST - только вход.
struct EnumMemberData {
    std::string name;  // имя члена (e.g. "RED")
    std::string value; // вычисленное значение члена (текст литерала/автоинкремент); пусто = нет значения
};
struct EnumTypeData {
    TypeId valueType;                    // тип значений членов (Color.Value)
    std::vector<EnumMemberData> members; // члены в порядке объявления (ordinal)
    /// Заданный C-тег (владелец — здесь, [fact.owner]); пусто — тег берётся codec-ом от trust-имени.
    /// Допустим только для C-представления (целочисленный valueType); представление — производный
    /// факт `enumRepresentationOf`, не хранится.
    std::string cppName;

    /// Член enum по имени (nullptr — нет). ЕДИНЫЙ поиск члена (семантика и кодоген).
    [[nodiscard]] const EnumMemberData* findMember(std::string_view name) const noexcept {
        for (const EnumMemberData& member : members) {
            if (std::string_view(member.name) == name) {
                return &member;
            }
        }
        return nullptr;
    }
};

// 10. Гетерогенный вариант (Variant → std::variant): значение держит ровно одну АЛЬТЕРНАТИВУ, а член
//    МОЖЕТ нести payload. Член СО значением (`name[=value]`) — константа-член уровня типа (тип из
//    аннотации/значения/ординала). Член БЕЗ значения — АЛЬТЕРНАТИВА значения (payload-тип — в `type`,
//    INVALID = bare). Разрешённые типы членов и ВЫЧИСЛЕННЫЕ значения констант-членов хранятся в
//    реестре — единственном владельце ([fact.owner]); AST-узел значения (`ElementMember::m_value`) — исходная
//    проекция, читается кодеком `memberValueCpp`.
struct VariantMemberData {
    std::string name;             // имя члена (e.g. "RED")
    TypeId type{INVALID_TYPE_ID}; // тип payload альтернативы ИЛИ тип значения константы-члена (INVALID = bare)
    /// true — член-АЛЬТЕРНАТИВА значения (`name` без `=value`): задаёт ветвь `std::variant`, payload-тип
    /// в `type` (INVALID = альтернатива без payload). false — член-константа (`name[=value]`).
    bool alternative{false};
    /// ВЫЧИСЛЕННОЕ/литеральное значение константы-члена (собственный владелец — реестр). Пусто у
    /// члена-альтернативы и у нелитерального значения (последнее диагностирует кодоген).
    std::string value;
};
struct VariantTypeData {
    std::vector<VariantMemberData> members; // члены в порядке объявления

    /// Член варианта по имени (nullptr — нет). ЕДИНЫЙ поиск члена (семантика и кодоген).
    [[nodiscard]] const VariantMemberData* findMember(std::string_view name) const noexcept {
        for (const VariantMemberData& member : members) {
            if (std::string_view(member.name) == name) {
                return &member;
            }
        }
        return nullptr;
    }

    /// Индекс АЛЬТЕРНАТИВЫ-члена по имени (= позиция в `members`/`std::variant`); nullopt — члена
    /// нет ЛИБО это константа-член (`alternative == false`). ЕДИНЫЙ источник индекса альтернативы.
    [[nodiscard]] std::optional<int64_t> alternativeIndexOf(std::string_view name) const noexcept {
        for (std::size_t i = 0; i < members.size(); ++i) {
            if (std::string_view(members[i].name) == name) {
                return members[i].alternative ? std::optional<int64_t>(static_cast<int64_t>(i)) : std::nullopt;
            }
        }
        return std::nullopt;
    }
};

// 11. Пользовательский нативный шаблон-тип (объявление `<T> %std::vector() := ...;` и его
//     инстанциация `vector<Int32>`). Идентичность — языковая: абстрактный шаблон (`templateOf`) +
//     аргументы (в порядке объявления). C++-имя шаблона ("std::vector") — целевой факт
//     (`CppTypeFacts`), в identity НЕ входит ([target.facts-owner]). `args` — единый упорядоченный контейнер:
//     типовой аргумент — `TypeId` типа, value-аргумент (`array<Int32, 4>`) — `TypeId`
//     узла-значения (`TemplateValueTypeData`). Абстрактный шаблон (объявление) —
//     `templateOf == INVALID` и `args` пуст; конкретная инстанциация — валидный `templateOf`.
struct NativeTemplateTypeData {
    // Идентичность нативного шаблона — ЯЗЫКОВОЙ ключ: абстрактный шаблон (`templateOf`) + аргументы.
    // C++-имя шаблона (`cppTemplate`) — целевой факт (`CppTypeFacts`), в identity НЕ входит
    // ([target.facts-owner], §4 ARCHITECTURE.md). `INVALID_TYPE_ID` — сам абстрактный шаблон (маркер `args.empty()`).
    TypeId templateOf{INVALID_TYPE_ID}; // абстрактный нативный шаблон; INVALID — этот узел и есть шаблон
    // Аргументы в ПОРЯДКЕ объявления (единый container, [fact.no-ordinal-coupling]): типовой аргумент — TypeId самого типа;
    // value-аргумент (`array<Int32, 4>`) — TypeId УЗЛА-ЗНАЧЕНИЯ (`TemplateValueTypeData`). Пусто =
    // абстрактный шаблон.
    std::vector<TypeId> args;
};

// 11b. УЗЕЛ-ЗНАЧЕНИЕ аргумента шаблона: compile-time VALUE (аналог `std::integral_constant<T,V>`).
//     Используется там, где аргумент нативного шаблона — значение, а не тип (`%std::array<T, N>`,
//     инстанс `Arr<Int32, 4>`). Идентичность — КАНОНИЧЕСКИЙ текст значения (`literal`, готовый к
//     C++-рендеру): разные значения → разные инстансы (`Arr<Int32,4> != Arr<Int32,5>`). Тип значения
//     параметра известен из объявления шаблона и в identity аргумента не входит (аргумент — значение,
//     а не типизированный факт; ср. `EnumMemberData::value`). Собственных type-детей нет.
struct TemplateValueTypeData {
    std::string literal; // канонический C++-текст значения (напр. "4", "true", "'x'")
};

// 12. Forward-объявление НАТИВНОГО класса (`String ::= %std::string { ... };`) - тип, отображаемый
//     на существующее C++-имя (cppName). Класс определён в C++-заголовке (инклуд из @[include@],
//     хранится в `CppTypeFacts`); C++-struct НЕ генерируется. Члены-интерфейс (методы/поля/
//     конструкторы/статич-члены) - в TypeDescriptor::methods (как у встроенных типов). trust-имя
//     класса - в TypeDescriptor::name; отображается на cppName при использовании типа.
struct NativeClassTypeData {
    // Целевые C++-факты (cppName/include/libs) нативного класса — в `CppTypeFacts` (компонент `target`).
    // Здесь только маркер вида данных: C++-struct НЕ генерируется, класс определён в заголовке.
};

// 13. Пользовательский структурный тип (`Name ::= :Struct{...}` / `Name ::= :Class{...}`) -
//     единый record-тип для Struct и Class. Различаются ТОЛЬКО группой TypeKind
//     (Group::kStructs => POD + static_assert; Group::kClassDefs => Class); данные одинаковы.
//     Поля хранятся здесь (разрешённый тип поля - QualType, чтобы сохранялся `const`);
//     методы - в TypeDescriptor::methods; базовые классы (наследование) -
//     TypeDescriptor::baseClasses. C++-имя - манглинг trust-имени (nameToCpp), struct
//     эмитится провайдером-кодогенератором.
struct RecordTypeData {
    RecordTypeData(std::vector<TupleElementData> declaredFields, std::vector<TypeId> declaredTemplateParams = {}, TypeId instanceOfTemplate = INVALID_TYPE_ID,
                   std::vector<TypeId> instanceArgs = {})
    : fields(std::move(declaredFields))
    , templateParams(std::move(declaredTemplateParams))
    , templateOf(instanceOfTemplate)
    , templateArgs(std::move(instanceArgs)) {}

  private:
    /// Хранилище формы: читается ТОЛЬКО аксессорами владельца (`TypeStore::fieldsOf`/`basesOf`/
    /// `templateParamsOf`/`instanceOf`) снаружи `types` и `RecordTypeAccess` внутри зоны ([types.owner-of-form]/[fact.owner]).
    friend struct RecordTypeAccess;

    std::vector<TupleElementData> fields; // поля в порядке объявления
    // Типовые параметры абстрактного шаблон-класса (`<T> :Box ::= :Class{...}`); пусто - НЕ шаблон.
    std::vector<TypeId> templateParams;
    // Инстанциация шаблон-класса: ссылка на абстрактный шаблон + типовые аргументы.
    // templateOf == INVALID_TYPE_ID - обычный record ИЛИ сам абстрактный шаблон (не инстанциация).
    TypeId templateOf{INVALID_TYPE_ID};
    std::vector<TypeId> templateArgs;
};

// 14. Идентификатор типового параметра пользовательского шаблона (`<T>`/`<T,U>` у record-шаблона).
//     Различает параметры по (владелец-шаблон, имя, позиция): поля/методы абстрактного шаблона несут
//     эти типы, при инстанциации они подставляются конкретными аргументами (getOrCreateRecordTemplateInstance).
//     `owner` — TypeId владельца-шаблона (record/класс; INVALID = не-scoped, напр. generic-функция);
//     `depth`/`index` — позиция по C++-модели TemplateTypeParmDecl. Имя ВХОДИТ в identity (кладётся в
//     `TypeKeyChild::name`) — для generic-функций (owner=INVALID) оно ЕДИНСТВЕННЫЙ дифференциатор;
//     identity = kind + child(anchor) + name(TypeKeyChild::name) + TemplateParamTag{owner, depth, index, bound}.
struct TemplateParamTypeData {
    std::string name;              // имя типового параметра (T/U/…): ВХОДИТ в identity через TypeKeyChild::name
    TypeId owner{INVALID_TYPE_ID}; // владелец-шаблон; INVALID = не-scoped (интернируется по имени)
    uint32_t depth{0};             // глубина вложенных шаблонов (C++-модель)
    uint32_t index{0};             // позиция в списке параметров своего шаблона (C++-модель)
    // ГРАНИЦА `T:Bound` (bound) — тип-набор (TypeSetTypeData), задающий ДОПУСТИМОЕ МНОЖЕСТВО типов
    // параметра (не только сужение: внутри границы `+` расширяет множество, `-` сужает); INVALID = без
    // границы. Входит в identity параметра (StructuralTag::TemplateParamTag): `<T:Integer>` и `<T>` —
    // РАЗНЫЕ типы. Граница НЕ является структурным ребёнком параметра (не участвует в
    // forEachTypeChild/подстановке) — только в теге идентичности.
    TypeId bound{INVALID_TYPE_ID};
};

// 15. Набор допустимых типов (`Name ::= :A + :B - C;` / inline `:(:A + :B)`).
//     Идентичность — по СОСТАВУ набора (упорядоченные члены + разбиение по веткам в
//     StructuralTag::TypeSetShapeTag), а НЕ по имени: именованный набор и эквивалентный inline-набор
//     дают ОДИН TypeId (члены уже разрешены в TypeId анализатором). Имя объявления — только диагностика.
/// Отношение ветки набора к кандидату: ЧТО именно проверяется при членстве `X ∈ branch`.
/// Входит в identity набора (`TypeSetShapeTag::branchRelations`): `<T ~~ IView>` и `<T:IView>` —
/// РАЗНЫЕ параметры, потому что это разные предикаты.
enum class BoundRelation : std::uint8_t {
    /// `: X` / `~ X` / `<~ X`... номинал — `:`/`~`: номинальное наследование/подтип: `X <: head`.
    kNominal = 0,
    /// `~~ X` / `~~ ( … )` — структурная по ПОЛЯМ: у кандидата есть все поля образца.
    kFields = 1,
    /// `<~ X` — структурная по МЕТОДАМ (интерфейс, нестрогая): все методы образца (совместимые).
    kIfaceLoose = 2,
    /// `<~~ X` — структурная по МЕТОДАМ (интерфейс, строгая): ровно методы образца.
    kIfaceStrict = 3,
};

/// ДЕКЛАРАТИВНОЕ УСЛОВИЕ ТЕЛА record-шаблона ([type-param.bound-single-clause]): `@[comptime@] <name> := <операнд-параметр> <op> <образец>`.
/// Кандидат (`candidate` — типовой параметр шаблона) обязан удовлетворять отношению `relation` с
/// образцом `pattern`; проверяется при ИНСТАНЦИРОВАНИИ единым вычислителем отношений (тело шаблона
/// анализируется ОДИН раз с абстрактным параметром, поэтому условие хранится и пересчитывается).
struct TemplateCondition {
    BoundRelation relation{BoundRelation::kNominal};
    TypeId candidate{INVALID_TYPE_ID}; ///< типовой параметр шаблона (заменяется аргументом)
    TypeId pattern{INVALID_TYPE_ID};   ///< образец требования
};

/// Структурное (не номинальное) отношение ветки: поля или интерфейс (методы).
constexpr bool isStructuralRelation(BoundRelation r) noexcept {
    return r != BoundRelation::kNominal;
}

struct TypeSetBranchData {
    TypeId root{INVALID_TYPE_ID}; // начальный тип/образец ветки
    std::vector<TypeId> excluded; // исключённые (через '-') типы ветки
    /// Предикат членства ветки. По умолчанию — номинальный (`X <: root`).
    BoundRelation relation{BoundRelation::kNominal};
    /// КОНЪЮНКЦИЯ проверок (группа `op (X, Y, …)`): кандидат обязан удовлетворить `root` И все
    /// `conjuncts` ТЕМ ЖЕ `relation`. Пусто — обычная (одиночная) ветка. Входит в identity
    /// (`TypeSetShapeTag::branchConjunctCounts`): `<~(:A,:B)>` и `<~(:A)>` — разные параметры ([fact.owner]/[fact.identity]).
    std::vector<TypeId> conjuncts;

    friend bool operator==(const TypeSetBranchData&, const TypeSetBranchData&) = default;
};

struct TypeSetTypeData {
    // Ветки в КАНОНИЧЕСКОМ порядке (сортировка по identity-коду головного типа и отношению;
    // исключения внутри ветки отсортированы и дедуплицированы): порядок записи в identity НЕ входит.
    std::vector<TypeSetBranchData> branches;
};

// 16. ТРЕБОВАНИЕ к членам (литеральный структурный образец образца `~~( … )`): список требований,
//     которые кандидат обязан предоставить. Поле и метод — РАЗНЫЕ сущности утиного сравнения, поэтому
//     ВИД члена входит в identity: `(f)` (поле) и `(f())` (метод) — разные требования. Идентичность —
//     по составу в КАНОНИЧЕСКОМ порядке; порядок записи в исходнике на identity не влияет.
enum class MemberRequirementKind : std::uint8_t {
    kField = 0,  // поле: наличие; при заданном `type` — ещё и точный тип поля
    kMethod = 1, // метод: наличие ме́тода с совместимой формой сигнатуры (`type` = FunctionTypeData)
};

/// Одно требование к члену. `type` = INVALID только для поля «только наличие»; для метода всегда
/// сигнатура (FunctionTypeData), иначе требование бессмысленно.
struct MemberRequirementTag {
    MemberRequirementKind kind{MemberRequirementKind::kField};
    std::string name;
    TypeId type{INVALID_TYPE_ID};
    /// CV/static-флаги МЕТОДА (владелец факта — `MethodKey`): входят в identity требования
    /// (`(f^)` — константный метод — это НЕ то же, что `(f)`). У поля всегда false.
    bool isConst = false;
    bool isStatic = false;

    friend bool operator==(const MemberRequirementTag&, const MemberRequirementTag&) = default;
};

/// Identity требования = ровно этот набор (типизированный тег; TypeId членов — в теге, как у
/// `TemplateParamTag::bound`: требования не подставляются generic-контекстом).
struct RequirementShapeTag {
    std::vector<MemberRequirementTag> members; // КАНОНИЧЕСКИЙ порядок

    friend bool operator==(const RequirementShapeTag&, const RequirementShapeTag&) = default;
};

struct RequirementTypeData {
    RequirementShapeTag shape;
};

} // namespace trust
