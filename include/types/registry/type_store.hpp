#pragma once

// Зона «хранение типов»: дескрипторы пользовательских типов, объявленные-но-не-определённые
// record-типы, выдача registry_index, маршрутизация builtin/user и ПРОЕКЦИИ дескриптора
// (канонизация/identity, поля/базы, namespace/module).
// Владение: TypeStore — единственный владелец этих данных. Запись — ТОЛЬКО через приватные
// примитивы, доступные друзьям-оркестраторам (TypeSystem/NamedTypeRegistrar/
// StructuralInterner/MethodTable). Публично доступно только чтение.
// Дескрипторы хранятся в std::deque: адреса элементов стабильны при росте (как
// sourcemap::FileEntry и SymbolArena), поэтому `descriptorOf()`/`lookup()` возвращают указатель,
// валидный до `resetToBuiltin()`.

#include <cstddef>
#include <cstdint>
#include <deque>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "location/location.hpp"
#include "location/module_index.hpp"
#include "types/registry/builtin_type_core.hpp"
#include "types/names/storage_key.hpp"
#include "types/type/ref_type.hpp"
#include "types/type_data.hpp"
#include "types/type_id.hpp"
#include "types/registry/type_identity_scope.hpp"

namespace trust {

class TypeStore {
  public:
    TypeStore() = default;

    /// Имя типа (canonical/display): единственный аксессор имени дескриптора вне `types` ([types.owner-of-form]/[fact.ownership-model-completeness]).
    [[nodiscard]] std::string_view nameOf(TypeId id) const noexcept;
    /// Методы типа (`obj.method`): структурный ключ → запись; nullptr — дескриптора нет. Read-only view.
    [[nodiscard]] const std::map<MethodKey, MethodInfo>* methodsOf(TypeId id) const noexcept;
    /// Объявленный ЧЛЕН-ТИП владельца (вложенный C++ тип / синтетическое расширение): имя-члена →
    /// объявленный trust-тип, БЕЗ подстановки типовых параметров и без обхода баз. INVALID — нет.
    /// Единственный аксессор таблицы `TypeDescriptor::memberTypes` ([types.owner-of-form]/[fact.owner]); инстанциация нативного
    /// шаблона — отдельный шаг (`StructuralInterner::instantiateNativeTemplateMemberType`).
    [[nodiscard]] TypeId declaredMemberTypeOf(TypeId owner, std::string_view name) const noexcept;
    /// Имена член-типов владельца (детерминированный порядок ключей map). Пусто — нет член-типов.
    [[nodiscard]] std::vector<std::string> memberTypeNamesOf(TypeId owner) const;
    /// ЕДИНЫЙ писатель член-типа владельца-ВСТРОЕННОГО типа (дескриптор ядра иммутабелен → overlay,
    /// симметрично overlay методов). Вход со стороны семантики — `MethodTable::addMemberType`.
    void addBuiltinMemberType(TypeId owner, std::string name, TypeId declaredType);
    /// Алиасы методов (bare-имя → ключ цели); nullptr — дескриптора нет. Read-only view.
    [[nodiscard]] const std::map<std::string, MethodKey>* methodAliasesOf(TypeId id) const noexcept;
    /// Непосредственная цель алиаса (`A → B → Int32`); INVALID — тип не алиас.
    [[nodiscard]] TypeId baseTypeOf(TypeId id) const noexcept;
    /// Есть ли дескриптор для id (встроенный или зарегистрированный пользовательский).
    [[nodiscard]] bool hasDescriptor(TypeId id) const noexcept { return descriptorOf(id) != nullptr; }
    /// Capability `static_view`: невладеющий view над данными со статическим временем жизни
    /// (вычисляется семантикой по структуре нативного импорта; канонический TypeId).
    [[nodiscard]] bool isStaticViewType(TypeId id) const noexcept;
    /// Число зарегистрированных пользовательских типов (адреса дескрипторов не выдаются, [types.owner-of-form]/[fact.ownership-model-completeness]).
    [[nodiscard]] std::size_t userTypeCount() const noexcept { return m_descriptors.size(); }

