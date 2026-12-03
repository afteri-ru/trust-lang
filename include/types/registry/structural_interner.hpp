#pragma once

// Зона «структурное интернирование»: TypeKey -> TypeId, создание структурных/функциональных/ссылочных
// типов, контейнеров (Array/Tensor/Range/Tuple), template-параметров и инстанциаций.
// Владеет таблицей интернирования. Запись дескрипторов/имён — через приватные примитивы
// TypeStore/TypeNameIndex (friend).

#include "types/group.hpp"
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

    /// Предельная глубина вложенности record-инстанциаций (R26). Цикл (`Rec<T>` внутри `Rec` по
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
    /// `Vector<Elem>` — динамический контейнер (C++ `std::vector<Elem>`), L1 различает его
    /// от фиксированного `Array<Elem,N>` по `SequenceContainerKind` в identity.
    TypeId getOrCreateVectorType(TypeId elementType);
    TypeId getOrCreateTensorType(TypeId elementType, std::vector<uint64_t> shape = {}, bool sparse = false);
    /// `Str<Elem>` — структурный инстанс абстрактного builtin `:Str`; Data TypeKind = код семейства
    /// элемента. Для элементного `TemplateParam` (сигнатура шаблонной реализации) Data=0: код
    /// появляется после подстановки конкретного символа. `name`/`processPool` — только seed ядра.
    TypeId getOrCreateStringType(TypeId elementType, std::string_view name = {}, bool processPool = false);
    /// @param pointeeConst низкоуровневый const pointee (bit 26 TypeKind): часть identity типа.
    TypeId getOrCreateRefType(RefType kind, TypeId pointee, TypeId deleter = INVALID_TYPE_ID, TypeId accessPolicy = INVALID_TYPE_ID,
                              TypeId impl = INVALID_TYPE_ID, bool pointeeConst = false);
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
    /// Инстанциация абстрактного нативного шаблона (языковая идентичность: `templateOf` + args).
    /// C++-имя шаблона читается из целевых фактов абстрактного шаблона (не передаётся).
    TypeId getOrCreateNativeTemplateType(TypeId templateOf, std::vector<TypeId> args);

    TypeId applyRefType(TypeId base, RefType kind, bool pointeeConst = false);
    QualType applyRefType(QualType base, RefType kind, bool pointeeConst = false);
    TypeId applyRefType(TypeId base, RefType kind, TypeId deleter, TypeId accessPolicy = INVALID_TYPE_ID, TypeId impl = INVALID_TYPE_ID,
                        bool pointeeConst = false);
    QualType applyRefType(QualType base, RefType kind, TypeId deleter, TypeId accessPolicy = INVALID_TYPE_ID, TypeId impl = INVALID_TYPE_ID,
                          bool pointeeConst = false);

    TypeId instantiateRangeMethod(TypeId objType, TypeId templateFuncType);
    TypeId instantiateArrayMethod(TypeId objType, TypeId templateFuncType);
    TypeId instantiateStringMethod(TypeId objType, TypeId templateFuncType);
    TypeId instantiateTensorMethod(TypeId objType, TypeId templateFuncType);
    TypeId instantiateNativeTemplateMethod(TypeId objType, TypeId templateFuncType);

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
    /// Доступ закрыт зоной-владельцем: единственный вызывающий — материализатор MethodTable (R26/E1).
    TypeId materializeRecordInstanceMembers(TypeId id);

    /// Кадр стека сборки инстанциаций (R26): (шаблон, типовые аргументы), форма которых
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

    const TypeReadModel& m_read;
    TypeStore& m_store;
    TypeNameIndex& m_names;
    DiagnosticEngine& m_diag;
    const Options& m_opts;
    /// Стек строящихся инстанциаций (R26: защита от циклов и лимит глубины).
    std::vector<InstanceFrame> m_instanceStack;
    /// Ключи циклических инстанциаций, о которых диагностика уже выдана: повторный запрос
    /// (аннотация резолвится несколькими проходами) возвращает INVALID без второй диагностики.
    std::set<std::pair<TypeId, std::vector<TypeId>>> m_failedInstantiationCycles;
    std::unordered_map<TypeKey, TypeId, TypeKeyHash> m_structural;
};

} // namespace trust
