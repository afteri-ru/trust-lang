#pragma once

// Контракт факта «представление значения» (уровень стирания T1/T2/T3): каким C++-типом
// эмулировать слот. Владелец/писатель — `optimize`, читатель — кодоген (через аксессоры,
// [backend.no-reanalysis]); это ОТДЕЛЬНЫЙ факт от языкового типа (ARCHITECTURE §4/§6). Компонент держит только
// контракт, чтобы кодоген не зависел от анализа.

#include "ast/token_base.hpp"
#include "types/type_id.hpp"
#include "utils/error.hpp"

#include <cstddef>
#include <optional>
#include <unordered_map>
#include <utility>
#include <vector>

namespace trust {

class CallExpr;

} // namespace trust

namespace trust::representation {

/// Представление значения — C++-тип (TypeId), которым эмулируется слот. `INVALID_TYPE_ID` НЕ хранится:
/// отсутствие представления выражается ОТСУТСТВИЕМ записи (`representationOf` → `nullopt`), а не сентинелом.
using Representation = TypeId;

/// Единица специализации функции: конкретные представления её многовариантных нетипизированных
/// параметров ПО ПОЗИЦИИ параметра (`FuncDecl::m_params`). Единица — факт ФУНКЦИИ, не узла: один HIR
/// → N C++-функций, C++ различает их перегрузкой по параметрам (клонирования HIR нет — [representation.single-entry]).
/// Позиция — ключ объявления-владельца; узел параметра кодоген резолвит сам (проекция AST).
struct SpecializationUnit {
    std::vector<std::pair<std::size_t, TypeId>> params;

    /// Представление параметра В ЭТОЙ единице; nullptr — позиция не входит в единицу.
    [[nodiscard]] const TypeId* representationOf(std::size_t position) const noexcept {
        for (const auto& [slot, representation] : params) {
            if (slot == position) {
                return &representation;
            }
        }
        return nullptr;
    }
};

/// Таблица представлений: слот (узел HIR) → представление, единицы специализации функции и
/// адресация «сайт вызова → единица». Ключ-слот — узел HIR; сайт — вхождение вызова (`...`
/// повторяет один узел в нескольких позициях, [fact.no-ordinal-coupling]). Повтор записи слота/сайта — `EXPECT` ([fact.owner]).
/// ⚠ Внутри таблицы НЕТ указателей в собственные контейнеры: адресация сайта — (канонический
/// узел, номер единицы), поэтому копия/перемещение безопасны.
class RepresentationTable {
  public:
    /// Ключи таблицы — узлы ОДНОГО HIR-клона (невладеющие указатели): публикация факта обязана
    /// сохранять этот HIR живым. Хранить сам `HirModule`/его вектор нельзя: они перемещаются при
    /// публикации (`PhaseRun` → `PipelineResult`), а адреса узлов (shared_ptr) стабильны.
    RepresentationTable() = default;

    void add(const AstNodeBase* slot, Representation rep) {
        EXPECT(slot != nullptr && "representation slot must not be null");
        EXPECT(rep != INVALID_TYPE_ID && "representation must be a valid type id (absence is a missing entry)");
        const bool inserted = m_entries.emplace(slot, rep).second;
        EXPECT(inserted && "representation of a value slot must be written exactly once");
    }

    /// Представление слота; `nullopt` — у слота нет базового факта (T3 либо слот специализирован:
    /// его представление живёт в единице специализации — [fact.owner]).
    [[nodiscard]] std::optional<Representation> representationOf(const AstNodeBase* slot) const {
        const auto it = m_entries.find(slot);
        if (it == m_entries.end()) {
            return std::nullopt;
        }
        return it->second;
    }

    /// Добавить единицу специализации ФУНКЦИИ (порядок вставки — порядок эмиссии, [determinism.reproducibility]). Единицы
    /// пишутся ОДИН раз на канонический узел функции; прочие её узлы адресуются `aliasDeclaration`.
    void addSpecialization(const AstNodeBase* canonicalDecl, SpecializationUnit unit) {
        EXPECT(canonicalDecl != nullptr && "specialization declaration must not be null");
        EXPECT(!unit.params.empty() && "specialization unit must carry at least one parameter");
        EXPECT(m_unitOwner.find(canonicalDecl) == m_unitOwner.end() && "the canonical declaration must not itself be an aliased node");
        m_specializations[canonicalDecl].push_back(std::move(unit));
    }