    [[nodiscard]] const std::optional<TypeData>& getTypeData(TypeId id) const noexcept;
    template <typename T>
    [[nodiscard]] const T* getTypeDataAs(TypeId id) const noexcept {
        const auto& data = getTypeData(id);
        if (data && std::holds_alternative<T>(*data)) {
            return &std::get<T>(*data);
        }
        return nullptr;
    }
    [[nodiscard]] bool isTypeDataKind(TypeId id, TypeDataKind kind) const noexcept;
    [[nodiscard]] bool isCompleteType(TypeId id) const noexcept;
    [[nodiscard]] bool isForwardDecl(TypeId id) const noexcept;

    [[nodiscard]] MapperRange getTypeSourceRange(TypeId id) const;
    /// Идентичность объявления типа (`DeclId`) — якорь к узлу-объявлению ([call.scope-aware-bounds]); невалидна у
    /// синтетических/builtin типов без объявления в AST.
    [[nodiscard]] DeclId typeDeclarationId(TypeId id) const noexcept;
    /// Форма record-типа: поля в порядке объявления; nullptr — форма не материализована (не record либо
    /// forward-объявление, см. `isForwardDecl`). Единственный аксессор формы вне `types` ([types.owner-of-form]/[fact.owner]).
    [[nodiscard]] const std::vector<TupleElementData>* fieldsOf(TypeId id) const noexcept;
    /// Базы класса (тип + доступ); пустой набор — баз нет (не-record тоже пуст).
    [[nodiscard]] const std::vector<BaseClass>& basesOf(TypeId id) const noexcept;
    /// Инстанциация record-шаблона: шаблон + типовые аргументы; nullopt — не инстанциация.
    struct RecordInstanceView {
        TypeId templateOf{INVALID_TYPE_ID};
        const std::vector<TypeId>& templateArgs;
    };
    [[nodiscard]] std::optional<RecordInstanceView> instanceOf(TypeId id) const noexcept;
    [[nodiscard]] QualType findField(TypeId type, std::string_view name) const noexcept;

    /// Имена членов сумы-типа (`:Enum`/`:Variant`) в порядке объявления. `alternativesOnly` — только
    /// члены-АЛЬТЕРНАТИВЫ Variant (у enum — все члены). Пусто для не-сумы. ЕДИНАЯ проекция состава
    /// для статической рефлексии и LSP ([fact.owner]/[fact.ownership-model-completeness]): второго перечня членов нет.
    [[nodiscard]] std::vector<std::string> sumMemberNamesOf(TypeId id, bool alternativesOnly = false) const {
        const TypeId canonical = desugaredTypeId(id);
        std::vector<std::string> names;
        if (const auto* ed = getTypeDataAs<EnumTypeData>(canonical)) {
            names.reserve(ed->members.size());
            for (const auto& member : ed->members) {
                names.push_back(member.name);
            }
            return names;
        }
        if (const auto* vd = getTypeDataAs<VariantTypeData>(canonical)) {
            names.reserve(vd->members.size());
            for (const auto& member : vd->members) {
                if (!alternativesOnly || member.alternative) {
                    names.push_back(member.name);
                }
            }
        }
        return names;
    }

    /// Поле record-типа: объявленный тип, C++-доступ, тип-ВЛАДЕЛЕЦ (объявление поля с обходом
    /// базовых классов) и КЛЮЧ объявления поля (`DeclId`). ЕДИНЫЙ обход для `findField`, проверки
    /// доступа к члену и рефлексии АТРИБУТОВ поля (узел-владелец атрибутов читается по `declId`).
    struct FieldAccessInfo {
        TypeId owner{INVALID_TYPE_ID};
        QualType type;
        Visibility access{Visibility::Public};
        DeclId declId{};
    };
    [[nodiscard]] std::optional<FieldAccessInfo> findFieldAccess(TypeId type, std::string_view name) const noexcept;
    /// Default-конструируемость типа (Unknown — нативные/шаблонные/неизвестные).
    [[nodiscard]] DefaultConstructibility defaultConstructibilityOf(TypeId id) const noexcept;
    /// Тип объявлен с `@[final@]` (наследование запрещено).
    [[nodiscard]] bool isFinalType(TypeId id) const noexcept;

