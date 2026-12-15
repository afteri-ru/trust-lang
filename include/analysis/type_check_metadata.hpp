#pragma once

// Потребности в runtime-метаданных типа, выводимые ТОЛЬКО из планов семантики
// (`Binary::m_typeCheck`, `MatchCasePattern::check`). Кодоген и пайплайн не пересчитывают
// решение по виду оператора/группе типа. Потребности — независимые возможности (набор), а не
// взаимоисключающие варианты: методы и имена требуют дескриптора.

#include "ast/ast_nodes.hpp"

#include <cstdint>
#include <vector>

namespace trust {

enum class RuntimeMetadataNeed : std::uint8_t {
    kNone = 0,
    kDescriptor = 1u << 0, ///< `typeid` → дескриптор, номинальные подтипы
    kMethods = 1u << 1,    ///< method/witness-таблицы (`<~`/`<~~`)
    kNames = 1u << 2,      ///< name-index (`-freflection`)
};

inline constexpr RuntimeMetadataNeed operator|(RuntimeMetadataNeed a, RuntimeMetadataNeed b) noexcept {
    return static_cast<RuntimeMetadataNeed>(static_cast<std::uint8_t>(a) | static_cast<std::uint8_t>(b));
}

inline constexpr RuntimeMetadataNeed operator&(RuntimeMetadataNeed a, RuntimeMetadataNeed b) noexcept {
    return static_cast<RuntimeMetadataNeed>(static_cast<std::uint8_t>(a) & static_cast<std::uint8_t>(b));
}

inline constexpr RuntimeMetadataNeed& operator|=(RuntimeMetadataNeed& a, RuntimeMetadataNeed b) noexcept {
    a = a | b;
    return a;
}

[[nodiscard]] inline constexpr bool hasRuntimeMetadataNeed(RuntimeMetadataNeed set, RuntimeMetadataNeed item) noexcept {
    return (set & item) != RuntimeMetadataNeed::kNone;
}

[[nodiscard]] inline constexpr bool anyRuntimeMetadataNeed(RuntimeMetadataNeed set) noexcept {
    return set != RuntimeMetadataNeed::kNone;
}

[[nodiscard]] inline RuntimeMetadataNeed runtimeMetadataNeedOf(const TypeCheckPlan& plan) noexcept {
    switch (plan.kind) {
    case TypeCheckKind::kUnclassified:
    case TypeCheckKind::kFolded:
        return RuntimeMetadataNeed::kNone;
    case TypeCheckKind::kRuntimeInterface:
        return RuntimeMetadataNeed::kDescriptor | RuntimeMetadataNeed::kMethods;
    case TypeCheckKind::kRuntimeName: {
        RuntimeMetadataNeed need = RuntimeMetadataNeed::kDescriptor | RuntimeMetadataNeed::kNames;
        if (plan.interface) {
            need |= RuntimeMetadataNeed::kMethods;
        }
        return need;
    }
    case TypeCheckKind::kRuntimeNominal:
        switch (plan.nominal) {
        case NominalRuntimeMode::kNone:
        case NominalRuntimeMode::kDynamicCast:
        case NominalRuntimeMode::kDynamicPtr:
        case NominalRuntimeMode::kDynamicShared:
        case NominalRuntimeMode::kAnyExact:
        case NominalRuntimeMode::kAnyPresent:
        case NominalRuntimeMode::kVariantAlternative:
        case NominalRuntimeMode::kVariantMemberIndex:
            return RuntimeMetadataNeed::kNone;
        case NominalRuntimeMode::kAnyDescriptor:
            return RuntimeMetadataNeed::kDescriptor;
        }
    }
    return RuntimeMetadataNeed::kNone;
}

[[nodiscard]] inline RuntimeMetadataNeed runtimeMetadataNeedOf(const AstNodeBase& node) noexcept {
    RuntimeMetadataNeed need = RuntimeMetadataNeed::kNone;
    if (node.is<Binary>()) {
        const Binary& bin = static_cast<const Binary&>(node);
        need |= runtimeMetadataNeedOf(bin.m_typeCheck);
        // Рантайм-каст `~>`/`~>?` из `:Any` проверяет подтип ПО ДЕСКРИПТОРУ (`anyTypeMatches` →
        // `runtimeSubtype`), поэтому требует дескриптор типа-цели (базы эмитятся вместе с ним через
        // `basesOf`). Источник — ФАКТ семантики (`m_castTarget` пишет только `typeCastBinaryResult`;
        // статически элидированный каст помечен `m_castStatic`), а не вид оператора `m_op`.
        if (!bin.m_castStatic && bin.m_castTarget != INVALID_TYPE_ID) {
            need |= RuntimeMetadataNeed::kDescriptor;
        }
    }
    // `:$0` требует дескриптор ТИПА (runtimeTypeInfoOf(typeid(*this))): без сгенерированных
    // дескрипторов динамический тип не найдётся в рантайме. Zero-cost иначе.
    if (node.kind() == ParserToken::Kind::ContextTypeValue) {
        need |= RuntimeMetadataNeed::kDescriptor;
    }
    // Отражаемый тип (`:MetaInfo`) несёт имя как compile-time строку — рантайм-метаданные не нужны.
    if (node.is<MatchStmt>()) {
        for (const MatchStmt::MatchCase& matchCase : static_cast<const MatchStmt&>(node).m_cases) {
            for (const MatchStmt::MatchCasePattern& pattern : matchCase.patterns) {
                need |= runtimeMetadataNeedOf(pattern.check);
            }
        }
    }
    for (const AstNodePtr& child : node.children()) {
        if (child) {
            need |= runtimeMetadataNeedOf(*child);
        }
    }
    return need;
}

[[nodiscard]] inline RuntimeMetadataNeed runtimeMetadataNeedOf(const std::vector<AstNodePtr>& roots) noexcept {
    RuntimeMetadataNeed need = RuntimeMetadataNeed::kNone;
    for (const AstNodePtr& root : roots) {
        if (root) {
            need |= runtimeMetadataNeedOf(*root);
        }
    }
    return need;
}

} // namespace trust