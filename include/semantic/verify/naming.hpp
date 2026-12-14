#pragma once

// Опциональный анализатор (InlineAnalysisHook) рекомендаций по именованию идентификаторов.
// Включается feature-флагом semantic::FlagKind::Naming (`-Wnaming`, по умолчанию выключен):
// при включении находки сообщаются на уровне соответствующих severity-диагностик
// (naming-class/-template/-function/-local, default `warning`). Правила — docs/content/.../syntax/naming.md.
// Проверяются только объявления пользовательского кода (библиотечные stdlib/builtin-файлы пропускаются).

#include "semantic/core/inline_hook.hpp"

#include <string_view>

namespace trust {

class AnalysisContext;

class NamingHook : public InlineAnalysisHook {
  public:
    explicit NamingHook(AnalysisContext& actx);

    [[nodiscard]] std::string_view name() const override { return "naming"; }
    [[nodiscard]] bool isEnabled() const override;

    void onDeclare(const Symbol& sym) override;

  private:
    void checkTypeLike(std::string_view name, bool isTemplate, MapperRange range);
    void checkTemplateType(std::string_view name, MapperRange range);
    void checkFunction(std::string_view name, MapperRange range);
    void checkLocal(std::string_view name, MapperRange range);

    AnalysisContext& m_actx;
};

} // namespace trust