    /// Обновить объявленный тип поля record-типа по КЛЮЧУ объявления (`DeclId`, [fact.no-ordinal-coupling]/[identity.declaration-determinism]):
    /// ЕДИНСТВЕННАЯ точка изменения формы после `defineRecord` (монотонный вывод типа поля — путь,
    /// общий с переменными). `false` — тип не record либо поле с таким `DeclId` не найдено.
    bool updateRecordFieldType(TypeId id, DeclId fieldDeclId, QualType type) noexcept;

    [[nodiscard]] std::string_view namespacePath(TypeId id) const;
    /// Роли сегментов namespacePath типа (пусто — все сегменты трактуются как Namespace).
    [[nodiscard]] const std::vector<TypeScopeRole>& scopeRoles(TypeId id) const;
    [[nodiscard]] ModuleIndex moduleOf(TypeId id) const;
    [[nodiscard]] bool isFilePrivate(TypeId id) const;
    /// Protected (`_::`) module-level тип (не экспорт, не file-private): доступен файлам той же
    /// группы/пакета; в C++-имени получает `$<enc>`-суффикс (в отличие от `$$<enc>` file-private).
    [[nodiscard]] bool isProtected(TypeId id) const;

    [[nodiscard]] TypeId desugaredTypeId(TypeId id) const noexcept;
    [[nodiscard]] TypeId semanticTypeId(TypeId id) const noexcept;
    [[nodiscard]] TypeId identityOf(TypeId id, TypeIdentityScope scope) const;
    [[nodiscard]] TypeId getBaseType(TypeId id) const noexcept;
    [[nodiscard]] TypeId getPointeeType(TypeId id) const noexcept;
    [[nodiscard]] bool typesEqual(TypeId a, TypeId b) const;

    [[nodiscard]] bool isBuiltinType(TypeId id) const noexcept;
    [[nodiscard]] bool isUserDefinedType(TypeId id) const noexcept;
    [[nodiscard]] const BuiltinTypeCore* builtinCore() const noexcept { return m_builtin; }

    /// Объявленный record: типовые параметры до `defineRecord` (nullptr — не объявлен).
    [[nodiscard]] const std::vector<TypeId>* declaredRecordParams(TypeId id) const noexcept;
    [[nodiscard]] bool hasDeclaredRecord(TypeId id) const noexcept;

    [[nodiscard]] bool isRangeType(TypeId id) const noexcept;
    /// Структурный последовательностный контейнер: `Array<Elem,[N]>` (фиксированный) ЛИБО
    /// `Vector<Elem>` (динамический). Вид различает `isVectorType`.
    [[nodiscard]] bool isArrayType(TypeId id) const noexcept;
    /// `Vector<Elem>` (C++ `std::vector<Elem>`) — динамический контейнер; `Array` → false.
    [[nodiscard]] bool isVectorType(TypeId id) const noexcept;
    [[nodiscard]] bool isTensorType(TypeId id) const noexcept;
    [[nodiscard]] bool isSparseTensorType(TypeId id) const noexcept;
    /// Абстрактный builtin тензора для тензороподобного типа: конкретный `Tensor<Elem,shape>` →
    /// `:SparseTensor`/`:Tensor`, сам абстрактный `:Tensor`/`:SparseTensor` → себя, иначе INVALID.
    /// ЕДИНЫЙ владелец отображения «тензороподобный → абстрактный builtin» ([fact.owner]); предикат — `isTensorLike`.
    [[nodiscard]] TypeId abstractTensorOf(TypeId id) const noexcept;
    /// Тип — тензор: конкретный `Tensor<Elem,shape>` ЛИБО абстрактный `:Tensor`/`:SparseTensor`.
    [[nodiscard]] bool isTensorLike(TypeId id) const noexcept;
    [[nodiscard]] bool isNativeTemplateType(TypeId id) const noexcept;
    [[nodiscard]] bool isNativeClassType(TypeId id) const noexcept;
    [[nodiscard]] bool isRecordType(TypeId id) const noexcept;

