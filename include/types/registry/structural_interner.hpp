#pragma once

// Зона «структурное интернирование»: TypeKey -> TypeId, создание структурных/функциональных/ссылочных
// типов, контейнеров (Array/Tensor/Range/Tuple), template-параметров и инстанциаций.
// Владеет таблицей интернирования. Запись дескрипторов/имён — через приватные примитивы
// TypeStore/TypeNameIndex (friend).

#include "types/group.hpp"
#include "types/type/data_payload.hpp"
#include "types/type_data.hpp"
#include "types/type_id.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace trust {

class DiagnosticEngine;
class MethodTable;
class Options;
class TypeNameIndex;
class TypeReadModel;
class TypeStore;

class StructuralInterner {
  public:
    StructuralInterner(const TypeReadModel& read, TypeStore& store, TypeNameIndex& names, DiagnosticEngine& diag, const Options& opts) noexcept;

    /// Предельная глубина вложенности record-инстанциаций ([instantiation.first-class]). Цикл (`Rec<T>` внутри `Rec` по
    /// значению) ловится отдельно по ключу (template, args); этот лимит — защита от патологической
    /// не-циклической вложенности (переполнение стека компилятора).
    static constexpr std::size_t kMaxRecordInstanceDepth = 256;

    /// `processPool` — имя принадлежит общему ядру встроенных типов (переживает Context); для
    /// пользовательских/локальных структурных типов имя живёт в пуле компиляции.
    TypeId getOrCreateStructuralType(std::string_view name, TypeKind kind, std::vector<TypeKeyChild> children, std::optional<TypeData> data = std::nullopt,
                                     bool processPool = false);
    TypeId getOrCreateFunctionType(TypeId returnType, std::vector<TypeId> paramTypes, TypeId variadicType = INVALID_TYPE_ID, bool hasTrust = false,
                                   TypeId paramPackType = INVALID_TYPE_ID, uint8_t paramPackPosition = 0);
    /// Тип замыкания лямбды (НОМИНАЛЬНЫЙ): сигнатура call-оператора + уникальная идентичность
    /// лямбды (`DeclId`). Разные лямбды с одинаковой сигнатурой дают разные типы.
    TypeId getOrCreateClosureType(TypeId signature, uint64_t nominal);
    TypeId getOrCreateTupleType(std::vector<std::pair<std::string, QualType>> elements);
    TypeId getOrCreateRangeType(TypeId elementType);
    /// Фиксированный массив `Array<Elem,[N]>`: размерности обязательны (для диагностируемого
    /// «незавершённого» случая допускается пустой вектор — кодоген откажет явно).
    TypeId getOrCreateArrayType(TypeId elementType, std::vector<uint64_t> dimensions);
    /// `Vector<Elem>` — динамический контейнер (C++ `std::vector<Elem>`): инстанс абстрактного
    /// native-шаблона `:Vector`; от фиксированного `:Array` отличается АБСТРАКТНЫМ шаблоном (класс `:Array`).
    TypeId getOrCreateVectorType(TypeId elementType);
    TypeId getOrCreateTensorType(TypeId elementType, std::vector<uint64_t> shape = {}, bool sparse = false);
    /// ЕДИНЫЙ вход инстанциации ВСТРОЕННОГО структурного шаблона (`std::basic_string`, `:Vector`, `:Range`, …):
    /// диспетчеризация по IDENTITY абстрактного builtin-маркера (`templateId`), НЕ по строковому
    /// имени. Строковый шаблон несёт код семейства в `Data` (проекция элемента). `name`/`processPool`
    /// — только seed ядра (имена seed-инстансов `std::string`/…).
    /// @param pointeeConst низкоуровневый const pointee (bit 26 TypeKind): часть identity типа.
    TypeId getOrCreateRefType(RefType kind, TypeId pointee, TypeId deleter = INVALID_TYPE_ID, TypeId accessPolicy = INVALID_TYPE_ID,
                              TypeId impl = INVALID_TYPE_ID, bool pointeeConst = false);
    /// Вариант с уже собранным `RefTypeData` (оси — единый источник `types/type/ref_modifiers.hpp`).
    TypeId getOrCreateRefType(RefType kind, const RefTypeData& data, bool pointeeConst = false);
    /// Указатель на член (`T C::*`): идентичность — (класс, тип-члена) в children; данные —
    /// MemberPointerTypeData (не создаётся ни одним другим путём). Вид — `RefType::kMptr`.
    TypeId getOrCreateMemberPointerType(TypeId classType, TypeId memberType);
    TypeId getOrCreatePackExpansionType(TypeId pattern);
    /// Набор допустимых типов (`Name ::= :A + :B;`): идентичность — по составу (ветки/исключения),
    /// имя — только для резолва/диагностики. Ветки уже разрешены в TypeId анализатором.
    TypeId getOrCreateTypeSetType(std::string_view name, const std::vector<TypeSetBranchData>& branches);
    /// ТРЕБОВАНИЕ к членам (литеральный структурный образец). Идентичность — по составу членов
    /// (вид + имя + тип) в каноническом порядке; порядок записи в исходнике не входит.
    TypeId getOrCreateRequirementType(std::vector<MemberRequirementTag> members);
    TypeId getOrCreateTemplateParamType(std::string_view name, TypeId owner = INVALID_TYPE_ID, uint32_t depth = 0, uint32_t index = 0,
                                        TypeId bound = INVALID_TYPE_ID);
    TypeId getOrCreateRecordTemplateInstance(TypeId templateId, std::vector<TypeId> args);
    /// Явная ПОЛНАЯ специализация record-шаблона (`:Box<:Int32> ::= …`): тип с идентичностью
    /// инстанциации `(templateId, args)`, помеченный `kExplicitSpecialization`. Форму (поля/базы)
    /// доопределяет вызывающий (semantic). Инстанциатор выбирает её вместо неявной инстанциации.
    TypeId getOrCreateRecordSpecialization(TypeId templateId, std::vector<TypeId> args);
    /// УЗЕЛ-ЗНАЧЕНИЕ аргумента шаблона (`array<Int32, 4>`): compile-time значение. Идентичность —
    /// канонический текст значения (`literal` готов к C++-рендеру). ЕДИНЫЙ путь для value-аргументов.
    TypeId getOrCreateTemplateValueType(std::string_view literal);
    /// Инстанциация абстрактного нативного шаблона (языковая идентичность: `templateOf` + args).
    /// C++-имя шаблона читается из целевых фактов абстрактного шаблона (не передаётся).
    TypeId getOrCreateNativeTemplateType(TypeId templateOf, std::vector<TypeId> args, std::string_view name = {}, bool processPool = false);

