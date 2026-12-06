#include "syntax/macro/macro_split.hpp"
#include "syntax/util/diag.hpp"

#include "syntax/term/term.h"
#include "utils/strings.hpp"

#include <cstdint>
#include <cstdlib>
#include <set>

namespace trust {
namespace syntax {

bool checkMacro(trust::ParserServices& ctx, const TermPtr& term) {
    const int err_before = ctx.diag().errorCount(); // мягкие ошибки валидации не должны допускать регистрацию
    // Некорректный (повреждённый) терм макроса НЕ должен валить процесс (ASSERT/abort):
    // сообщаем диагностику и не регистрируем макрос (см. EvalOpMacros: `if (!checkMacro) return`).
    if (!term) {
        ctx.diag().reportError(trust::syntax::ErrorId::MacroNull, MapperRange{});
        return false;
    }
    if (!term->m_right) {
        ctx.diag().reportError(trust::syntax::ErrorId::MacroNo, term->m_mapperRange);
        return false;
    }
    if (term->m_sequence.empty()) {
        ctx.diag().reportError(trust::syntax::ErrorId::MacroEmpty, term->m_mapperRange);
        return false;
    }

    TermPtr op_term;
    bool is_operator = false;
    TermPtr args;               // Arguments @macro(name)
    std::set<std::string> tmpl; // Templates $name
    // Число вариативных `$...` в сигнатуре (операторный на конце + `$...`/`...` в скобках).
    // Конфликт - когда их несколько (коллизия ссылок `@$...`).
    int ellipsis_count = 0;

    const SequenceType idseq = makeMacroId(ctx, term->m_sequence);
    const size_t nid = idseq.size();
    for (size_t idxi = 0; idxi < nid; ++idxi) {
        auto& elem = idseq[idxi];
        if (elem->isCall()) {
            if (args) {
                ctx.diag().reportError(trust::syntax::ErrorId::MacroMultiple, elem->m_mapperRange);
            }
            args = elem;
            // Локальный шаблон с аргументами (`$name(...)`): ParseTerm сливает `$name` и
            // `( $... )` в один терм. Имя шаблона - часть текста ДО '('. Регистрируем его
            // в tmpl, чтобы на него можно было ссылаться в теле как @$name.
            if (utils::isLocalName(elem->getText())) {
                const std::string tname(elem->getText().substr(0, elem->getText().find('(')));
                if (tmpl.find(tname) != tmpl.end()) {
                    ctx.diag().reportError(trust::syntax::ErrorId::MacroArg, elem->m_mapperRange);
                }
                tmpl.insert(tname);
            }
        } else if (utils::isLocalName(elem->getText())) {
            // `$...` - вариативная группа. В НЕ-операторных позициях её можно использовать
            // несколько раз (напр. `func $... ( ... ): $... {`), разделяя якорями `( ... )`/`:`/`{`;
            // группы различаются позиционно (@$2..., @$3...), поэтому повторный `$...` НЕ считаем
            // дубликатом имени. Дубликаты именованных шаблонов ($name) - ошибка.
            if (elem->getText().compare("$...") != 0) {
                if (tmpl.find(std::string(elem->getText())) != tmpl.end()) {
                    ctx.diag().reportError(trust::syntax::ErrorId::MacroArg, elem->m_mapperRange);
                }
                tmpl.insert(std::string(elem->getText()));
            }
            if (elem->getText().compare("$...") == 0) {
                ellipsis_count++;
                // `$...` - операторный шаблон ТОЛЬКО если он последний в сигнатуре
                // (напр. `extern $name $...`). В позиции типа возврата (`: $... {`)
                // он НЕ последний - это обычная вариативная группа, не оператор.
                if (idxi + 1 == nid) {
                    if (is_operator) {
                        ctx.diag().reportError(trust::syntax::ErrorId::MacroStatement, elem->m_mapperRange);
                    }
                    op_term = elem;
                    is_operator = true;
                }
            }
        } else if (elem->m_id == TermID::NAME || elem->m_id == TermID::MACRO) {
            // NAME - обычное имя; MACRO (`@foo`) - имя другого макроса в сигнатуре
            // (напр. `@@ @foo func ... @@`). Оба - допустимые термы имени.
            if (utils::isTrustReservedName(elem->getText())) {
                ctx.diag().reportError(trust::syntax::ErrorId::MacroReserved, elem->m_mapperRange);
            }
            // OK
        } else if (elem->m_id == TermID::COLON || elem->m_id == TermID::LBRACE) {
            // `:` - разделитель типа возврата, `{` - терминатор сигнатуры (граница блока тела)
            // в сигнатуре (`@@ func $name ( ... ): $... { @@`). Термы-маркеры, тело не использует их.
            // OK
        } else if (elem->m_id == TermID::OPTIONAL) {
            // `?` - литеральный терм-маркер сигнатуры (напр. `@@ as ? @@` — keyword-макрос `as?`).
            // Допустим ТОЛЬКО как НЕ-первый терм: раскрытие стартует на NAME/MACRO (ExpandTermMacro),
            // поэтому `?` в позиции первого терма нераскрываем — явная ошибка (без тихого мёртвого макроса).
            if (idxi == 0) {
                ctx.diag().reportError(trust::syntax::ErrorId::MacroUnexpected, elem->m_mapperRange);
            }
        } else {
            ctx.diag().reportError(trust::syntax::ErrorId::MacroUnexpected, elem->m_mapperRange);
        }
    }

    if (is_operator) {
        if (term->m_sequence.back()->getText().compare("$...") != 0) {
            ctx.diag().reportError(trust::syntax::ErrorId::MacroStatementPattern, op_term->m_mapperRange);
        }
    }

    std::set<std::string> args_name;

    int arg_count = args ? args->size() : 0;
    bool named = false;
    bool is_ellips = false;
    for (int i = 0; args && i < args->size(); i++) {
        if (!args->at(i).first.empty()) {
            named = true;
            if (args_name.find(args->at(i).first) != args_name.end()) {
                ctx.diag().reportError(trust::syntax::ErrorId::MacroArg, args->at(i).second->m_mapperRange);
            }
            args_name.insert(args->at(i).first);
        } else {
            if (args->at(i).second->m_id == TermID::ELLIPSIS) {
                if (i + 1 != args->size()) {
                    ctx.diag().reportError(trust::syntax::ErrorId::MacroEllipsis, args->at(i).second->m_mapperRange);
                }
                arg_count--;
                is_ellips = true;
                ellipsis_count++;
                break;
            }
            if (named) {
                ctx.diag().reportError(trust::syntax::ErrorId::MacroPositional, args->at(i).second->m_mapperRange);
            }
        }
        // LOCAL pattern names inside parentheses (e.g. $result in return($result))
        // are matched in the macro body as @$name - add them to the template set.
        if (utils::isLocalName(args->at(i).second->getText())) {
            tmpl.insert(std::string(args->at(i).second->getText()));
            if (args->at(i).second->getText().compare("$...") == 0) {
                ellipsis_count++; // `$...` внутри скобок (вариативная группа аргументов)
            }
        }
        if (args_name.find(std::string(args->at(i).second->getText())) != args_name.end()) {
            ctx.diag().reportError(trust::syntax::ErrorId::MacroArg, args->at(i).second->m_mapperRange);
        }
        args_name.insert(std::string(args->at(i).second->getText()));
    }

    // НЕотключаемые ошибки (макрос принципиально нераскрываем, `-Wno-...` нет):
    // 1) операторный `$...` (последний) + call-группа (один `$...`) - оператор поглощает аргументы вызова;
    // 2) несколько `$...` в сигнатуре (хвостовой операторный + `$...` в скобках) - коллизия `@$...`.
    // Для случая (2) подсказываем: после последнего `$...` добавить терм-маркер (напр. `{`), чтобы
    // `$...` стал вариативной группой с групповой адресацией вместо операторного шаблона.
    if (is_operator && args && ellipsis_count < 2) {
        ctx.diag().reportError(trust::syntax::ErrorId::MacroStatementCall, args->m_mapperRange);
    }
    if (is_operator && ellipsis_count >= 2) {
        ctx.diag().reportError(trust::syntax::ErrorId::MacroMultipleEllipsis, op_term->m_mapperRange);
    }

    if (term->m_right->getTermID() == TermID::MACRO_SEQ) {

        //"@$"{name}      YY_TOKEN(MACRO_ARGNAME);

        //"@$..."         YY_TOKEN(MACRO_ARGUMENT);
        //"@$*"           YY_TOKEN(MACRO_ARGUMENT); - All OK

        //"@$"[0-9]+      YY_TOKEN(MACRO_ARGNUM);
        //"@$#"           YY_TOKEN(MACRO_ARGCOUNT); - All OK

        for (auto& elem : term->m_right->m_sequence) {
            if (elem->m_id == TermID::MACRO_ARGUMENT && elem->getText().compare("@$...") == 0) {
                // `@$...` в теле допустим при ЛЮБОЙ вариативной группе в сигнатуре (операторный
                // `$...`, скобочный эллипсис `( ... )` или внескобочная группа `$...` в НЕ-операторной
                // позиции, напр. `func $... {`): `@$...` резолвится в args или первую внескобочную
                // группу. Ошибка только когда `$...` в сигнатуре нет вовсе (фиксированная арность) —
                // тогда `@$...` некуда резолвить и макрос нераскрываем (fail-fast на определении).
                if (ellipsis_count == 0) {
                    ctx.diag().reportError(trust::syntax::ErrorId::MacroFixed, elem->m_mapperRange);
                }
            } else if (elem->m_id == TermID::MACRO_ARGPOS) {
                const std::string t(elem->getText()); // "@$N" или "@$G.N"
                const size_t dot = t.find('.');
                if (dot == std::string::npos) {
                    // @$N - позиционный аргумент группы 1 (N >= 1).
                    const int64_t num = std::strtol(t.c_str() + 2, nullptr, 10);
                    if (num <= 0 || num > arg_count) {
                        ctx.diag().reportError(trust::syntax::ErrorId::MacroInvalid, elem->m_mapperRange);
                    }
                } else {
                    // @$G.N - элемент N группы G.
                    const int64_t g = std::strtol(t.c_str() + 2, nullptr, 10);
                    const int64_t n = std::strtol(t.c_str() + static_cast<ptrdiff_t>(dot) + 1, nullptr, 10);
                    // Для фиксированной группы 1 (без эллипсиса) элемент не может превышать число
                    // фиксированных аргументов; для вариативной группы 1 (`( ... )`) и внескобочных
                    // групп (g>=2, размер неизвестен) допускается любой N>=1 (проверится при раскрытии).
                    if (n <= 0 || (g == 1 && !is_ellips && n > arg_count)) {
                        ctx.diag().reportError(trust::syntax::ErrorId::MacroInvalid, elem->m_mapperRange);
                    }
                }
            } else if (elem->m_id == TermID::MACRO_ARGNAME) {
                if (args_name.find(std::string(elem->getText().substr(2))) == args_name.end() && tmpl.find(std::string(elem->getText().substr(1))) == tmpl.end()) {
                    ctx.diag().reportError(trust::syntax::ErrorId::MacroArgName, elem->m_mapperRange);
                }
            }
        }
    }

    return ctx.diag().errorCount() == err_before;
}

bool bodyHasContract(const Macro& macro, const TermPtr& t) {
    if (!t) {
        return false;
    }
    if (t->getTermID() == TermID::TRUST_BEGIN) {
        return true;
    }
    // Ссылка на уже-зарегистрированный Contract-макрос.
    const std::string bare = std::string(trust::utils::stripMacroSigil(t->getText()));
    if (const MacroScope* sc = macro.FindScope(bare)) {
        const auto it = sc->find(bare);
        if (it != sc->end() && hasKind(it->second.kind, MacroKind::Contract)) {
            return true;
        }
    }
    for (const auto& c : t->m_sequence) {
        if (bodyHasContract(macro, c)) {
            return true;
        }
    }
    if (bodyHasContract(macro, t->m_right)) {
        return true;
    }
    for (const auto& a : t->m_attr) {
        if (bodyHasContract(macro, a)) {
            return true;
        }
    }
    return false;
}

// Вычисляет класс макроса по его определению: m_sequence (сигнатура) и m_right (тело).
MacroKind classifyMacro(const Macro& macro, const TermPtr& macro_term) {
    MacroKind k = MacroKind::None;
    if (!macro_term) {
        return k;
    }
    // no-paren: в сигнатуре нет '('. (return/break — без скобок; if(..)/func(..) — со скобками.)
    bool hasParen = false;
    for (const auto& t : macro_term->m_sequence) {
        if (t && t->getTermID() == TermID::LPAREN) {
            hasParen = true;
            break;
        }
    }
    if (!hasParen) {
        k = static_cast<MacroKind>(static_cast<int>(k) | static_cast<int>(MacroKind::NoParen));
    }
    // contract: тело содержит @{...@} или ссылку на уже-зарегистрированный Contract-макрос.
    if (macro_term->m_right && bodyHasContract(macro, macro_term->m_right)) {
        k = static_cast<MacroKind>(static_cast<int>(k) | static_cast<int>(MacroKind::Contract));
    }
    return k;
}

MacroKind macroKind(const Macro& macro, std::string_view name) {
    const std::string bare = std::string(trust::utils::stripMacroSigil(name));
    if (const MacroScope* sc = macro.FindScope(bare)) {
        const auto it = sc->find(bare);
        if (it != sc->end()) {
            return it->second.kind;
        }
    }
    return MacroKind::None;
}

bool isNoParenMacro(const Macro& macro, std::string_view name) {
    return hasKind(macroKind(macro, name), MacroKind::NoParen);
}

bool isContractMacro(const Macro& macro, std::string_view name) {
    return hasKind(macroKind(macro, name), MacroKind::Contract);
}

std::unordered_map<std::string, MacroKind> macroKinds(const Macro& macro) {
    std::unordered_map<std::string, MacroKind> result;
    for (const auto& scope : macro.scopes()) {
        for (const auto& [name, entry] : scope) {
            result[name] = entry.kind;
        }
    }
    return result;
}

} // namespace syntax
} // namespace trust
