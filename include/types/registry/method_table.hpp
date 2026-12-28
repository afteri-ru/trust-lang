#pragma once

// Зона «методы типа»: наборы сигнатур (перегрузки) по структурному ключу MethodKey,
// алиасы имён и поиск статических членов.
// Строковые trust-spelling overloads — граница разбора (делегируют MethodKey-версиям);
// внутри зоны флаги из имени не извлекаются.
// Владеет записью методов в дескриптор типа (friend TypeStore); чтение — публичные методы зоны.

#include "types/call/binders.hpp"
#include "types/call/callable_info.hpp"
#include "types/registry/callable_registry.hpp"
#include "types/registry/method_ref.hpp"
#include "types/type/method_key.hpp"
#include "types/type_data.hpp"
#include "types/type_id.hpp"

#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace trust {

class FunctionIdentity;
class StructuralInterner;
class TypeStore;

class MethodTable {
  public:
    /// Записи вызываемых сущностей — ЕДИНЫЙ контейнер `CallableRegistry` ([call.single-entity-and-axes]/D-C2); `MethodInfo`
    /// хранит только индексы (`CallableId`). `MethodRef` — value-проекция записей для запроса.
    MethodTable(TypeStore& store, const FunctionIdentity& identity, CallableRegistry& callables) noexcept
    : m_store(store)
    , m_identity(identity)
    , m_callables(callables) {}

    /// Регистрация trust-метода по spelling: имя — ТОЛЬКО trust, `^` → const, `::` → static.
    /// Нативность в имени не кодируется: для C++-проекции (builtin-контейнеры) признак записи
    /// выводится из дескриптора владельца (native class/template) или static-ключа.
    void addMethod(TypeId type, std::string_view trustSpelling, TypeId funcType, DeclId decl, std::vector<std::string_view> aliases = {},
                   CallableParamInfo params = {}, TemplateBinders binders = {}, Visibility access = Visibility::Public, bool isVirtual = false,
                   bool isFinal = false);

    /// Регистрация по готовому ключу (AST-путь: `^` уже в attr::Const).
    /// `isNative` ВЫВОДИТСЯ из дескриптора владельца (native class/template) или `isStatic`.
    /// `decl` (идентичность вызываемой сущности, [call.single-entity-and-axes]) обязателен и не имеет дефолта.
    void addMethod(TypeId type, MethodKey key, TypeId funcType, DeclId decl, std::vector<MethodKey> aliases = {}, CallableParamInfo params = {},
                   TemplateBinders binders = {}, Visibility access = Visibility::Public, bool isVirtual = false, bool isFinal = false);

    /// Регистрация готовой записи `CallableOverload` ([call.single-entity-and-axes]): все decl-производные факты уже в
    /// записи; `isNative` выводится из дескриптора владельца или static-ключа.
    void addMethod(TypeId type, MethodKey key, CallableOverload record, std::vector<MethodKey> aliases = {});

    /// Регистрация метода встроенного типа, объявленного `.src`-реализацией (`=`-тело): дескриптор
    /// ядра иммутабелен, метод складывается в per-instance overlay и участвует в поиске наравне с ним.
    /// `decl` — объявление метода реализации (`=`-тело): единый ключ зависимого/контейнерного факта.
    /// Оба аргумента обязательны (идентичность `DeclId` не имеет дефолта, [call.single-entity-and-axes]).
    void addBuiltinMethod(TypeId type, MethodKey key, TypeId funcType, CallableParamInfo params, DeclId decl, bool isVirtual = false);

    /// Регистрация ЧЛЕН-ТИПА интерфейса (вложенный тип / синтетическое расширение): имя-члена →
    /// объявленный trust-тип. Единственный писатель таблицы `TypeDescriptor::memberTypes` ([fact.owner]);
    /// чтение — `TypeStore::declaredMemberTypeOf`/`memberTypeNamesOf`.
    void addMemberType(TypeId owner, std::string name, TypeId declaredType);