    TypeId applyRefType(TypeId base, RefType kind, bool pointeeConst = false);
    QualType applyRefType(QualType base, RefType kind, bool pointeeConst = false);
    TypeId applyRefType(TypeId base, RefType kind, TypeId deleter, TypeId accessPolicy = INVALID_TYPE_ID, TypeId impl = INVALID_TYPE_ID,
                        bool pointeeConst = false);
    QualType applyRefType(QualType base, RefType kind, TypeId deleter, TypeId accessPolicy = INVALID_TYPE_ID, TypeId impl = INVALID_TYPE_ID,
                          bool pointeeConst = false);

    TypeId instantiateArrayMethod(TypeId objType, TypeId templateFuncType);
    TypeId instantiateTensorMethod(TypeId objType, TypeId templateFuncType);
    TypeId instantiateNativeTemplateMethod(TypeId objType, TypeId templateFuncType);

    /// Инстанциация ЧЛЕН-ТИПА native-шаблона: подстановка типовых аргументов объекта в объявленный
    /// тип-член (аналог `instantiateNativeTemplateMethod` для не-функционального типа). objType не
    /// native-template / объявленный тип без типовых параметров → declaredType без изменений;
    /// невозможно подставить (число аргументов не совпало) — INVALID_TYPE_ID.
    TypeId instantiateNativeTemplateMemberType(TypeId objType, TypeId declaredType);