    /// Узел той же функции (forward-объявление/определение) адресуется к каноническому объявлению:
    /// единицы — факт ФУНКЦИИ, копии на каждый узел нет ([fact.owner]).
    void aliasDeclaration(const AstNodeBase* decl, const AstNodeBase* canonicalDecl) {
        EXPECT(decl != nullptr && canonicalDecl != nullptr && "declaration alias must not be null");
        EXPECT(decl != canonicalDecl && "a declaration cannot alias itself");
        const bool inserted = m_unitOwner.emplace(decl, canonicalDecl).second;
        EXPECT(inserted && "declaration alias is written exactly once");
    }

    /// Единицы специализации функции, к которой принадлежит узел; `nullptr` — не специализируется.
    [[nodiscard]] const std::vector<SpecializationUnit>* specializationsOf(const AstNodeBase* decl) const noexcept {
        const auto owner = m_unitOwner.find(decl);
        const AstNodeBase* canonical = decl;
        if (owner != m_unitOwner.end()) {
            canonical = owner->second;
        }
        const auto it = m_specializations.find(canonical);
        if (it == m_specializations.end()) {
            return nullptr;
        }
        return &it->second;
    }

    /// Адресовать сайт вызова выбранной единице (сайт — вхождение, [fact.no-ordinal-coupling]). Контракт проверяется
    /// В ТОЧКЕ ЗАПИСИ ([write-point-check]): единицы функции записаны ДО сайтов, номер — в диапазоне.
    void addSiteUnit(const CallExpr& call, const AstNodeBase* canonicalDecl, std::size_t unitOrdinal) {
        EXPECT(canonicalDecl != nullptr && "site unit requires the canonical declaration of the function");
        const auto units = m_specializations.find(canonicalDecl);
        EXPECT(units != m_specializations.end() && "a site unit must reference specialization units written before it ([write-point-check])");
        EXPECT(unitOrdinal < units->second.size() && "site unit ordinal must be within the function's specialization units");
        const bool inserted = m_siteUnits.emplace(&call, SiteUnitRef{canonicalDecl, unitOrdinal}).second;
        EXPECT(inserted && "specialization unit of a call site must be written exactly once");
    }

    /// Единица специализации, выбранная сайтом; `nullptr` — сайт не специализируется. Отсутствие
    /// функции в таблице — нарушение контракта (fail-closed, [diag.fail-closed]), а не «не специализируется».
    [[nodiscard]] const SpecializationUnit* specializationUnitOf(const CallExpr& call) const {
        const auto site = m_siteUnits.find(&call);
        if (site == m_siteUnits.end()) {
            return nullptr;
        }
        const auto units = m_specializations.find(site->second.canonicalDecl);
        EXPECT(units != m_specializations.end() && "a site unit record must reference a function with specialization units");
        return &units->second[site->second.ordinal];
    }

  private:
    /// Адрес единицы для сайта: внутри таблицы — ссылка на узел и номер в контейнере владельца.
    struct SiteUnitRef {
        const AstNodeBase* canonicalDecl = nullptr;
        std::size_t ordinal = 0;
    };

    std::unordered_map<const AstNodeBase*, Representation> m_entries;
    /// Единицы специализации: ключ — КАНОНИЧЕСКИЙ узел функции (данные хранятся один раз).
    std::unordered_map<const AstNodeBase*, std::vector<SpecializationUnit>> m_specializations;
    /// Проекция-адресация: узел функции → её канонический узел (ссылки, не данные).
    std::unordered_map<const AstNodeBase*, const AstNodeBase*> m_unitOwner;
    /// Проекция-адресация: сайт вызова → выбранная единица (канонический узел + номер).
    std::unordered_map<const CallExpr*, SiteUnitRef> m_siteUnits;
};

} // namespace trust::representation