    /// `Group::kStrings` + template-маркер `std::basic_string`: `std::basic_string<Elem>` (инстанс шаблона строк).
    [[nodiscard]] bool isStringType(TypeId id) const noexcept;
    /// Канонический TypeId строки `std::basic_string<TChar>` (элемент `TChar`, код семейства 6).
    [[nodiscard]] TypeId tcharStringType() const noexcept { return m_builtin != nullptr ? m_builtin->tcharStringType : INVALID_TYPE_ID; }
    /// Элемент строкового инстанса (`std::basic_string<Elem>` → Elem); INVALID — не строковый тип.
    [[nodiscard]] TypeId stringElementType(TypeId id) const noexcept;
    /// Код семейства `std::basic_string<Elem>` (Data TypeKind); 0 — элемент ещё типовой параметр (сигнатура шаблона).
    [[nodiscard]] std::uint8_t stringFamilyOf(TypeId id) const noexcept;
    /// Код семейства символьного типа (`Char`/`Char8`/…); FAULT/0 при неверном входе.
    [[nodiscard]] std::uint8_t stringFamilyCodeOf(TypeId charType) const noexcept;

    [[nodiscard]] TypeId rangeElementType(TypeId id) const noexcept;
    [[nodiscard]] TypeId arrayElementType(TypeId id) const noexcept;
    [[nodiscard]] TypeId tensorElementType(TypeId id) const noexcept;
    [[nodiscard]] std::vector<uint64_t> arrayDimensions(TypeId id) const noexcept;
    [[nodiscard]] const std::vector<uint64_t>& tensorDimensions(TypeId id) const noexcept;

    [[nodiscard]] const std::vector<TypeId>& nativeTemplateArgs(TypeId id) const noexcept;
    /// Узел-значение аргумента шаблона (`array<Int32, 4>`): compile-time значение, не тип.
    [[nodiscard]] bool isTemplateValueType(TypeId id) const noexcept;
    /// Канонический текст значения узла-значения; "" — не узел-значение.
    [[nodiscard]] std::string_view templateValueLiteral(TypeId id) const noexcept;
    /// Языковой ключ нативного шаблона: абстрактный шаблон (`templateOf`) для инстанциации, иначе
    /// сам тип (для абстрактного шаблона). Не нативный шаблон — сам `id` (canonical). [target.facts-owner]: C++-имя
    /// в идентичность не входит.
    [[nodiscard]] TypeId nativeTemplateOwner(TypeId id) const noexcept;
    /// Объявленные типовые параметры НАТИВНОГО шаблона (из `.src`-объявления native-шаблона или
    /// `=`-реализации builtin; напр. `<Elem> Vector` → [Elem]). ЕДИНСТВЕННЫЙ источник арности
    /// native-шаблона ([fact.owner]); пусто — арность не объявлена (маркер без `.src`-декларации).
    [[nodiscard]] const std::vector<TypeId>& nativeTemplateParamsOf(TypeId id) const noexcept;

    /// ДЕФОЛТЫ объявленных типовых параметров native-шаблона (`.src`-декларация `<Elem, Alloc = allocator<Elem>>`):
    /// вектор выровнен с `nativeTemplateParamsOf`; `INVALID_TYPE_ID` — параметр без дефолта.
    /// Дефолт — ТИП-ПАТТЕРН, зависящий от более ранних параметров: при инстанциации подставляется
    /// уже выбранными аргументами. ЕДИНСТВЕННЫЙ источник дефолтов native-шаблона ([fact.owner]).
    [[nodiscard]] const std::vector<TypeId>& nativeTemplateDefaultsOf(TypeId id) const noexcept;

