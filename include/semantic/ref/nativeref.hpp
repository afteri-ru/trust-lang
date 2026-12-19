#pragma once

// NativeRefHook: диагностики нативных (сырых) C++-ссылок NR1–NR4.
// Инвалидация производных представлений (`@[dependent@]`, `&?`-weak) выполняется отдельным
// flow-анализом (`DependentFlowPass`, `semantic/ref/dependent_flow.hpp`); здесь — только контракт
// нативных ссылок:
//   NR1 — нативные маркеры в параметрах; возврат нативной ссылки/указателя, выходящий за время
//          жизни локального источника; возврат нативной ссылки на локальное значение;
//   NR2 — нативная ссылка в static/global/TLS-переменной;
//   NR3 — сохранение нативной ссылки в переменную внешнего скоупа;
//   NR4 — swap нативных ссылок разных уровней скоупа.
// Проверка возврата (NR1) выполняется в `finalize()` — после разрешения имён (`resolvedDecl`).

#include "semantic/core/inline_hook.hpp"
#include "semantic/core/pass.hpp"
#include "semantic/diag.hpp"
#include "ast/ast_nodes.hpp"
#include "types/typekind.hpp"

#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace trust {

class NativeRefHook : public InlineAnalysisHook {
  public:
    explicit NativeRefHook(AnalysisContext& actx);

    [[nodiscard]] std::string_view name() const override { return "native-ref"; }

    void enterScope() override;
    void exitScope() override;
    bool onNode(AstNodePtr& node) override;
    void onDeclare(const Symbol& sym) override;
    void finalize() override;

  private:
    /// Один фрейм лексического скоупа (вход/выход синхронны с SymbolTable ядра).
    struct Frame {
        // bare-имя нативной переменной -> (глубина скоупа декларации, вид ссылки).
        // Нативные переменные видны в текущем и внутренних скоупах (поиск сверху вниз).
        std::map<std::string, std::pair<size_t, RefType>> nativeVars;
    };

    std::vector<Frame> m_frames;
    std::vector<const FuncDecl*> m_returnFunctions;

    AnalysisContext& m_actx;

    /// Вид нативной ссылки из аннотации типа (`@[reftype("ptr"|"ref")@]`). `nullopt` - не нативная.
    static std::optional<RefType> nativeKindOfTypeNode(const AstNodeBase* typeNode);
    /// Вид нативной ссылки из ПОЛНОЙ аннотации типа (атрибут `reftype` + символьный маркер).
    static std::optional<RefType> nativeKindOfTypeSpec(const AstNodeBase* typeNode, const AttrPool& attrs);
    /// Регистрирует нативную переменную в текущем фрейме + NR2 (static/global native -> error).
    void registerNativeVar(const Symbol& sym, RefType kind);
    /// NR1a: нативные маркеры в параметрах функции -> error.
    void checkFuncSignature(const FuncDecl& fn);
    /// NR1: возврат нативной ссылки/указателя, выходящий за время жизни локального источника.
    void checkReturnEscape(const FuncDecl& fn) const;
    /// NR3: сохранение нативной ссылки в переменную внешнего скоупа -> error.
    void checkAssignIntoOuterNative(const Binary& b);
    /// NR4: swap нативных ссылок на разных уровнях скоупов -> error.
    void checkSwapNativeAcrossScopes(const Binary& b);
    /// Находит нативную переменную по bare-имени (фреймы сверху вниз). nullptr - не нативная.
    const std::pair<size_t, RefType>* findNativeVar(const std::string& bare) const;
    /// Производит ли выражение нативную ссылку (копию нативной переменной / результат нативной функции).
    bool exprProducesNativeRef(const AstNodeBase* e) const;
};

} // namespace trust