    /// Регистрация КОНСТРУКТОРА типа: единственный писатель индекса владельца
    /// (`MethodTable::m_constructors`); чтение — `constructorDecls`.
    void addConstructor(TypeId type, CallableId decl);
    /// Набор конструкторов, объявленных на типе (порядок объявления); пусто — конструкторов нет.
    [[nodiscard]] std::vector<CallableId> constructorDecls(TypeId type) const;

    /// Регистрация того, что ТИП предоставляет оператор (системное dunder-имя `_lt_`/`_eq_`/…):
    /// member- или СВОБОДНЫЙ оператор, объявленный на этом типе-операнде. Тип-ключевой факт
    /// (владелец `types`), читается scope-независимо проверкой интерфейсной границы (`<~`).
    void addTypeOperator(TypeId owner, std::string name);

    /// Тип предоставляет оператор (member/free/intrinsic учитывает вызывающий). Тип-ключевой поиск
    /// (не зависит от лексической области) — как lookup реализаций trait/инстансов.
    [[nodiscard]] bool providesTypeOperator(TypeId owner, std::string_view name) const;

    /// Очистка per-instance overlay методов/операторов встроенных типов (reset() реестра).
    void clearBuiltinMethods() noexcept;

    /// Поиск метода по trust-spelling (разбор на границе) или готовому ключу.
    [[nodiscard]] std::optional<MethodRef> findMethodInfo(TypeId type, std::string_view trustSpelling) const;
    [[nodiscard]] std::optional<MethodRef> findMethodInfo(TypeId type, MethodKey key) const;

    /// Внедряет материализатор членов record-специализаций (невладеющий указатель; ставится
    /// композиционным корнем ПОСЛЕ построения всех зон из-за порядка конструирования).
    void setMemberMaterializer(StructuralInterner* materialize) noexcept { m_materializer = materialize; }

    /// Точная сигнатура уже зарегистрирована на СОБСТВЕННОМ дескрипторе типа (без базовых).
    [[nodiscard]] bool hasOwnMethodSignature(TypeId type, std::string_view trustSpelling, TypeId signature, TemplateBinders binders = {}) const;
    [[nodiscard]] bool hasOwnMethodSignature(TypeId type, MethodKey key, TypeId signature, TemplateBinders binders = {}) const;

    /// Индекс существующей перегрузки с эквивалентной сигнатурой (C++-идентичность `kOverload`,
    /// binder-контекст перегрузки); nullopt — не зарегистрирована.
    [[nodiscard]] std::optional<std::size_t> findOwnMethodOverloadIndex(TypeId type, MethodKey key, TypeId signature, TemplateBinders binders = {}) const;
    /// Запись существующей перегрузки по индексу (копия): нужна семантике для завершения
    /// forward-объявления определением (владелец узла — `CallableOverload::decl`).
    [[nodiscard]] std::optional<CallableOverload> ownMethodOverload(TypeId type, MethodKey key, std::size_t index) const;
    /// Завершить forward-объявление определением: перегрузка заменяется определением
    /// (params/decl/access/isVirtual/isFinal), число сигнатур не меняется.
    void completeMethodOverload(TypeId type, MethodKey key, std::size_t index, CallableParamInfo params, DeclId decl, Visibility access, bool isVirtual,
                                bool isFinal);

    /// Есть ли на собственном дескрипторе член с тем же bare-именем и константностью.
    [[nodiscard]] bool hasOwnMemberName(TypeId type, std::string_view trustSpelling) const;
    [[nodiscard]] bool hasOwnMemberName(TypeId type, MethodKey key) const;

    /// Статический член нативного класса по последнему сегменту имени.
    [[nodiscard]] std::vector<TypeId> findStaticMethod(TypeId type, std::string_view name) const;

    /// Статический ЧЛЕН (метод/данные) trust/native-класса по последнему сегменту имени —
    /// запись для резолва вызова `Type::name(...)` (парный к `findStaticMethod`, но отдаёт MethodRef).
    [[nodiscard]] std::optional<MethodRef> findStaticMethodInfo(TypeId type, std::string_view name) const;