    [[nodiscard]] bool isRecordTemplate(TypeId id) const noexcept;
    [[nodiscard]] const std::vector<TypeId>& templateParamsOf(TypeId id) const noexcept;
    /// Специализация record-типа (C++-модель TemplateSpecializationKind); kNone для не-специализации.
    [[nodiscard]] TemplateSpecializationKind recordSpecializationKind(TypeId id) const noexcept;

    [[nodiscard]] bool isStructType(TypeId id) const noexcept;
    [[nodiscard]] bool isClassType(TypeId id) const noexcept;
    [[nodiscard]] bool isTemplateParamType(TypeId id) const noexcept;
    [[nodiscard]] std::string_view templateParamName(TypeId id) const noexcept;
    /// Тип замыкания лямбды (номинальный closure-тип). `closureSignatureOf` — сигнатура
    /// call-оператора (для generic-лямбды содержит TemplateParam-вхождения); INVALID — не closure.
    [[nodiscard]] bool isClosureType(TypeId id) const noexcept;
    [[nodiscard]] TypeId closureSignatureOf(TypeId id) const noexcept;
    /// Номинальная идентичность замыкания как `DeclId` (lambda-объявление; для вызова значения —
    /// `CallSelection::callee` с `axes.calleeKind=kIndirect`). Невалидный id — тип не closure/без объявления.
    [[nodiscard]] DeclId closureDeclarationIdOf(TypeId id) const noexcept;
    [[nodiscard]] uint64_t closureNominalOf(TypeId id) const noexcept;
    [[nodiscard]] bool isPackExpansionType(TypeId id) const noexcept;
    [[nodiscard]] TypeId packExpansionPattern(TypeId id) const noexcept;

    [[nodiscard]] bool isAccessPolicyType(TypeId id) const noexcept;
    [[nodiscard]] bool isAccessPolicyTypeFor(RefType kind, TypeId id) const noexcept;
    [[nodiscard]] bool isDeleterPolicyType(TypeId id) const noexcept;

    /// Pointee с переносом квалификаторов входа (const/inferred) — симметрично applyRefType.
    /// ⚠ Для НЕ-ссылки возвращает сам тип (не INVALID): это низкоуровневая проекция, а не предикат
    /// ссылочности. Предикат — `isReferenceType`, безопасное извлечение — `pointeeOf`.
    [[nodiscard]] QualType getPointeeType(QualType state) const noexcept;
    /// Pointee-цель ссылки с переносом квалификаторов; `nullopt` — значение не ссылка (тип-значение/kMptr).
    /// Единственный безопасный путь «разыменовать, если это ссылка» (без ловушки «сам тип»).
    [[nodiscard]] std::optional<QualType> pointeeOf(QualType state) const noexcept;

    /// Id встроенного типа по имени из общего ядра (INVALID — нет такого встроенного имени).
    [[nodiscard]] TypeId builtinIdByName(std::string_view name) const noexcept;

    /// КАНОНИЧЕСКИЙ ключ целевых C++-фактов типа ([target.facts-owner]): сами факты живут ВНЕ языковой модели
    /// (компонент `target`); здесь — ТОЛЬКО чистый предикат адресации (без хранилища). Встроенные
    /// алиасы прозрачны (`SysChar→WChar`); пользовательский алиас НОМИНАЛЕН (`MyInt` — не `int32_t`);
    /// снимаются qualifier/FAST-PATH ref-биты (факты принадлежат базовому типу).
    [[nodiscard]] TypeId cppFactsKeyOf(TypeId id) const noexcept;

  private:
    /// Дескриптор типа: только для зоны `types` ([types.owner-of-form]/[fact.ownership-model-completeness]). Вне компонента читаются ТОЛЬКО именованные
    /// аксессоры (`nameOf`/`methodsOf`/`fieldsOf`/`basesOf`/…); адрес дескриптора не выдаётся.
    [[nodiscard]] const TypeDescriptor* descriptorOf(TypeId id) const noexcept;

