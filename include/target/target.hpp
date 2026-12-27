// Контракт C++-бэкенда: целевые C++-факты, вынесенные ВНЕ языковой модели ([fact.owner]/[fact.delegated]/[target.facts-owner]).
// Владелец — per-run `TargetContract` (создаёт `Pipeline`); потребители читают через порт
// `Context::target()`. Компонент НЕ зависит от `types`/`ast`. Общая платформенная часть — `TargetInfo`;
// будущий LLVM-бэкенд вводит СВОЙ контракт с тем же портом и не наследует C++-факты ([toolchain.outside-pipeline]/[target.facts-owner]).
#pragma once

#include "target/cpp_features.hpp"
#include "target/decl_cpp_facts.hpp"
#include "target/method_delegates.hpp"
#include "target/target_info.hpp"
#include "target/triple.hpp"
#include "target/type_cpp_facts.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace trust {

// C++-примитивы проверяемой знаковой машинной арифметики (переполнение). GCC/Clang
// `__builtin_<op>_overflow`. ЕДИНСТВЕННЫЙ источник написания ([target.facts-owner]): этот X-macro генерирует и enum
// `ArithOverflowOp`, и таблицу имён (`target/facts/cpp_name.cpp`). O(enum_name, cpp_builtin).
#define TRUST_ARITH_OVERFLOW_BUILTINS(O) \
    O(kAdd, "__builtin_add_overflow")    \
    O(kSub, "__builtin_sub_overflow")    \
    O(kMul, "__builtin_mul_overflow")

/// Операция знаковой машинной арифметики, защищаемая от переполнения ([target.facts-owner]). Генерируется из
/// `TRUST_ARITH_OVERFLOW_BUILTINS` (единый источник значений и C++-написания).
enum class ArithOverflowOp : std::uint8_t {
#define TRUST_ARITH_OVERFLOW_ENUM(name, cpp) name,
    TRUST_ARITH_OVERFLOW_BUILTINS(TRUST_ARITH_OVERFLOW_ENUM)
#undef TRUST_ARITH_OVERFLOW_ENUM
};

/// Целевые факты прогона: C++-имя/суффикс объявления (`DeclCppFacts`), C++-факты типа
/// (`TypeCppFacts`), делегаты нативных методов (`MethodDelegates`) и целевой контракт платформы
/// (`TargetInfo`). Владелец — per-run, создаёт `Pipeline`.
class TargetContract {
  public:
    TargetContract()
    : m_parsed(parseTriple(hostTriple())) {}
    explicit TargetContract(TargetInfo info)
    : m_targetInfo(std::move(info))
    , m_parsed(parseTriple(m_targetInfo.triple.empty() ? hostTriple() : m_targetInfo.triple)) {}

    /// Единственный аксессор целевой платформы ([target.facts-owner]/[toolchain.outside-pipeline]): стадии читают его, а не опции драйвера.
    [[nodiscard]] const TargetInfo& targetInfo() const noexcept { return m_targetInfo; }

    /// Эффективный triple (host уже разрешён при пустом `TargetInfo::triple`).
    [[nodiscard]] std::string_view effectiveTriple() const noexcept { return m_parsed.raw; }
    /// Уровень целевого стандарта C++ (разбор хранимого написания `TargetInfo::cpp_standard`).
    /// `nullopt` — написания нет в таблице уровней (написание валидируется драйвером; здесь — предикат).
    [[nodiscard]] std::optional<CppStandard> cppStandardLevel() const noexcept { return parseCppStandard(m_targetInfo.cpp_standard); }
    /// Поддерживает ли целевой стандарт уровень не ниже `need` (предикат над `TargetInfo::cpp_standard`).
    [[nodiscard]] bool supportsCppStandard(CppStandard need) const noexcept {
        const std::optional<CppStandard> have = cppStandardLevel();
        return have.has_value() && cppStandardAtLeast(*have, need);
    }
    /// Каноническое имя целевой OS (`windows`/`linux`/`darwin`/...).
    [[nodiscard]] std::string_view osName() const noexcept { return m_parsed.os; }
    /// Каноническое имя целевой архитектуры.
    [[nodiscard]] std::string_view archName() const noexcept { return m_parsed.arch; }
    /// Ширина `wchar_t` целевой OS (16 Windows / 32 прочие) — единственный источник для кодогена.
    [[nodiscard]] std::uint32_t osWcharWidth() const noexcept { return m_parsed.wcharWidth; }

    [[nodiscard]] const DeclCppFacts& declCppFacts() const noexcept { return m_declCpp; }
    [[nodiscard]] DeclCppFacts& declCppFacts() noexcept { return m_declCpp; }

