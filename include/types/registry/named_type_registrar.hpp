#pragma once

// Зона «создание и жизненный цикл ИМЕНОВАННЫХ типов»: алиас (`::=`), второе имя (`::-`),
// enum/variant, record (forward -> definition), native template/class.
// Транзакция: reserve имени (TypeNameIndex) -> push дескриптора (TypeStore) -> bind ключа
// (TypeNameIndex). Примитивы зон приватны; NamedTypeRegistrar — их единственный друг вместе с
// StructuralInterner. Публичный API — только методы создания; чтение остаётся у TypeSystem.

#include "attrs/attr.hpp"
#include "location/location.hpp"
#include "types/names/storage_key.hpp"
#include "types/type_data.hpp"
#include "types/type_id.hpp"

#include <optional>
#include <string_view>
#include <vector>

namespace trust {

class DiagnosticEngine;
class Options;
class TypeNameIndex;
class TypeStore;

class NamedTypeRegistrar {
  public:
    NamedTypeRegistrar(TypeStore& store, TypeNameIndex& names, DiagnosticEngine& diag, const Options& opts) noexcept
    : m_store(store)
    , m_names(names)
    , m_diag(diag)
    , m_opts(opts) {}

    /// Пользовательский алиас на существующий тип (`Name ::= Base`).
    TypeId registerType(std::string_view name, TypeId baseTypeId, std::vector<AttrId> attrs = {}, MapperRange sourceRange = {}, bool hasTrust = false,
                        std::optional<StorageKey> storageKey = std::nullopt);

    /// Встроенный алиас (seed-ядро): ставит BuiltinFlag и регистрирует имя в процессном пуле.
    /// ЕДИНСТВЕННЫЙ путь установки BuiltinFlag (registerType всегда его сбрасывает).
    TypeId registerBuiltinAlias(std::string_view name, TypeId target);

    TypeId registerEnumType(std::string_view name, TypeId valueType, std::vector<EnumMemberData> members, MapperRange sourceRange = {}, bool hasTrust = false,
                            std::optional<StorageKey> storageKey = std::nullopt, std::string cppName = {});
    TypeId registerVariantType(std::string_view name, std::vector<VariantMemberData> members, MapperRange sourceRange = {}, bool hasTrust = false,
                               std::optional<StorageKey> storageKey = std::nullopt);

    /// Forward-объявление record-типа (data == nullopt до `defineRecord`).
    /// `isTemplate` — признак шаблон-класса (Group/Data=0). Типовые параметры задаются ПОСЛЕ
    /// (`setRecordTemplateParams`): их владелец = возвращаемый TypeId записи (owner-scoping,
    /// C++-модель TemplateTypeParmDecl — одинаковые имена в разных шаблонах не конфликтуют).
    TypeId declareRecord(std::string_view name, Group group, bool isTemplate = false, MapperRange sourceRange = {}, bool hasTrust = false,
                         std::optional<StorageKey> storageKey = std::nullopt);

    /// Типовые параметры объявленного шаблон-класса (установка после создания именованных параметров
    /// с owner = TypeId записи). Заменяет параметры в forward-маркере объявления (`m_declaredRecords`).
    void setRecordTemplateParams(TypeId id, std::vector<TypeId> params);

    /// Определение record-типа (завершает forward в том же файле; иначе дубликат).
    TypeId defineRecord(std::string_view name, Group group, std::vector<TupleElementData> fields, std::vector<BaseClass> baseClasses = {},
                        MapperRange sourceRange = {}, bool hasTrust = false, std::optional<StorageKey> storageKey = std::nullopt);

    /// Форма ЯВНОЙ специализации record-типа, созданного интернером (безымянного; идентичность =
    /// `(templateOf, args)`): заполняет поля/базы, СОХРАНЯЯ `templateOf`/`templateArgs`. Имя не
    /// регистрируется — номинал специализации выражается шаблоном+аргументами.
    TypeId defineRecordInstance(TypeId id, std::vector<TupleElementData> fields, std::vector<BaseClass> baseClasses = {});

    /// Записывает базовые классы уже зарегистрированного нативного класса (`::-`/`::=`). Единственный писатель
    /// поля `TypeDescriptor::baseClasses` для нативных классов; читатель — единый аксессор `basesOf`.
    void setBaseClasses(TypeId id, std::vector<BaseClass> baseClasses);

    /// `process_pool=true` — builtin-ядро: ключ имени интернируется в ПРОЦЕССНЫЙ пул (ключ обязан
    /// пережить компиляцию, иначе имя встроенного типа становится висячим после первого Context).
    TypeId registerNativeTemplate(std::string_view name, MapperRange sourceRange, std::optional<StorageKey> storageKey = std::nullopt,
                                  bool process_pool = false);
    TypeId registerNativeClass(std::string_view name, MapperRange sourceRange, std::optional<StorageKey> storageKey = std::nullopt);

    /// Объявленные типовые параметры native-шаблона (арность) из `.src`-декларации / `=`-реализации
    /// builtin. ЕДИНСТВЕННЫЙ писатель факта арности native-шаблона ([fact.owner]).
    void setNativeTemplateParams(TypeId id, std::vector<TypeId> params, std::vector<TypeId> defaults = {});

    /// Default-конструируемость trust-типа (вычисляется анализатором объявления один раз).
    void setDefaultConstructibility(TypeId id, DefaultConstructibility value);

    /// Protected (`_::`) module-level тип: пометить признак `protectedVisibility` (проекция ключа
    /// Public/Protected не различает — ставится из анализатора по `AstNodeBase::visibility`).
    void markProtected(TypeId id);

    /// Тип объявлен с `@[final@]`: наследование от него запрещено (семантический факт на типе).
    void markFinal(TypeId id);

    /// Роли сегментов scope-пути объявления типа (Namespace/TypeScope) — из NamespaceScope
    /// анализатора объявления; нужны кодогену для различения extension-namespace и вложенных типов.
    void setScopeRoles(TypeId id, std::vector<TypeScopeRole> roles);

    /// Якорь объявления типа (`DeclId`) для definition-site проверки границ ([call.scope-aware-bounds]).
    void setTypeDeclaration(TypeId id, DeclId declaration);

  private:
    /// Единая транзакция алиаса: reserve выполнен вызывающим, key уже зарезервирован.
    TypeId registerAlias(TypeKind kind, std::string_view name, TypeId baseTypeId, std::vector<AttrId> attrs, MapperRange sourceRange, const StorageKey& key,
                         bool process_pool);

    TypeStore& m_store;
    TypeNameIndex& m_names;
    DiagnosticEngine& m_diag;
    const Options& m_opts;
};

} // namespace trust
