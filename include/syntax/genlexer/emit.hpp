// Эмиссия кода на TrustLang: конечный автомат + драйвер сканирования.
#pragma once

#include <string>

#include "syntax/genlexer/dfa.hpp"
#include "syntax/genlexer/spec.hpp"

namespace lexgen {

/// Генерирует модуль на TrustLang, реализующий сканер (автомат, longest match,
/// start-состояния со стеком, EOF-правила, структурные эффекты действий).
[[nodiscard]] std::string emitTrustLang(const LexSpec& spec, const Dfa& dfa);

/// Человекочитаемый дамп автомата (диагностика и тесты детерминизма).
[[nodiscard]] std::string dumpDfa(const LexSpec& spec, const Dfa& dfa);

} // namespace lexgen