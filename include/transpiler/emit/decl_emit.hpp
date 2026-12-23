#pragma once

// Компонент кодогенерации: DeclEmitter. Разделяет CppEmitContext с драйвером CppTranspiler;
// рекурсия/вызовы других компонентов идут через драйвер (friend).

#include "transpiler/emit/emit_ctx.hpp"
#include "transpiler/emit/emit_common.hpp"
#include "ast/ast_nodes.hpp"
#include "location/decl_id.hpp"
#include "location/location.hpp"
#include "types/type_id.hpp"
#include "target/runtime_symbols.hpp"
#include "types/intrinsics.hpp"
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace trust {

class CppTranspiler;

/// Спецификация C++-класса для ЕДИНОЙ эмиссии (`DeclEmitter::emitCppClass`). Пользовательский
/// Record (Struct/Class) и обёртка/генерируемый builtin-класс различаются ТОЛЬКО этими данными:
/// ключевым словом, namespace-сегментами, базами, прологом и источником полей/членов.
struct CppClassSpec {
    std::string_view keyword;            ///< "struct" (record) | "class" (обёртка/builtin)
    std::string templateHeader;          ///< "" либо "template <...>\n"
    std::vector<std::string> namespaces; ///< namespace-сегменты C++-имени (обёртка); record — пусто
    std::string attributePrefix;         ///< стандартные/GNU-атрибуты типа (после ключевого слова)
    std::string className;               ///< локальное C++-имя класса
    std::vector<CppBase> bases;
    std::string preamble;          ///< после `{\n` (обёртка: `public:` + using/ctor); "" для record
    bool emitMethods = true;       ///< эмитить методы (обёртка без собственных членов — false)
    bool recordIsTemplate = false; ///< влияет на «тело обязано быть в заголовке»
    /// Тела методов эмитятся OUT-OF-LINE (не в теле класса): владелец с вложенными типами —
    /// определение типа и `std::formatter` эмитятся ПОСЛЕ класса, inline-тело их не видит.
    bool bodiesOutOfLine = false;
    /// ОПРЕДЕЛЕНИЯ вложенных типов (`struct Type { … };`) — вставляются в НАЧАЛО тела класса (hoist):
    /// поле/возврат вложенного типа обязан видеть ПОЛНЫЙ тип независимо от порядка объявления.
    std::vector<std::string> nestedTypeBodies;
    std::string_view ownerTrustName; ///< trust-имя record-типа (диагностики методов)
    std::vector<AstNodePtr> members; ///< члены тела в порядке объявления (поле VarDecl/метод FuncDecl)
    /// Поля record из РЕЕСТРА (форма): ОДИН контейнер записей, ключ — `DeclId` объявления поля
    /// ([fact.no-ordinal-coupling]: связь «член AST ↔ поле формы» по ключу, не по индексу). Пусто у обёртки.
    struct CppFieldSpec {
        DeclId declId;         ///< ключ: id члена AST (поле формы)
        std::string cppType;   ///< C++-тип поля
        std::string trustName; ///< trust-имя поля
    };
    std::vector<CppFieldSpec> fields;
    bool podStruct = false;    ///< Struct: поля без NSDMI (POD); Class/обёртка — NSDMI из инициализатора
    std::string trailer;       ///< после `};\n` (POD-assert Struct)
    bool isFinal = false;      ///< `@[final@]` на типе: C++ `final` после имени класса
    MapperRange typeNameRange; ///< диапазон имени типа (mapping); может быть invalid
};

/// Тело free-функции обязано быть в заголовке модуля: generic (C++ template) или
/// `@[comptime@]` (определение нужно в TU использования).
[[nodiscard]] bool bodyMustBeInModuleHeader(const FuncDecl& func, const AttrPool& attrs);

/// C++-имя типа при эмиссии ОПРЕДЕЛЕНИЯ enum/variant (единый генератор для типа ВЕРХНЕГО уровня и
/// ВЛОЖЕННОГО в тело класса `:Type ::= …;`). Проекции одного типа:
///   `header`    — имя в `struct <header> : …` (верхний уровень — короткое; вложенный — `Owner::Type`);
///   `self`      — injected-имя ВНУТРИ тела (база CRTP, `using`, объявления членов) — короткое;
///   `qualified` — полное имя для out-of-class определений членов;
///   `display`   — trust-имя для диагностик.
struct CppDefName {
    std::string header;
    std::string self;
    std::string qualified;
    std::string display;
};

/// Части эмиссии ВЛОЖЕННЫХ типов тела класса (`:Type ::= …;`):
///   `bodies`   — определения (`struct Type { … };`) вставляются в НАЧАЛО тела владельца (hoist);
///   `trailing` — out-of-class определения членов (ПОСЛЕ владельца).
struct NestedTypeEmit {
    std::vector<std::string> bodies;
    std::string trailing;
};

/// Контекст владельца для построения вложенных типов: полное C++-имя (с аргументами шаблона) и
/// шапка `template <...>` — нужны для out-of-class кода (квалификация `Owner<T>::Type::` и
/// template-префикс). Верхний уровень выводит его из самого record; рекурсия (вложенный record)
/// передаёт явно.
struct NestedOwnerContext {
    std::string qualified;      ///< полное C++-имя владельца (с аргументами шаблона)
    bool isTemplate = false;    ///< владелец — C++ template
    std::string templateHeader; ///< "template <...>\n" (пусто, если не шаблон)
};

class DeclEmitter {
  public:
    explicit DeclEmitter(CppEmitContext& ectx, CppTranspiler& driver)
    : m_ectx(ectx)
    , m_driver(driver) {}
    void generateVarDeclToFile(const VarDecl& var_node, MapperFile output_idx);
    void generateTypeDeclToFile(const Binary& binary_node, MapperFile output_idx);
    void emitEnumStruct(std::string_view enum_trust, const DictLiteralNode& dict, TypeId enum_id, MapperFile output_idx, MapperRange typeNameRange,
                        std::string_view attributePrefix = {});
    /// Части определения член-содержащего типа (enum/variant): `body` — само определение, `trailing` —
    /// out-of-class определения членов. `ok=false` — ошибка уже диагностирована.
    struct StructEmitParts {
        std::string body;
        std::string trailing;
        std::uint32_t nameOffset = 0;
        bool ok = false;
    };
    /// ЕДИНЫЕ генераторы определения enum/variant. `name` несёт все проекции C++-имени типа
    /// (`CppDefName`) — верхний уровень и вложенный в тело класса. `mapNames` — писать ли source-map.
    [[nodiscard]] StructEmitParts buildEnumStruct(const CppDefName& name, const DictLiteralNode& dict, TypeId enum_id, MapperFile output_idx,
                                                  std::string_view attributePrefix, bool mapNames);
    [[nodiscard]] StructEmitParts buildVariantStruct(const CppDefName& name, const DictLiteralNode& dict, TypeId variant_id, MapperFile output_idx,
                                                     std::string_view attributePrefix, bool mapNames);
    /// Вложенные типы тела класса (`:Type ::= …;`): ИСТИННОЕ вложение C++ — определение
    /// `struct Type { … };` вставляется в НАЧАЛО тела владельца (hoist), out-of-class определения
    /// членов — ПОСЛЕ владельца. Методы владельца выносятся out-of-line
    /// (см. `emitRecordDecl`). `:Enum`/`:Variant` поддержаны; record/класс — явная диагностика.
    [[nodiscard]] NestedTypeEmit buildNestedTypes(const RecordDecl& rec, MapperFile output_idx, const NestedOwnerContext* owner = nullptr);
    /// Определение ВЛОЖЕННОГО record/класса как части эмиссии владельца: тело (`struct Inner { … };`)
    /// и out-of-class член-определения (методы `Owner[<T>]::Inner::m`). `nestedQualified` — полное
    /// C++-имя вложенного типа; при шаблон-владельце out-of-class код получает `template<...>`-шапку.
    [[nodiscard]] StructEmitParts buildNestedRecord(const RecordDecl& nrec, TypeId nid, std::string_view nestedShort, std::string_view nestedQualified,
                                                    bool outerIsTemplate, std::string_view outerTemplateHeader, MapperFile output_idx);
    /// Эмиссия C-ABI-перечисления: `enum <tag> : <integral> { MEMBER = value, ... };` (unscoped, фикс. underlying).
    void emitCEnum(std::string_view enum_trust, const DictLiteralNode& dict, TypeId enum_id, MapperFile output_idx, MapperRange typeNameRange,
                   std::string_view attributePrefix = {});
    void emitVariantStruct(std::string_view variant_trust, const DictLiteralNode& dict, TypeId variant_id, MapperFile output_idx, MapperRange typeNameRange,
                           std::string_view attributePrefix = {});
    /// Эмиссия пользовательского Record-типа (Struct/Class): `struct Name [: public Base...] { ... };`.
    /// Struct (Group::kStructs) дополнительно получает static_assert POD.
    void emitRecordDecl(const RecordDecl& rec, TypeId rec_id, MapperFile output_idx, MapperRange typeNameRange);
    /// Эмиссия класса-обёртки нативного класса (под (B)): `class Name : public Base { ... };`.
    /// Обёртка — только когда trust-имя класса ОТЛИЧАЕТСЯ от RHS (`MyStr ::= %std::string`); при
    /// совпадении (`CountDel ::= %CountDel`) класс определён в C++-заголовке (ничего не эмитится).
    void emitNativeClassWrapper(const Binary& typeDecl, const ClassDecl& cls, MapperFile output_idx);
    /// Тела методов типа, ОПУБЛИКОВАННОГО заголовком модуля: заголовок содержит только прототипы,
    /// поэтому out-of-line определения (`Owner::name`) эмитятся в исполняющем артефакте (`.cppt`).
    /// Не вызывается в forward-режиме (эмиссия самого заголовка).
    void emitPublishedRecordMembers(const Binary& typeDecl);
    /// Out-of-class определения статических ДАННЫХ нативного класса-алиаса
    /// (`<C++-имя владельца>::<member> = init;`): заголовок владельца только объявляет член,
    /// определение обязано быть в исполняющем артефакте (`.cppt`). Только статические поля с
    /// инициализатором; владелец — полное C++-имя типа (`TypeId`).
    void emitNativeStaticDataMembers(const std::vector<AstNodePtr>& members, TypeId ownerTypeId, const std::optional<std::vector<AstNodePtr>>& templateParams,
                                     MapperFile output_idx);
    void mapDeclaredName(MapperFile output_idx, MapperRange trustRange, uint32_t prefixLen, std::string_view name, std::string_view cppName);
    /// Декларация члена Enum/Variant `    static const <memberCpp> c_NAME;` в буфер + name-маппинг
    /// (hover). ЕДИНАЯ точка для обоих: C++-тип и trust-имя — из реестра, диапазон — из AST-элемента.
    void emitStaticConstMember(std::string& out, MapperFile output_idx, std::string_view memberCpp, std::string_view trustName, const DictElement& element,
                               bool mapName = true);
    /// `isMember` — сигнатура члена (влияет на dummy-параметр postfix-оператора);
    /// `memberOwner` — C++-имя владельца для OUT-OF-LINE определения (`Owner::name`, пусто —
    /// объявление в своей области); `suppressDefaults` — не повторять default-аргументы
    /// (они уже выведены в прототипе заголовка; повтор в определении запрещён C++).
    /// `qualifyMember` — определение эмитится ВНЕ тела класса и потому обязано квалифицироваться
    /// именем владельца (в т.ч. конструктор: `Owner::Owner`, а не `Owner`).
    void generateFuncDeclToFile(const FuncDecl& func_node, MapperFile output_idx, bool isMember = false, std::string_view memberOwner = {},
                                bool suppressDefaults = false, bool qualifyMember = false);
    /// ` requires (...)` для типовых параметров объявления — ГЕНЕРИРУЕТСЯ из границы параметра
    /// (второй проверяющий: C++ перепроверяет контракт trust при инстанцировании). Пустая строка —
    /// ограничение невыразимо в C++ (проверка остаётся в trust; ложных отказов быть не должно):
    /// покрыты номинальная граница класса/записи (`std::derived_from`) и структурная (`~~`: поля и
    /// методы образца), их объединение и исключения; числовые цепочки набора не выражаются.
    [[nodiscard]] std::string templateRequiresClause(const std::optional<std::vector<AstNodePtr>>& binders, MapperRange range);
    /// Лямбда-выражение `[captures](params):Ret { body }` как ЗНАЧЕНИЕ: C++ `[c_x](...) -> Ret { ... }`.
    /// НЕ top-level функция - эмитится в позиции выражения (инициализатор/аргумент/немедленный вызов).
    void emitLambdaExpr(const FuncDecl& func_node);
    /// Определения именованных closure-классов (`trust_lambda_<DeclId>`) для generic-лямбд,
    /// входящих в `owner` (тело функции / инициализатор). Пост-порядок: вложенные — раньше внешних.
    /// Генерируемый C++ не использует `auto`: тип замыкания определён анализатором.
    void emitGenericLambdaFunctors(const AstNodeBase& owner, MapperFile output_idx);
    void visit_ModuleDecl(const ModuleNode& n);
    /// Тело модульного юнита (символы — в их trust-namespace; entry/embed — вне областей).
    void emitModuleBodyIsolated(const ModuleNode& n, MapperFile out);
    void emitModuleImportDecls(const ModuleNode& n);
    /// Имя-зависимые факты (native-адрес, защита стека) экспорт-набора импортируемого модуля —
    /// без эмиссии C++-объявлений: их публикует заголовок, а кодогену клиента нужны эти факты.
    void registerImportedDeclFacts(const std::vector<AstNodePtr>& nodes);
    /// Интерфейсная проекция модуля для артефакта `<enc>.hpp` по ПОДЛИННОМУ экспорт-набору модуля.
    /// Клиент получает её через `#include` заголовка; `emitImportScope` с `m_mode.forwardDeclOnly`
    /// вызывается только внутри этой генерации. Корневой `ModuleNode` разворачивается
    /// (модуль — не namespace-сегмент; автоматического C++ namespace у модуля нет).
    void emitModuleHeaderBody(const std::vector<AstNodePtr>& roots, const std::set<DeclId>& terms, MapperFile out);
    /// Проход по типам/остальным объявлениям заголовка модуля.
    enum class HeaderPass : uint8_t {
        kForwardDecls, ///< forward-декларации классов (сигнатуры могут ссылаться на тип ниже)
        kModuleVars,   ///< переменные/константы модуля (ДО типов, которые их используют в инициализаторах)
        kTypes,        ///< определения типов
        kTailVars,     ///< переменные модуля, тип которых включает локальный пользовательский тип (после типов)
        kRest,         ///< прочие объявления (функции)
    };
    /// Проход по типам (`kTypes`), forward-декларациям (`kForwardDecls`) либо прочим объявлениям.
    void emitImportScope(const std::vector<AstNodePtr>& body, const std::set<DeclId>& terms, MapperFile out, HeaderPass pass);
    /// Forward-декларация класса для типа, чьё определение печатается в этом заголовке: сигнатуры
    /// членов могут ссылаться на тип, определённый НИЖЕ (`StrChar::toWide` → `StrWChar`).
    void emitClassForwardDecl(const AstNodeBase& node, MapperFile out);
    void visit_VarDecl(const VarDecl& n);
    void visit_FuncDecl(const FuncDecl& n);
    void visit_TypeDecl(const Binary& n);
    void visit_NameDecl(const Binary& n);
    void visit_EnumDecl(const Sequence&);
    void visit_EnumMemberList(const Sequence&);
    void visit_StructDecl(const RecordDecl&);
    void visit_StructField(const Sequence&);
    void visit_ClassDecl(const ClassDecl&);

  private:
    struct Signature;
    /// ЕДИНЫЙ генератор C++-класса: каркас (`cppClassFrame`), пролог, обход членов в ПОРЯДКЕ
    /// ОБЪЯВЛЕНИЯ (поля VarDecl + методы FuncDecl) с эмиссией секций доступа `public:`/`protected:`/
    /// `private:` при смене `AstNodeBase::visibility`, POD-assert. Используется и пользовательским
    /// Record (`emitRecordDecl`), и обёрткой/генерируемым builtin-классом (`emitNativeClassWrapper`) —
    /// различия вынесены в `CppClassSpec`, отдельных путей эмиссии класса нет.
    void emitCppClass(const CppClassSpec& spec, MapperFile output_idx);
    /// Эмиссия ОДНОЙ единицы объявления (без выбора специализации); вызывается из
    /// `generateFuncDeclToFile` под `ActiveSpecializationGuard`.
    void emitFuncDeclUnit(const FuncDecl& func_node, MapperFile output_idx, bool isMember, std::string_view memberOwner, bool suppressDefaults,
                          bool qualifyMember = false);
    /// Секция доступа `public:/protected:/private:` в буфер — печатается при смене уровня.
    void emitAccessSection(std::string& buffer, MapperFile output_idx, Visibility level, Visibility& current) const;
    /// Смещение имени внутри буфера относительно точки mapStart (source-map).
    [[nodiscard]] uint32_t declaredNameOffset(MapperFile output_idx, std::string_view buffer) const;
    /// C++-имя базового типа алиаса (`::=`/`::-`, RHS — имя типа) с раскрытием цепочки номиналов
    /// (`Big ::= MyInt` → `int32_t`; на record/native-классе — стоп). `nullopt` — диагностика выдана.
    /// ЕДИНАЯ точка для алиаса верхнего уровня и вложенного (`buildNestedTypes`).
    [[nodiscard]] std::optional<std::string> resolveAliasBaseCpp(const AstNodeBase& right);
    /// Тело `enum <tag> : <underlying> { MEMBER = value, ... };` — ЕДИНЫЙ генератор `:CEnum`
    /// (верхний уровень и вложенный в тело класса). `enumCpp` — C++-имя C-тега. `nullopt` —
    /// нет данных о членах либо тип значения невыразим (диагностика выдана).
    [[nodiscard]] std::optional<std::string> buildCEnumDecl(std::string_view enumCpp, TypeId enum_id, const DictLiteralNode& dict);
    /// Слить накопленный буфер в вывод.
    void flushOutput(MapperFile output_idx, std::string& buffer) const;
    /// ЕДИНЫЙ цикл out-of-line тел методов объявления, ОПУБЛИКОВАННОГО заголовком (`.cppt`).
    /// `namespaces` — C++-namespace-сегменты владельца (генерируемый builtin-класс живёт в
    /// native-namespace своего C++-имени); определения открываются внутри них.
    void emitOutOfLineMethods(const std::vector<AstNodePtr>& members, std::string_view ownerCpp, bool recordIsTemplate,
                              const std::vector<std::string>& namespaces = {});
    /// Член С ТЕЛОМ в `::-`-импорте нативного класса = member-level export (мы даём реализацию
    /// члена ВНЕШНЕГО C++-класса): OUT-OF-CLASS определения эмитятся в `.cppt`
    /// (`Owner::member(...) { … }`). Forward-членов не касается (реализация — в C++-заголовке).
    void emitNativeClassMemberImplementations(const ClassDecl& cls, TypeId clsId);
    bool prepareFunctionSignature(const FuncDecl& func_node, bool isMember, std::string_view memberOwner, bool suppressDefaults, Signature& sig,
                                  bool qualifyMember = false);
    /// Структурное требование `~~Образец` как C++ `(requires(...) { ... })`: наличие публичных членов
    /// образца (поля и методы) у параметра `paramName`. Пустая строка — невыразимо (constraint не эмитится).
    [[nodiscard]] std::string structuralRequirementExpression(const TypeReadModel& reg, TypeId pattern, std::string_view paramName);
    void emitFunctionSignature(const FuncDecl& func_node, const Signature& sig, MapperFile output_idx);
    void emitFunctionBody(const FuncDecl& func_node, const Signature& sig, MapperFile output_idx);
    /// Делегатор C++-оператора (`operator…`) над именованной реализацией (dunder-имя):
    /// генерируется только при наличии C++-аналога; тело — вызов реализации ([target.facts-owner]).
    void emitOperatorDelegator(const FuncDecl& func_node, const Signature& implSig, bool isMember, std::string_view memberOwner, MapperFile output_idx);
    /// ЕДИНЫЙ рендер C++-типа параметра (функции и лямбды): аннотация → Void/None/Any/const/pack.
    /// false — тип невыразим (диагностика уже выдана TypeNameResolver).
    /// C++-тип параметра: представление ИЗ ЕДИНИЦЫ специализации (если эмитится она и позиция в неё
    /// входит), иначе базовое представление слота, иначе языковой тип.
    bool resolveParamCppType(const FuncDecl& decl, const Parameter& param, std::size_t position, std::string& cppType) const;
    /// ЕДИНЫЙ рендер C++-типа возврата (функции и лямбды). false — тип невыразим (диагностика выдана).
    bool resolveReturnCppType(const AstNodePtr& typeNode, std::string& cppType) const;
    /// C++-имя явно аннотированного ссылочного типа. false — диагностика уже выдана
    /// (тип не материализован семантикой либо C++-имя невыразимо).
    bool declaredRefCppType(const VarDecl& var_node, QualType declared, std::string& cpp_type);
    /// Pointee ссылочного типа (`ref_base_id` + C++-имя `ref_pointee_cpp`). false — диагностика выдана.
    bool resolveRefPointee(const VarDecl& var_node, QualType refType, std::optional<TypeId>& ref_base_id, std::string& ref_pointee_cpp);

    CppEmitContext& m_ectx;
    CppTranspiler& m_driver;
};

} // namespace trust
