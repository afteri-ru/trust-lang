#include "transpiler/emit/stmt_emit.hpp"
#include "transpiler/transpiler.hpp"
#include "transpiler/emit/emit_common.hpp"
#include "ast/ast_nodes.hpp"
#include "attrs/attr_builtin.hpp"
#include "ast/token_base.hpp"
#include "ast/ident_name.hpp"
#include "ast/kind_dispatch.hpp"
#include "ast/token_type.hpp"
#include "ir/lowering.hpp"
#include "diag/registry.hpp"
#include "diag/base_diags.hpp"
#include "types/type_system.hpp"
#include "types/group.hpp"
#include "target/runtime_symbols.hpp"
#include "types/intrinsics.hpp"
#include "types/type_id.hpp"
#include "types/names.hpp"
#include "transpiler/emit/diag.hpp"
#include "utils/error.hpp"
#include "utils/strings.hpp"
#include <memory>
#include <string_view>
#include <optional>

namespace trust {

namespace {
/// Условие конструкции уже в скобках (`if (...)`, `while (...)`, `while (...)` do-while):
/// корневое бинарное выражение эмитится без лишней пары скобок.
struct ConditionConditionRootGuard {
    EmitModeState& mode;
    bool saved;
    explicit ConditionConditionRootGuard(EmitModeState& m)
    : mode(m)
    , saved(m.rootBinaryUnparenthesized) {
        mode.rootBinaryUnparenthesized = true;
    }
    ~ConditionConditionRootGuard() { mode.rootBinaryUnparenthesized = saved; }
    ConditionConditionRootGuard(const ConditionConditionRootGuard&) = delete;
    ConditionConditionRootGuard& operator=(const ConditionConditionRootGuard&) = delete;
};
} // namespace

void StmtEmitter::generateIfToFile(const IfStmt& node, MapperFile output_idx, bool continuation) {
    const bool wrapInit = !node.m_init.empty();

    if (wrapInit) {
        m_ectx.appendTo(output_idx, "{");
        m_ectx.m_output.scopeStack.push_back({m_ectx.m_output.indentLevel() + 1});
        m_ectx.appendTo(output_idx, "\n");
        for (const AstNodePtr& init : node.m_init) {
            EXPECT(init != nullptr && init->kind() == ParserToken::Kind::VarDecl && "init-condition item must be a VarDecl");
            m_ectx.appendTo(output_idx, m_ectx.m_output.indentPrefix());
            m_driver.m_decl.generateVarDeclToFile(static_cast<const VarDecl&>(*init), output_idx);
            m_ectx.appendTo(output_idx, "\n");
        }
    }

    // Диапазон оператора начинается с условия (m_init в него НЕ входит): init-объявления
    // маппятся собственными диапазонами, коллизии mapStart нет.
    MapperScope scope(m_ectx.m_services.source(), node.range(), output_idx);

    if (wrapInit) {
        m_ectx.appendTo(output_idx, m_ectx.m_output.indentPrefix());
    }
    // Ветвь `if consteval` — `@[comptime@]` с условием-маркером `_` (`:None`, «без условия»):
    // вычисляется, если текущий контекст — компиляционный (C++ `if consteval`, C++23).
    // Иначе — `if constexpr` (`@[comptime@]` с условием) либо обычный `if (cond)`.
    const bool isConsteval = node.has_attr(m_ectx.m_services.attrs(), attr::Comptime) && isNoneMarker(node.m_cond.get());
    if (isConsteval) {
        // Гейт целевого стандарта: `if consteval` требует C++23 (fail-closed; при недостатке — ошибка).
        m_ectx.appendTo(output_idx, "if consteval");
    } else {
        // `@[comptime@]` с условием → `if constexpr` (C++17); гейт целевого стандарта (fail-closed).
        if (node.has_attr(m_ectx.m_services.attrs(), attr::Comptime)) {
        }
        m_ectx.appendTo(output_idx, "if ");
        m_ectx.appendTo(output_idx, cppIfConstexpr(m_ectx.m_services.attrs(), node));
        m_ectx.appendTo(output_idx, "(");
        {
            ConditionConditionRootGuard guard(m_ectx.m_mode);
            m_driver.emitExpr(node.m_cond.get());
        }
        m_ectx.appendTo(output_idx, ")");
    }
    // `@[likely@]`/`@[unlikely@]` → `[[likely]]`/`[[unlikely]]` (C++20); гейт целевого стандарта.
    if (node.has_attr(m_ectx.m_services.attrs(), attr::Likely) || node.has_attr(m_ectx.m_services.attrs(), attr::Unlikely)) {
    }
    m_ectx.appendTo(output_idx, cppIfBranchAttr(m_ectx.m_services.attrs(), node));
    m_driver.emitBodyNode(node.m_body, output_idx);

    if (node.m_else) {
        // Формат как в C++: `} else if` / `} else {` на одной строке.
        if (node.m_else->is<IfStmt>()) {
            m_ectx.appendTo(output_idx, " else ");
            generateIfToFile(*node.m_else->as<IfStmt>(), output_idx, /*continuation=*/true);
        } else {
            m_ectx.appendTo(output_idx, " else");
            m_driver.emitBodyNode(node.m_else, output_idx);
        }
    }

    if (wrapInit) {
        m_ectx.m_output.scopeStack.pop_back();
        m_ectx.appendTo(output_idx, "\n");
        m_ectx.appendTo(output_idx, m_ectx.m_output.indentPrefix());
        m_ectx.appendTo(output_idx, "}");
    }
}

void StmtEmitter::generateWhileToFile(const WhileStmt& node, MapperFile output_idx) {
    const bool wrapInit = !node.m_init.empty();
    if (wrapInit) {
        m_ectx.appendTo(output_idx, "{");
        m_ectx.m_output.scopeStack.push_back({m_ectx.m_output.indentLevel() + 1});
        m_ectx.appendTo(output_idx, "\n");
        for (const AstNodePtr& init : node.m_init) {
            EXPECT(init != nullptr && init->kind() == ParserToken::Kind::VarDecl && "init-condition item must be a VarDecl");
            m_ectx.appendTo(output_idx, m_ectx.m_output.indentPrefix());
            m_driver.m_decl.generateVarDeclToFile(static_cast<const VarDecl&>(*init), output_idx);
            m_ectx.appendTo(output_idx, "\n");
        }
    }

    // Диапазон оператора начинается с условия (m_init в него НЕ входит).
    MapperScope scope(m_ectx.m_services.source(), node.range(), output_idx);

    // while-else: в C++ нет 'while...else'. Флаг «вошёл ли цикл хотя бы раз» создаёт LOWERING
    // (m_elseFlag, `bool _weN := 0;`); здесь эмитим его объявление и используем имя:
    //   while (cond) { _weN = true; body; } if (!_weN) { else; }
    std::string flag;
    if (node.m_else) {
        const VarDecl* f = nullptr;
        if (node.m_elseFlag && node.m_elseFlag->kind() == ParserToken::Kind::VarDecl) {
            f = static_cast<const VarDecl*>(node.m_elseFlag.get());
        }
        if (!f) {
            FAULT_ID("transpiler.lowering.while_else_temp_missing", "while-else flag temporary is missing (lowering did not synthesize it)");
        }
        flag = emitSyntheticVar(*f, output_idx);
        if (flag.empty()) {
            FAULT("unable to generate C++ type for while-else flag '{}'", requiredText(*f));
            return;
        }
        // emitSyntheticVar закончил строкой перевода; позиционируем `while` на отступ statement'а.
        m_ectx.appendTo(output_idx, m_ectx.m_output.indentPrefix());
    }

    if (wrapInit && !node.m_else) {
        m_ectx.appendTo(output_idx, m_ectx.m_output.indentPrefix());
    }
    m_ectx.appendTo(output_idx, "while (");
    {
        ConditionConditionRootGuard guard(m_ectx.m_mode);
        m_driver.emitExpr(node.m_cond.get());
    }
    m_ectx.appendTo(output_idx, ")");
    m_driver.emitBodyNode(node.m_body, output_idx, /*mapBlock=*/true, /*beforeClose=*/"", /*afterOpen=*/(flag.empty() ? "" : flag + " = true;"));

    if (node.m_else) {
        m_ectx.appendTo(output_idx, "\n");
        m_ectx.appendTo(output_idx, m_ectx.m_output.indentPrefix());
        m_ectx.appendTo(output_idx, "if (!" + flag + ")");
        m_driver.emitBodyNode(node.m_else, output_idx);
    }

    if (wrapInit) {
        m_ectx.m_output.scopeStack.pop_back();
        m_ectx.appendTo(output_idx, "\n");
        m_ectx.appendTo(output_idx, m_ectx.m_output.indentPrefix());
        m_ectx.appendTo(output_idx, "}");
    }
}

void StmtEmitter::generateDoWhileToFile(const DoWhileStmt& node, MapperFile output_idx) {
    MapperScope scope(m_ectx.m_services.source(), node.range(), output_idx);

    m_ectx.appendTo(output_idx, "do");
    // Тело не маппится отдельно: begin тела совпадает с begin statement'а (do-while начинается
    // с '{'), иначе коллизия trustKey в mapStop. Всё покрывает единый range statement'а.
    // continue-метка именованного блока вставляется анализатором в конец тела (LabelStmt).
    m_driver.emitBodyNode(node.m_body, output_idx, /*mapBlock=*/false);
    m_ectx.appendTo(output_idx, " while (");
    {
        ConditionConditionRootGuard guard(m_ectx.m_mode);
        m_driver.emitExpr(node.m_cond.get());
    }
    m_ectx.appendTo(output_idx, ");");
}

void StmtEmitter::generateMatchToFile(const MatchStmt& node, MapperFile output_idx) {
    const bool wrapInit = !node.m_init.empty();
    if (wrapInit) {
        m_ectx.appendTo(output_idx, "{");
        m_ectx.m_output.scopeStack.push_back({m_ectx.m_output.indentLevel() + 1});
        m_ectx.appendTo(output_idx, "\n");
        for (const AstNodePtr& init : node.m_init) {
            EXPECT(init != nullptr && init->kind() == ParserToken::Kind::VarDecl && "init-condition item must be a VarDecl");
            m_ectx.appendTo(output_idx, m_ectx.m_output.indentPrefix());
            m_driver.m_decl.generateVarDeclToFile(static_cast<const VarDecl&>(*init), output_idx);
            m_ectx.appendTo(output_idx, "\n");
        }
    }

    // Диапазон оператора начинается с scrutinee-значения (m_init в него НЕ входит).
    MapperScope scope(m_ectx.m_services.source(), node.range(), output_idx);

    // Scrutivee-временная (_matchN) создана LOWERING как const VarDecl в AST (инвариант «временные
    // создаёт анализатор»). Здесь эмитим объявление и читаем её тип для выбора switch/enum/if.
    const VarDecl* temp = nullptr;
    if (node.m_tempDecl && node.m_tempDecl->kind() == ParserToken::Kind::VarDecl) {
        temp = static_cast<const VarDecl*>(node.m_tempDecl.get());
    }
    if (!temp) {
        FAULT_ID("transpiler.lowering.match_scrutinee_temp_missing", "match scrutinee temporary is missing (lowering did not synthesize it)");
    }
    // Синтетическое объявление временной эмитим через emitSyntheticVar (без собственного source-map:
    // у синтетического узла невалидный range, и mapStart это запрещает; весь match мапится общим
    // MapperScope выше). Возвращает C++-имя временной или "" при ошибке типа.
    const std::string tmp = emitSyntheticVar(*temp, output_idx);
    if (tmp.empty()) {
        FAULT("unable to generate C++ type for match scrutinee '{}'", requiredText(*temp));
        return;
    }
    const TypeId vt = temp->inferredType.getTypeId();
    // emitSyntheticVar закончил строкой перевода; позиционируем следующую строку на отступ statement'а.
    m_ectx.appendTo(output_idx, m_ectx.m_output.indentPrefix());

    // Атрибут @[matcher("fn")@]: переопределение функции сравнения (по значению). В каждой ветке
    // вместо (tmp == pattern) эмитим вызов fn(tmp, pattern). Имя доверенной функции резолвим в
    // C++-символ так же, как visit_Ident: нативный символ объявления (импорт/экспорт)
    // ищется по trust-имени в фактах кодогена; иначе — манглинг trust-имени.
    std::string matcherCpp;
    if (const auto matcher_id = m_ectx.m_services.attrs().lookup(attr::Matcher); matcher_id.has_value() && node.has_attr(*matcher_id)) {
        if (const std::vector<std::string>* args = node.attr_args(*matcher_id); args && !args->empty() && !(*args)[0].empty()) {
            const std::string mname = (*args)[0];
            // Объявление предиката разрешено семантикой (`MatchStmt::m_matcherDecl`, R53): кодоген не
            // резолвит имя повторно. Нативную привязку печатает владелец (`target`), иначе — кодек.
            const std::string_view native = m_ectx.nativeCppNameOf(node.m_matcherDecl);
            matcherCpp = native.empty() ? m_ectx.cppName(mname, CppEntityKind::kFunction) : std::string(native);
        }
    }

    // Оператор сопоставления (node.m_op):
    //   TypeIsA/TypeDuck/TypeStrict - сопоставление ПО ТИПУ (trust::typeMatches<T>) - только if/else;
    //   ValueDefault/Value/ValueExact - сравнение ПО ЗНАЧЕНИЮ: целочисленное значение/перечисление
    //                               эмитится как C++ switch, остальные типы - if/else-if цепочка.
    const bool typeMatch = isTypeMatchOp(node.m_op);
    // Matcher (функция сравнения) неприменим к switch (case-метки требуют констант) - только if/else.
    const bool useMatcher = !matcherCpp.empty();

    if (!typeMatch && !useMatcher && canEmitMatchSwitch(node)) {
        emitMatchSwitch(node, tmp, vt, output_idx);
    } else {
        emitMatchIfElse(node, tmp, typeMatch, matcherCpp, output_idx);
    }

    if (wrapInit) {
        m_ectx.m_output.scopeStack.pop_back();
        m_ectx.appendTo(output_idx, "\n");
        m_ectx.appendTo(output_idx, m_ectx.m_output.indentPrefix());
        m_ectx.appendTo(output_idx, "}");
    }
}

void StmtEmitter::emitMatchIfElse(const MatchStmt& node, const std::string& tmp, bool typeMatch, const std::string& matcherCpp, MapperFile output_idx) {
    // Последовательное сравнение с шаблонами: if / else-if / else. Type-match читает ЕДИНЫЙ план
    // паттерна (семантика уже выбрала статику/рантайм); value-match идёт по значению/matcher.
    // Биндинг `case(x:T)`: условие объявляет `const T*` одной проверкой, тело — `const T& x = *ptr;`.
    bool first = true;
    std::size_t boundSeq = 0;
    for (const auto& c : node.m_cases) {
        m_ectx.appendTo(output_idx, first ? "if (" : " else if (");
        first = false;
        std::string branchPtr;
        std::string afterOpen;
        for (size_t j = 0; j < c.patterns.size(); ++j) {
            if (j) {
                m_ectx.appendTo(output_idx, " || ");
            }
            const MatchStmt::MatchCasePattern& pattern = c.patterns[j];
            if (typeMatch) {
                EXPECT(pattern.node && pattern.check.isClassified() && "type-match pattern must carry a classified plan");
                const auto append = [&](std::string_view text) { m_ectx.appendTo(output_idx, text); };
                const auto emitScrutinee = [&] { m_ectx.appendTo(output_idx, tmp); };
                if (pattern.narrowForm != MatchNarrowForm::kNone) {
                    EXPECT(c.patterns.size() == 1 && pattern.binding && pattern.binding->is<VarDecl>() &&
                           "bound match pattern must be a single pattern with a binding");
                    const bool bindingConst = static_cast<const VarDecl&>(*pattern.binding).inferredType.isConst();
                    branchPtr = "__trust_match" + std::to_string(boundSeq++);
                    m_driver.emitTypeCheckPlanBinding(pattern.node->range(), pattern.check, pattern.narrowForm, bindingConst, branchPtr, append, emitScrutinee);
                } else {
                    m_driver.emitTypeCheckPlan(pattern.node->range(), pattern.check, append, emitScrutinee, {});
                }
            } else if (!matcherCpp.empty()) {
                // Переопределённая функция сравнения: matcher(tmp, pattern).
                m_ectx.appendTo(output_idx, matcherCpp + "(" + tmp + ", ");
                m_driver.emitExpr(pattern.node.get());
                m_ectx.appendTo(output_idx, ")");
            } else {
                m_ectx.appendTo(output_idx, tmp + " == ");
                m_driver.emitExpr(pattern.node.get());
            }
            if (pattern.narrowForm != MatchNarrowForm::kNone && pattern.binding && pattern.binding->is<VarDecl>()) {
                const auto& vd = static_cast<const VarDecl&>(*pattern.binding);
                const std::optional<std::string> cppType = m_driver.m_names.emitTypeName(vd.inferredType.getTypeId());
                EXPECT(cppType.has_value() && !cppType->empty() && "match binding type must render to a C++ name");
                const std::string bname = utils::cppDeclName(vd.text());
                std::string init;
                switch (pattern.narrowForm) {
                case MatchNarrowForm::kStaticRef:
                    init = tmp;
                    break;
                case MatchNarrowForm::kDynamicRef:
                case MatchNarrowForm::kVariantGetIf:
                case MatchNarrowForm::kDynamicPtrRef:
                    init = "*" + branchPtr;
                    break;
                case MatchNarrowForm::kStaticPtrRef:
                    init = "*" + tmp;
                    break;
                case MatchNarrowForm::kStaticShared:
                    init = *cppType + "(" + tmp + ")";
                    break;
                case MatchNarrowForm::kDynamicShared:
                    init = *cppType + "::from_shared_ptr(" + branchPtr + ")";
                    break;
                case MatchNarrowForm::kNone:
                    break;
                }
                if (pattern.narrowForm == MatchNarrowForm::kStaticShared || pattern.narrowForm == MatchNarrowForm::kDynamicShared) {
                    afterOpen = *cppType + " " + bname + " = " + init + ";";
                } else {
                    const char* cv = vd.inferredType.isConst() ? "const " : "";
                    afterOpen = std::string(cv) + *cppType + "& " + bname + " = " + init + ";";
                }
            }
        }
        m_ectx.appendTo(output_idx, ")");
        m_driver.emitBodyNode(c.body, output_idx, /*mapBlock=*/false, "", afterOpen);
    }
    if (node.m_default) {
        m_ectx.appendTo(output_idx, " else");
        m_driver.emitBodyNode(node.m_default, output_idx);
    }
}

bool StmtEmitter::isIntegralTypeId(TypeId tid) const {
    if (tid == INVALID_TYPE_ID) {
        return false;
    }
    const Group g = m_ectx.m_services.readTypes().groupOf(tid);
    return isIntegralGroup(g);
}

bool StmtEmitter::canEmitMatchSwitch(const MatchStmt& node) const {
    if (!node.m_tempDecl || node.m_tempDecl->kind() != ParserToken::Kind::VarDecl) {
        return false;
    }
    const TypeId vt = static_cast<const VarDecl*>(node.m_tempDecl.get())->inferredType.getTypeId();
    if (vt == INVALID_TYPE_ID) {
        return false;
    }
    const TypeId canonical = m_ectx.m_services.readTypes().store().desugaredTypeId(vt);
    const Group g = typeGroupOf(canonical);

    // Целочисленное значение → switch по tmp, если все шаблоны - целые литералы (case-метки
    // обязаны быть константными выражениями). Не-литеральный шаблон → fallback на if/else.
    if (g == Group::kIntegers || g == Group::kUnsigned) {
        for (const auto& c : node.m_cases) {
            if (c.patterns.empty()) {
                return false;
            }
            for (const auto& p : c.patterns) {
                if (!p.node || p.node->kind() != ParserToken::Kind::IntLiteral) {
                    return false;
                }
            }
        }
        return true;
    }

    // Enum → switch по tmp.value (лежащий целочисленный тип значений): каждый шаблон обязан быть
    // членом enum, разрешимым в статическую константу. Иначе - fallback на if/else.
    if (g == Group::kEnums) {
        const auto* ed = m_ectx.m_services.readTypes().store().getTypeDataAs<EnumTypeData>(canonical);
        if (!ed || !isIntegralTypeId(ed->valueType)) {
            return false;
        }
        for (const auto& c : node.m_cases) {
            if (c.patterns.empty()) {
                return false;
            }
            for (const auto& p : c.patterns) {
                if (!enumMemberConstant(p.node.get())) {
                    return false;
                }
            }
        }
        return true;
    }

    return false;
}

std::optional<std::string> StmtEmitter::enumMemberConstant(const AstNodeBase* pattern) const {
    // Шаблон - доступ к члену enum `Color.RED` (MemberAccess: слева - имя типа enum, справа - член).
    if (!pattern || pattern->kind() != ParserToken::Kind::MemberAccess) {
        return std::nullopt;
    }
    const auto& ma = static_cast<const Binary&>(*pattern);
    if (!ma.m_left || ma.m_left->kind() != ParserToken::Kind::Ident || !ma.m_right) {
        return std::nullopt;
    }
    const auto* leftIdent = ma.m_left ? ma.m_left->as<IdentName>() : nullptr;
    const TypeId lhsType = (leftIdent != nullptr && leftIdent->isTypeName()) ? leftIdent->resolvedTypeId : INVALID_TYPE_ID;
    if (lhsType == INVALID_TYPE_ID || !isEnumType(lhsType, m_ectx.m_services.readTypes())) {
        return std::nullopt;
    }
    const auto* ed = m_ectx.m_services.readTypes().store().getTypeDataAs<EnumTypeData>(lhsType);
    if (!ed) {
        return std::nullopt;
    }
    const std::string memberName = std::string(requiredText(*ma.m_right));
    const EnumMemberData* member = ed->findMember(memberName);
    if (member == nullptr || member->value.empty()) {
        return std::nullopt; // нет такого члена либо значение не нормализовано - не статическая константа
    }
    return memberValueCpp(m_ectx.m_services.readTypes(), m_ectx.cppFactsView(), ed->valueType, member->value);
}

void StmtEmitter::emitMatchSwitch(const MatchStmt& node, const std::string& tmp, TypeId valueType, MapperFile output_idx) {
    // Scrutivee-временная уже эмитирована выше (m_tempDecl). Enum-значение - структура
    // trust::Enum<Value,N,Self>; switch по её лежащему целочисленному полю `value` (case-метки -
    // скалярные константы членов).
    const bool enumValue =
        valueType != INVALID_TYPE_ID && isEnumType(m_ectx.m_services.readTypes().store().desugaredTypeId(valueType), m_ectx.m_services.readTypes());

    m_ectx.appendTo(output_idx, "switch (" + tmp + (enumValue ? ".value" : "") + ") {");
    m_ectx.appendTo(output_idx, "\n");
    m_ectx.m_output.scopeStack.push_back({m_ectx.m_output.indentLevel() + 1});

    for (const auto& c : node.m_cases) {
        // Case-метки ветки: по одной на шаблон (несколько элементов одного условия → несколько
        // `case` подряд). После последней метки тело следует сразу ("{" подставит emitBodyNode).
        for (size_t j = 0; j < c.patterns.size(); ++j) {
            m_ectx.appendTo(output_idx, m_ectx.m_output.indentPrefix());
            m_ectx.appendTo(output_idx, "case ");
            if (enumValue) {
                m_ectx.appendTo(output_idx, *enumMemberConstant(c.patterns[j].node.get()));
            } else {
                m_driver.emitExpr(c.patterns[j].node.get());
            }
            m_ectx.appendTo(output_idx, ":");
            if (j + 1 < c.patterns.size()) {
                m_ectx.appendTo(output_idx, "\n");
            }
        }
        // Тело ветки + break (C++ switch «проваливается» без break - обязателен после каждой ветки).
        m_driver.emitBodyNode(c.body, output_idx);
        m_ectx.appendTo(output_idx, "\n");
        m_ectx.appendTo(output_idx, m_ectx.m_output.indentPrefix());
        m_ectx.appendTo(output_idx, "break;");
        m_ectx.appendTo(output_idx, "\n");
    }

    if (node.m_default) {
        m_ectx.appendTo(output_idx, m_ectx.m_output.indentPrefix());
        m_ectx.appendTo(output_idx, "default:");
        m_driver.emitBodyNode(node.m_default, output_idx);
        m_ectx.appendTo(output_idx, "\n");
        m_ectx.appendTo(output_idx, m_ectx.m_output.indentPrefix());
        m_ectx.appendTo(output_idx, "break;");
        m_ectx.appendTo(output_idx, "\n");
    }

    m_ectx.m_output.scopeStack.pop_back();
    m_ectx.appendTo(output_idx, m_ectx.m_output.indentPrefix());
    m_ectx.appendTo(output_idx, "}");
    m_ectx.appendTo(output_idx, "\n");
}

} // namespace trust
