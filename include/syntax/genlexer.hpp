// Генератор DFA-лексеров: по описанию лексики в формате flex (.l) строит TrustLang-модуль
// автономного лексера (DFA + драйвер сканирования). Публичный фасад подмодуля syntax/genlexer.
#pragma once

#include <string>

namespace trust {

/// Читает `.l`-описание, строит DFA и возвращает текст TrustLang-модуля лексера (с шебангом,
/// читает входной файл по аргументу, печатает `<текст>\t<TOKEN>` по лексеме — байтово сравнимо).
/// Нарушение описания — исключение с диагностикой (без тихого fallback).
[[nodiscard]] std::string emitLexerModuleFromFlexFile(std::string const& path);

} // namespace trust