    /// Стартовая таблица интернирования из BuiltinTypeCore (seed-структурные типы). Вызывается
    /// композиционным корнем (ctor/reset), не потребителями.
    void reset(const std::unordered_map<TypeKey, TypeId, TypeKeyHash>& seed);
    /// Изъятие таблицы интернирования (построение общего ядра в seed-режиме).
    std::unordered_map<TypeKey, TypeId, TypeKeyHash> takeStructuralTable();

  private:
    friend class MethodTable;

    /// Оn-demand материализация членов record-специализации (методы/алиасы) из её шаблона.
    /// C++-модель неявной инстанциации: специализация — канонический узел, члены-методы
    /// материализуются при ПЕРВОМ доступе и мемоизируются в дескрипторе. No-op, если тип не
    /// специализация, уже материализован или шаблон не определён.
    /// Доступ закрыт зоной-владельцем: единственный вызывающий — материализатор MethodTable ([instantiation.first-class]/[types.owner-of-form]).
    TypeId materializeRecordInstanceMembers(TypeId id);
    /// Эффективная сигнатура метода record-специализации: подстановка типовых аргументов шаблона
    /// в объявленную сигнатуру (проекция `MethodRef`; [call.single-entity-and-axes]/D-C2). Не-специализация/нет mapping — `as is`.
    [[nodiscard]] TypeId substituteRecordInstanceSignature(TypeId instanceType, TypeId declaredSignature);

    /// Кадр стека сборки инстанциаций ([instantiation.first-class]): (шаблон, типовые аргументы), форма которых
    /// строится В ДАННЫЙ МОМЕНТ. Запись инстанциации в таблицу интернирования происходит ПОСЛЕ
    /// подстановки типов полей, поэтому повторный вход с тем же ключом до регистрации — цикл.
    struct InstanceFrame {
        TypeId templateId;
        std::vector<TypeId> args;
    };

    /// RAII-кадр: добавлен на входе сборки инстанциации, снят при любом выходе (включая
    /// исключение EXPECT), чтобы состояние стека не «протекало» между вызовами (LSP-режим).
    class InstanceScope {
      public:
        InstanceScope(std::vector<InstanceFrame>& stack, InstanceFrame frame)
        : m_stack(stack) {
            m_stack.push_back(std::move(frame));
        }
        ~InstanceScope() { m_stack.pop_back(); }
        InstanceScope(const InstanceScope&) = delete;
        InstanceScope& operator=(const InstanceScope&) = delete;
        InstanceScope(InstanceScope&&) = delete;
        InstanceScope& operator=(InstanceScope&&) = delete;

      private:
        std::vector<InstanceFrame>& m_stack;
    };

    TypeId internStructural(TypeKey key, std::optional<TypeData> data, std::string_view name, bool processPool = false);
    TypeId substituteElementParam(TypeId elem, TypeId templateFuncType);

    /// Подстановка типовых аргументов native-шаблона в тип-цель (метод/оператор ЛИБО член-тип):
    /// named-параметры владельца — по ИНДЕКСУ, абстрактный sentinel `TemplateParam` (встроенные
    /// шаблоны) — единственный аргумент; тип-цель без типовых параметров возвращается как есть;
    /// невозможно подставить (число аргументов не совпало) — INVALID. ЕДИНАЯ логика для
    /// `instantiateNativeTemplateMethod` и `instantiateNativeTemplateMemberType` ([fact.owner]/[fact.single-derivation]).
    TypeId substituteNativeTemplateArgs(TypeId canonical, const std::vector<TypeId>& args, TypeId target);

    const TypeReadModel& m_read;
    TypeStore& m_store;
    TypeNameIndex& m_names;
    DiagnosticEngine& m_diag;
    const Options& m_opts;
    /// Стек строящихся инстанциаций ([instantiation.first-class]: защита от циклов и лимит глубины).
    std::vector<InstanceFrame> m_instanceStack;
    /// Ключи циклических инстанциаций, о которых диагностика уже выдана: повторный запрос
    /// (аннотация резолвится несколькими проходами) возвращает INVALID без второй диагностики.
    std::set<std::pair<TypeId, std::vector<TypeId>>> m_failedInstantiationCycles;
    std::unordered_map<TypeKey, TypeId, TypeKeyHash> m_structural;
};

} // namespace trust
