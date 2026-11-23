#pragma once

// C++-spelling семейства строк — ОДИН кодек (не хранилище): фиксированные семейства имеют
// using-алиасы в `@trust/string_support.hpp`; TChar (семейство 6) зависит от провайдера и
// рендерится как `Str<TCharCpp, 6>`. Family 0 — шаблонная сигнатура реализации (`Family`);
// иной код семейства — нарушение контракта представления (явная ошибка, не fallback).

#include <cstdint>
#include <string>
#include <string_view>

#include "runtime/trust/type_state.hpp"
#include "utils/error.hpp"

namespace trust::transpiler {

[[nodiscard]] inline std::string stringFamilyCppName(std::string_view cppTemplate, std::string_view elemCpp, std::uint8_t family) {
    // Форма шаблона строки с явным вторым аргументом (код семейства либо параметр `Family`).
    const auto templateForm = [&](std::string_view familySpelling) {
        std::string out(cppTemplate);
        out += "<";
        out += elemCpp;
        out += ", ";
        out += familySpelling;
        out += ">";
        return out;
    };
    switch (family) {
        // C++-spelling фиксированных семейств — проекция ЕДИНОГО перечня `TRUST_STRING_FAMILY_TABLE`
        // (тот же список задаёт aliases в `@trust/string_support.hpp`).
#define TRUST_STRING_FAMILY_CPP_NAME(cppElem, familyCode, alias) \
    case familyCode:                                             \
        return "trust::" #alias;
        TRUST_STRING_FAMILY_TABLE(TRUST_STRING_FAMILY_CPP_NAME)
#undef TRUST_STRING_FAMILY_CPP_NAME
    case 0:
        // Сигнатура самого шаблона: элемент ещё типовой параметр, код семейства — параметр `Family`.
        return templateForm("Family");
    case kStringFamilyTChar:
        // TChar: C++-элемент задаёт provider-модуль программы, код семейства — фиксированный.
        return templateForm(std::to_string(kStringFamilyTChar));
    default:
        EXPECT(false && "stringFamilyCppName: unknown string family code");
        return {};
    }
}

} // namespace trust::transpiler