    [[nodiscard]] const TypeCppFacts& typeCppFacts() const noexcept { return m_typeCpp; }
    [[nodiscard]] TypeCppFacts& typeCppFacts() noexcept { return m_typeCpp; }

    /// Целевые include значения-функции (`std::function`): C++-факт контракта бэкенда, не
    /// языковой модели ([target.facts-owner]). Единственный аксессор этого факта для кодогена.
    [[nodiscard]] static const std::vector<std::string>& functionValueIncludes() noexcept {
        static const std::vector<std::string> includes{"#include <functional>"};
        return includes;
    }

    /// Битовая ширина C++-символьного типа по его C++-орфографии — ЕДИНСТВЕННЫЙ владелец этого
    /// факта ([fact.owner]/[target.facts-owner]): `char`/`char8_t`=8, `char16_t`=16, `char32_t`=32, `wchar_t` — по ЦЕЛЕВОМУ
    /// triple (`TargetInfo::triple`), а не по хосту компилятора. Пустое/неизвестное имя → `nullopt`
    /// («ответа нет»); выдуманной ширины не подставляем.
    [[nodiscard]] std::optional<std::uint32_t> charWidthOf(std::string_view cppName) const noexcept;

    /// У оператора есть C++-аналог (`operator…`): true для всех, кроме `//`,`//=`,`===`,`!==`
    /// (в C++ нет таких операторов). ЕДИНЫЙ предикат «нужен ли делегатор `operator…`» ([target.facts-owner]).
    [[nodiscard]] static bool cppOperatorHasCppForm(std::string_view symbol) noexcept;

    /// C++-написание перегружаемого оператора: `==` → `operator==`, `()` → `operator()`.
    /// Целевой кодек ([target.facts-owner]/[fact.canonicalizer]): множество допустимых операторов владеет языковая модель
    /// (`op::isImplementedOperator`/`symbolOfFunction`), написание — контракт бэкенда.
    /// Операторы, отсутствующие в C++ (`//`/`//=`/`===`/`!==`), `operator…` не получают: их
    /// написание — именованная реализация под своим dunder-именем (`_floordiv_`/`_eqexact_`),
    /// вызываемая напрямую как `trust::<dunder>`. Для C++-операторов — имя делегатора `operator<sym>`.
    [[nodiscard]] static std::string cppOperatorName(std::string_view symbol);

    /// C++-имя именованной реализации оператора — его СОБСТВЕННОЕ dunder-имя (identity):
    /// `_add_`→`_add_`, `_floordiv_`→`_floordiv_`. Изоляция — `namespace trust` (эмитит кодоген).
    /// ЕДИНСТВЕННЫЙ владелец отображения «dunder → C++-идентификатор» ([fact.owner]/[target.facts-owner]); `target` не
    /// хранит второй таблицы операторов.
    [[nodiscard]] static std::string cppOperatorImplName(std::string_view functionName);

    /// C++-примитив ПРОВЕРЯЕМОЙ операции (знаковая машинная арифметика против переполнения).
    /// ЕДИНСТВЕННЫЙ владелец написания ([target.facts-owner]): кодоген не хардкодит compiler builtin. Реализация
    /// проверяемой ФОРМЫ арифметики (аналог runtime-символа для проверяемой `[]`) — не языковая
    /// модель; встроенная целочисленная арифметика не перегружаема (C++ не даёт `operator+` для int).
    [[nodiscard]] static std::string_view cppOverflowBuiltin(ArithOverflowOp op) noexcept;

    /// C++-глиф оператора для инфиксной эмиссии (`+`, `.&.` → `&`, `.<.` → `<<`). Пустой view —
    /// оператора в C++ нет (`//`/`//=`): `operator…` не генерируется. ЕДИНЫЙ владелец
    /// trust-глиф → C++-глиф ([fact.owner]/[target.facts-owner]): второй таблицы в кодогене быть не должно.
    [[nodiscard]] static std::string_view cppOperatorGlyph(std::string_view symbol) noexcept;

    [[nodiscard]] const MethodDelegates& methodDelegates() const noexcept { return m_methodDelegates; }
    [[nodiscard]] MethodDelegates& methodDelegates() noexcept { return m_methodDelegates; }

  private:
    TargetInfo m_targetInfo;
    ParsedTriple m_parsed;
    DeclCppFacts m_declCpp;
    TypeCppFacts m_typeCpp;
    MethodDelegates m_methodDelegates;
};

} // namespace trust