    /// Identity базового типа: снимает qualifier-биты и FAST-PATH биты вида ссылки/pointee-const.
    /// Для составного RefTypeData-узла возвращает сам узел (его pointee — отдельный ребёнок).
    /// ЕДИНЫЙ источник «identity без ref-битов» (используется `getPointeeType` и `cppFactsKeyOf`).
    [[nodiscard]] TypeId baseIdentityOf(TypeId id) const noexcept;

    /// Сброс per-instance состояния к встроенному ядру (ядро только читается).
    void resetToBuiltin(const BuiltinTypeCore& core);

    /// Число встроенных дескрипторов; единственный источник — BuiltinTypeCore (0 в seed-режиме).
    [[nodiscard]] std::size_t builtinCount() const noexcept { return m_builtin != nullptr ? m_builtin->builtinCount : 0; }

    [[nodiscard]] uint32_t allocateTypeIndex() const;

    /// Добавляет пользовательский дескриптор; возвращает новый TypeId.
    TypeId push(TypeKind kind, TypeDescriptor desc);
    /// То же + проекция storage-ключа в дескриптор (namespacePath/filePrivate/module).
    TypeId push(TypeKind kind, TypeDescriptor desc, const StorageKey& key);

    /// Мутабельный дескриптор ПОЛЬЗОВАТЕЛЬСКОГО типа (builtin — nullptr: иммутабелен).
    TypeDescriptor* writableDescriptor(TypeId id) noexcept;

    void setDeclaredRecord(TypeId id, std::vector<TypeId> templateParams);
    std::optional<std::vector<TypeId>> takeDeclaredRecord(TypeId id);
    /// Запись объявленных параметров native-шаблона (overlay: ядро builtin иммутабельно; для
    /// пользовательского шаблона тоже overlay, чтобы не расширять NativeTemplateTypeData). [fact.owner].
    /// `defaults` — выровненный вектор дефолтов (INVALID — без дефолта).
    void setNativeTemplateParams(TypeId id, std::vector<TypeId> params, std::vector<TypeId> defaults = {});
    /// Изъятие пользовательских дескрипторов (при построении BuiltinTypeCore в seed-режиме).
    std::deque<TypeDescriptor> takeDescriptors();
    /// Отметить тип capability `static_view`; писатель — TypeSystem (семантика).
    void markStaticViewType(TypeId id);

    friend class TypeSystem;
    friend class NamedTypeRegistrar;
    friend class MethodTable;
    friend class StructuralInterner;
    friend class BuiltinCoreBuilder;
    friend class BuiltinRegistry;
    friend class TypeNameIndex;
    friend class TypePrinter;

    std::deque<TypeDescriptor> m_descriptors;
    std::map<TypeId, std::vector<TypeId>> m_declaredRecords;
    /// Объявленные типовые параметры НАТИВНЫХ шаблонов (overlay; ключ — канонический TypeId
    /// маркера). ЕДИНСТВЕННЫЙ источник арности native-шаблона; очищается `resetToBuiltin`.
    std::map<TypeId, std::vector<TypeId>> m_nativeTemplateParams;
    /// Дефолты объявленных параметров native-шаблона (overlay; выровнены с `m_nativeTemplateParams`;
    /// `INVALID_TYPE_ID` — без дефолта). ЕДИНСТВЕННЫЙ источник; очищается `resetToBuiltin`.
    std::map<TypeId, std::vector<TypeId>> m_nativeTemplateDefaults;
    /// Член-типы ВСТРОЕННЫХ типов (overlay: дескриптор ядра иммутабелен). Ключ — канонический
    /// TypeId builtin; очищается `resetToBuiltin`. Единственный писатель — `addBuiltinMemberType`.
    std::map<TypeId, std::map<std::string, TypeId>> m_builtinMemberTypes;
    /// Capability `static_view` (ключ — канонический TypeId); очищается `resetToBuiltin`.
    std::set<TypeId> m_staticViewTypes;
    const BuiltinTypeCore* m_builtin = nullptr;
};

} // namespace trust