    /// Ключи методов, объявленных на типе и его базовых классах (обход как в `findMethodInfo`).
    /// Источник требований СТРУКТУРНОЙ границы (`~~V`): «какие члены обязана иметь запись».
    [[nodiscard]] std::vector<MethodKey> methodKeysOf(TypeId type) const;

    /// ЕДИНЫЙ путь перечисления членов с именами алиасов: ровно то, что реально находит
    /// `findMethodInfo` — собственный дескриптор + базы + per-instance overlay встроенных +
    /// fallback на абстрактный builtin (`строка`/`Range`/`Array`/`Tensor`/native template).
    /// Второго обхода членов нет ([fact.single-derivation]).
    [[nodiscard]] std::vector<MethodKey> memberKeysOf(TypeId type) const;

  private:
    /// Общий обход членов для `methodKeysOf`/`memberKeysOf` (алиасы — только по запросу).
    [[nodiscard]] std::vector<MethodKey> collectMemberKeys(TypeId type, bool includeAliases) const;

    /// Единая реализация: key уже без '%', isNative — ВЫЧИСЛЕННЫЙ вызывающим признак записи.
    void addMethodImpl(TypeId type, MethodKey key, bool isNative, CallableOverload record, std::vector<MethodKey> aliases);

    /// Поиск метода в per-instance overlay встроенного типа (`.src`-реализация).
    [[nodiscard]] std::optional<MethodRef> findInBuiltinMethods(TypeId builtinId, const MethodKey& want) const;

    /// Эффективная сигнатура записи для типа-запроса: запись принадлежит реестру; для
    /// record-специализации сигнатура подставляется (`StructuralInterner`), иначе — как есть.
    [[nodiscard]] TypeId effectiveSignatureFor(TypeId objectType, TypeId declaredSignature) const;
    /// Value-проекция `MethodRef::entries` (записи реестра с эффективными сигнатурами запроса).
    [[nodiscard]] std::vector<CallableOverload> projectOverloadsFor(TypeId objectType, std::span<const CallableId> ids) const;
    [[nodiscard]] std::optional<MethodRef> methodRefByKey(const TypeDescriptor& desc, const MethodKey& key, TypeId objectType) const;
    [[nodiscard]] std::optional<MethodRef> findMethodInDescriptor(const TypeDescriptor& desc, const MethodKey& want, TypeId objectType) const;
    /// Есть ли на дескрипторе перегрузка с эквивалентной сигнатурой (эффективной для `objectType`).
    [[nodiscard]] bool descriptorHasMethodSignature(const TypeDescriptor& desc, TypeId objectType, const MethodKey& key, TypeId sig,
                                                    TemplateBinders binders) const;

    TypeStore& m_store;
    const FunctionIdentity& m_identity;
    /// Единый реестр записей вызываемых сущностей (владелец — TypeSystem); таблица хранит индексы.
    CallableRegistry& m_callables;
    /// Материализатор членов record-специализаций (см. setMemberMaterializer).
    StructuralInterner* m_materializer = nullptr;
    /// Методы ВСТРОЕННЫХ типов из `.src`-реализаций (per-instance overlay; дескриптор ядра неизменяем).
    /// Ключ — канонический TypeId builtin.
    std::unordered_map<TypeId, TypeDescriptor> m_builtinMethods;
    /// Операторы, объявленные НА типе-операнде (member и free): тип → множество dunder-имён.
    /// Тип-ключевой факт ([type.role-in-typeid]/[fact.owner]): не зависит от области видимости места проверки.
    std::unordered_map<TypeId, std::unordered_set<std::string>> m_typeOperators;
    /// Индекс конструкторов объявления: `TypeId` владельца → `DeclId` конструкторов в
    /// порядке объявления. Единственный источник набора конструкторов; очищается reset().
    std::unordered_map<TypeId, std::vector<CallableId>> m_constructors;
};

} // namespace trust
