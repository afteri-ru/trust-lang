// Описание лексера в формате Flex: единственный владелец разобранного факта «описание».
// Формат входа — тот же, что у flex (.l), поэтому один и тот же lexer.l обслуживает оба пути.
#pragma once

#include <cstdint>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

namespace lexgen {

/// Нарушение контракта описания: невалидный вход -> исключение с диагностикой (без fallback).
class SpecError : public std::runtime_error {
  public:
    explicit SpecError(std::string message)
    : std::runtime_error(std::move(message)) {}
};

/// Структурный эффект действия правила, выводимый из текста действия.
/// Действие — C++-код; исполнить его в TrustLang невозможно, поэтому генератор переносит
/// СТРУКТУРНЫЕ операции (смену состояния/выдачу токена/завершение), а текст сохраняет как метаданные.
enum class ActionKind : std::uint8_t {
    Skip,       ///< потребление без токена (`/* skip */`, пустое действие)
    Token,      ///< выдача токена X (`YY_TOKEN(X)`, `YY_TOKEN_AS(id,X)`, `return token::X`)
    UserAction, ///< прочее C++-действие: диспетчеризация по номеру правила
    Terminate,  ///< `yyterminate()` — конец ввода
};

/// Структурная операция над start-состоянием (независима от выдачи токена).
enum class StateOp : std::uint8_t {
    None,  ///< состояние не меняется
    Push,  ///< `yy_push_state(state_X)`: сохранить текущее и перейти в X
    Pop,   ///< `yy_pop_state()`: восстановить предыдущее
    Begin, ///< `BEGIN(state_X)`: перейти без стека
};

struct StartCondition {
    std::string name; ///< имя без префикса `state_` (как в `<STATE>`)
    bool exclusive;   ///< %x (true) или %s/INITIAL (false)
    int id;
};

struct Rule {
    int id = -1;                  ///< порядковый номер правила (приоритет при равной длине)
    std::string patternText;      ///< текст шаблона как в описании
    std::string actionText;       ///< текст действия дословно
    std::vector<int> startStates; ///< применимые start-состояния (ids)
    ActionKind kind = ActionKind::Skip;
    StateOp stateOp = StateOp::None; ///< структурная операция состояния
    int tokenId = -1;                ///< индекс в LexSpec::tokenNames для Token
    int stateArg = -1;               ///< id состояния для Push/Begin
    int setReg = -1;                 ///< регистр токена: `var = token::X` (setReg/setToken)
    int setToken = -1;
    int emitReg = -1; ///< выдать токен из регистра (`return var`)
};

struct EofRule {
    std::vector<int> startStates;
    ActionKind kind = ActionKind::Terminate;
    std::string actionText;
};

struct Definition {
    std::string name;
    std::string body;
};

struct LexSpec {
    std::vector<std::string> options;
    std::string prologueCode;                       ///< `%{ ... %}` дословно
    std::string userCode;                           ///< секция после второго `%%`
    std::map<std::string, std::string> definitions; ///< именованные определения `name body`
    std::vector<StartCondition> conditions;         ///< INITIAL — id 0
    std::vector<Rule> rules;
    std::vector<EofRule> eofRules;
    std::vector<std::string> tokenNames;     ///< имена токенов, найденные в действиях
    std::vector<std::string> tokenRegisters; ///< переменные вида `m_string_token`

    [[nodiscard]] int conditionId(const std::string& name) const;
    [[nodiscard]] bool hasOption(const std::string& name) const;
};

} // namespace lexgen