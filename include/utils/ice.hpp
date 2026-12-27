#pragma once

// Единый канал внутренних ошибок компилятора (ICE): идентификация + печать ДО завершения.
// Аналоги в промышленных компиляторах: GCC `internal_error`/`gcc_assert`, LLVM
// `report_fatal_error`/`llvm_unreachable`, rustc `bug!`/`span_bug!`. Печать выполняется до
// броска `InternalCompilerError`: `catch (...)` и `noexcept` не делают ICE немым.

#include <source_location>
#include <stdexcept>
#include <string>
#include <string_view>

namespace trust::ice {

/// Единственный источник видов ICE и их текстовых меток (ручная стрингификация enum запрещена).
#define TRUST_ICE_KIND_LIST(X) \
    X(kContract, "contract")   \
    X(kInvariant, "invariant") \
    X(kUnreachable, "unreachable")

enum class Kind {
#define TRUST_ICE_KIND_ENUM(name, label) name,
    TRUST_ICE_KIND_LIST(TRUST_ICE_KIND_ENUM)
#undef TRUST_ICE_KIND_ENUM
};

/// Контекст компиляции на момент ICE (фаза/модуль/target/версия). Владелец контекста —
/// composition root (`Pipeline`/LSP); канал хранит только невладеющий указатель и читает
/// описание в момент ошибки (ленивая проекция, [fact.owner]/[fact.lazy-projection]/[layer.owner-transfer]).
class ContextProvider {
  public:
    virtual ~ContextProvider() = default;
    /// Описание контекста прогона (читается каналом в момент ошибки).
    [[nodiscard]] virtual std::string describe() const = 0;
    /// Публикация готового текста ICE в единой модели диагностики владельца ([diag.single-model]):
    /// владелец сам выбирает severity (CLI — Fatal, LSP — Error; [diag.ice-and-recovery]). true — запись сделана.
    [[nodiscard]] virtual bool publishIce(std::string_view /*text*/) const { return false; }
};

/// RAII-регистрация провайдера на время прогона; вложенные экземпляры восстанавливают предыдущий.
class ScopedContextProvider {
  public:
    explicit ScopedContextProvider(const ContextProvider* provider) noexcept;
    ~ScopedContextProvider();
    ScopedContextProvider(const ScopedContextProvider&) = delete;
    ScopedContextProvider& operator=(const ScopedContextProvider&) = delete;

  private:
    const ContextProvider* m_previous;
};

/// ICE-исключение: сообщение уже опубликовано каналом до броска (никакой потери диагностики).
class InternalCompilerError : public std::runtime_error {
  public:
    explicit InternalCompilerError(std::string message, bool published = false);
    /// true — ICE уже записан в единую модель диагностики владельца ([diag.single-model]); повторно не публикуется.
    [[nodiscard]] bool published() const noexcept { return m_published; }

  private:
    bool m_published;
};

/// Печать ICE и бросок `InternalCompilerError` (CLI/LSP-политика: сообщение уже выведено).
[[noreturn]] void fail(Kind kind, std::string_view id, std::string_view condition, std::string message,
                       std::source_location where = std::source_location::current());

/// Печать ICE и завершение процесса БЕЗ исключения — для `noexcept`-зон (аналог LLVM
/// `report_fatal_error`: сообщение печатается до abort, а не теряется в `std::terminate`).
[[noreturn]] void terminate(Kind kind, std::string_view id, std::string_view condition, std::string message,
                            std::source_location where = std::source_location::current());

} // namespace trust::ice