#pragma once

// Зона «методы типа»: наборы сигнатур (перегрузки) по структурному ключу MethodKey,
// алиасы имён и поиск статических членов.
// Строковые trust-spelling overloads — граница разбора (делегируют MethodKey-версиям);
// внутри зоны флаги из имени не извлекаются.
// Владеет записью методов в дескриптор типа (friend TypeStore); чтение — публичные методы зоны.

#include "types/call/binders.hpp"
#include "types/call/callable_info.hpp"
#include "types/registry/method_ref.hpp"
#include "types/type/method_key.hpp"
#include "types/type_data.hpp"
#include "types/type_id.hpp"

#include <optional>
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
    MethodTable(TypeStore& store, const FunctionIdentity& identity) noexcept
    : m_store(store)
    , m_identity(identity) {}

    /// Регистрация trust-метода по spelling: имя — ТОЛЬКО trust, `^` → const, `::` → static.
    /// Нативность в имени не кодируется: для C++-проекции (builtin-контейнеры) признак записи
    /// выводится из дескриптора владельца (native class/template) или static-ключа.
    void addMethod(TypeId type, std::string_view trustSpelling, TypeId funcType, std::vector<std::string_view> aliases = {}, CallableParamInfo params = {},
                   TemplateBinders binders = {}, Visibility access = Visibility::Public, DeclId decl = {}, bool isVirtual = false);

    /// Регистрация по готовому ключу (AST-путь: `^` уже в attr::Const).
    /// `isNative` ВЫВОДИТСЯ из дескриптора владельца (native class/template) или `isStatic`.
    void addMethod(TypeId type, MethodKey key, TypeId funcType, std::vector<MethodKey> aliases = {}, CallableParamInfo params = {},
                   TemplateBinders binders = {}, Visibility access = Visibility::Public, DeclId decl = {}, bool isVirtual = false);

    /// Регистрация метода встроенного типа, объявленного `.src`-реализацией (`=`-тело): дескриптор
    /// ядра иммутабелен, метод складывается в per-instance overlay и участвует в поиске наравне с ним.
    void addBuiltinMethod(TypeId type, MethodKey key, TypeId funcType, CallableParamInfo params = {});

    /// Регистрация ЧЛЕН-ТИПА интерфейса (вложенный тип / синтетическое расширение): имя-члена →
    /// объявленный trust-тип. Единственный писатель таблицы `TypeDescriptor::memberTypes` (R1);
    /// чтение — `TypeStore::declaredMemberTypeOf`/`memberTypeNamesOf`.
    void addMemberType(TypeId owner, std::string name, TypeId declaredType);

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
    /// forward-объявления определением (владелец узла — `CallableSignature::decl`).
    [[nodiscard]] std::optional<CallableSignature> ownMethodOverload(TypeId type, MethodKey key, std::size_t index) const;
    /// Завершить forward-объявление определением: перегрузка заменяется определением
    /// (params/decl/access/isVirtual), число сигнатур не меняется.
    void completeMethodOverload(TypeId type, MethodKey key, std::size_t index, CallableParamInfo params, DeclId decl, Visibility access, bool isVirtual);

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
    /// fallback на абстрактный builtin (`Str`/`Range`/`Array`/`Tensor`/native template).
    /// Второго обхода членов нет (R2).
    [[nodiscard]] std::vector<MethodKey> memberKeysOf(TypeId type) const;

  private:
    /// Общий обход членов для `methodKeysOf`/`memberKeysOf` (алиасы — только по запросу).
    [[nodiscard]] std::vector<MethodKey> collectMemberKeys(TypeId type, bool includeAliases) const;

    /// Единая реализация: key уже без '%', isNative — ВЫЧИСЛЕННЫЙ вызывающим признак записи.
    void addMethodImpl(TypeId type, MethodKey key, bool isNative, TypeId funcType, std::vector<MethodKey> aliases, CallableParamInfo params,
                       TemplateBinders binders, Visibility access = Visibility::Public, DeclId decl = {}, bool isVirtual = false);

    /// Поиск метода в per-instance overlay встроенного типа (`.src`-реализация).
    [[nodiscard]] std::optional<MethodRef> findInBuiltinMethods(TypeId builtinId, const MethodKey& want) const;

    TypeStore& m_store;
    const FunctionIdentity& m_identity;
    /// Материализатор членов record-специализаций (см. setMemberMaterializer).
    StructuralInterner* m_materializer = nullptr;
    /// Методы ВСТРОЕННЫХ типов из `.src`-реализаций (per-instance overlay; дескриптор ядра неизменяем).
    /// Ключ — канонический TypeId builtin.
    std::unordered_map<TypeId, TypeDescriptor> m_builtinMethods;
    /// Операторы, объявленные НА типе-операнде (member и free): тип → множество dunder-имён.
    /// Тип-ключевой факт (R58/R1): не зависит от области видимости места проверки.
    std::unordered_map<TypeId, std::unordered_set<std::string>> m_typeOperators;
};

} // namespace trust
