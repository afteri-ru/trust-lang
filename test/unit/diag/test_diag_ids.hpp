#pragma once

// Тестовые идентификаторы диагностик для юнит-тестов движка (единый формат: id обязателен).
// Warning-набор регистрируется на static-init до первого Context (реестр замораживается при создании
// Options); error-набор (TRUST_ERROR_SET) регистрации не требует — эмиссия идёт через reportError.
#include "diag/diag_set.hpp"
#include "diag/options.hpp"
#include "diag/registry.hpp"

#define TEST_DIAG_LIST(M)                                                       \
    M(TestError, "test-error", Error, "test error diagnostic", WG_None)         \
    M(TestWarning, "test-warning", Warning, "test warning diagnostic", WG_None) \
    M(TestRemark, "test-remark", Remark, "test remark diagnostic", WG_None)     \
    M(TestNote, "test-note", Note, "test note diagnostic", WG_None)             \
    M(TestFatal, "test-fatal", Fatal, "test fatal diagnostic", WG_None)

TRUST_DIAG_SET(trust::diagtest, DiagId, TEST_DIAG_LIST)

#undef TEST_DIAG_LIST

// Тестовый error-набор: проверяет табличный путь reportError (числовой код + текст-владелец).
// Коды в свободном диапазоне (production-диапазоны 10000..19000).
#define TEST_ERROR_LIST(M)                         \
    M(TestNumeric, 99001, "test numeric error {}") \
    M(TestFormatMismatch, 99002, "test mismatch {} {}")

TRUST_ERROR_SET(trust::diagtest, ErrorId, TEST_ERROR_LIST)

#undef TEST_ERROR_LIST

namespace trust {

// Регистрация тестового набора — РОВНО ОДИН раз на процесс: `inline`-переменная с внешним
// связыванием (ODR-слияние при включении заголовка в несколько TU). Копия в анонимном
// namespace дала бы по одной регистрации на каждую TU → `duplicate option name`.
inline const bool g_testDiagsRegistered = [] {
    registerDiagnostics([](Options& opts) {
        opts.add(diagtest::DiagId::TestError);
        opts.add(diagtest::DiagId::TestWarning);
        opts.add(diagtest::DiagId::TestRemark);
        opts.add(diagtest::DiagId::TestNote);
        opts.add(diagtest::DiagId::TestFatal);
    });
    return true;
}();

} // namespace trust
