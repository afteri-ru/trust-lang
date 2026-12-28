#include "transpiler/emit/expr_emit.hpp"
#include "transpiler/transpiler.hpp"
#include "transpiler/emit/emit_common.hpp"
#include "ast/ast_nodes.hpp"
#include "ast/value_slots.hpp"
#include "attrs/attr_builtin.hpp"
#include "ast/ident_name.hpp"
#include "ast/kind_dispatch.hpp"
#include "ast/token_type.hpp"
#include "target/target.hpp"
#include "diag/registry.hpp"
#include "diag/base_diags.hpp"
#include "types/type_system.hpp"
#include "types/call.hpp"
#include "types/type/method_key.hpp"
#include "target/runtime_symbols.hpp"
#include "types/intrinsics.hpp"
#include "types/group.hpp"
#include "types/type_id.hpp"
#include "types/typekind.hpp"
#include "types/type/ref_modifiers.hpp"
#include "types/type/ref_operation.hpp"
#include "types/type_data.hpp"
#include "types/names.hpp"
#include "transpiler/emit/diag.hpp"
#include "utils/operator_spelling.hpp"
#include "utils/strings.hpp"
#include <format>
#include <memory>
#include <optional>

namespace trust {

// Целевая проекция member-вызова: C++-имя/форма (member или свободный делегат) по выбранному
// владельцу/целевому контракту (`MethodDelegates`), [target.facts-owner]/[call.single-entity-and-axes]. Единая точка для обычного
// member-вызова, явной instance-формы и альтернатив рантайм-диспетчера. Идентичность метода —
// `DeclId` ([call.single-entity-and-axes]): имя-ключ берётся из spelling объявления (`DeclNodeIndex`) либо из целевого
// факта `DeclCppFacts` (синтетические/builtin-вызовы); повторного поиска в `MethodTable` нет.
ExprEmitter::MethodTargetProjection ExprEmitter::projectMethodTarget(TypeId objType, DeclId methodDecl, TypeId methodOwner) {
    CppEmitContext& ectx = m_ectx;
    EXPECT(methodDecl.isValid() && "projectMethodTarget: chosen method identity (DeclId) is required");
    std::string callee;
    bool freeForm = false;
    std::string keyName;
    const AstNodeBase* declNode = ectx.m_services.declNodes().find(methodDecl);
    if (declNode != nullptr && declNode->is<FuncDecl>()) {
        keyName = methodKeyFromSpelling(requiredText(*declNode)).name;
    } else {
        keyName = std::string(ectx.m_services.declCppFacts().cppNameOf(methodDecl));
    }
    EXPECT(!keyName.empty() && "projectMethodTarget: chosen method identity has no name-form (decl spelling/target fact)");
    const MethodDelegates& delegates = ectx.m_services.target().methodDelegates();
    const auto findByOwner = [&](TypeId owner) -> const std::string* { return owner != INVALID_TYPE_ID ? delegates.findByOwner(owner, keyName) : nullptr; };
    const std::string* del = findByOwner(objType);
    if (del == nullptr) {
        del = findByOwner(methodOwner);
    }
    if (del == nullptr) {
        del = findByOwner(ectx.m_services.readTypes().builtins().abstractBuiltinOf(objType));
    }
    if (del == nullptr) {
        del = findByOwner(ectx.m_services.readTypes().builtins().abstractBuiltinOf(methodOwner));
    }
    if (del == nullptr && ectx.m_services.readTypes().store().isNativeTemplateType(objType)) {
        // Делегаты членов нативного ШАБЛОНА хранятся на АБСТРАКТНОМ шаблоне (члены
        // регистрируются один раз): ищем привязку по владельцу инстанса.
        del = findByOwner(ectx.m_services.readTypes().store().nativeTemplateOwner(objType));
    }
    if (del != nullptr) {
        callee = *del;
        freeForm = del->find("::") != std::string::npos;
    } else {
        callee = keyName; // структурный ключ → C++-имя члена (size/front/...)
    }
    if (freeForm) {
        return MethodTargetProjection{std::move(callee), true};
    }
    if (op::isOperatorFunctionName(callee)) {
        callee = ectx.cppName(callee, CppEntityKind::kOperator);
    } else if (objType != INVALID_TYPE_ID && ectx.m_services.readTypes().store().isRecordType(objType) && !callee.empty()) {
        callee = utils::nameToCpp(callee);
    }
    return MethodTargetProjection{std::move(callee), false};
}

ExprEmitter::CalleeProjection ExprEmitter::projectCallee(const CallSelection& selection) {
    EXPECT(selection.callee().isValid() && "projectCallee: call selection has no callee identity ([call.single-entity-and-axes])");
    CalleeProjection out;
    if (isQualifiedStaticCall(selection.axes())) {
        const TypeId owner = selection.methodOwner();
        EXPECT(owner != INVALID_TYPE_ID && "projectCallee: qualified static call requires selection.methodOwner ([call.single-entity-and-axes])");
        if (owner == INVALID_TYPE_ID) {
            return out;
        }
        const std::optional<std::string> ownerCpp = m_driver.m_names.emitTypeName(owner);
        if (!ownerCpp.has_value()) {
            return out; // диагностика уже выдана единым принтером типа
        }
        const MethodTargetProjection member = projectMethodTarget(owner, selection.callee(), selection.methodOwner());
        EXPECT(!member.freeForm && "projectCallee: qualified static call cannot delegate to a free function");
        const TypeReadModel& reg = m_ectx.m_services.readTypes();
        out.cppName = *ownerCpp + "::" + std::string(utils::shortNameOf(utils::bareName(member.callee)));
        out.native = reg.store().isNativeClassType(owner) || reg.store().isNativeTemplateType(owner);
        return out;
    }
    if (isImplicitMemberCall(selection)) {
        const MethodTargetProjection target = projectMethodTarget(selection.methodOwner(), selection.callee(), selection.methodOwner());
        EXPECT(!target.freeForm && "projectCallee: implicit member call cannot delegate to a free function");
        out.cppName = target.callee;
        return out;
    }
    const FreeFunctionCalleeProjection freeProjection = projectFreeFunctionCallee(selection.callee());
    out.cppName = freeProjection.cppName;
    out.native = freeProjection.native;
    return out;
}

// Доступ к элементу словаря: имя/статический индекс (MemberAccess) или динамический индекс
// (ArrayAccess). Для конкретного типа поля - obj.at(key).getAs<Cpp>() (типизированный доступ
// к значению: быстрая ветка носителя); для Any/неизвестного - obj.at(key) (Any,
// дальше any_to в касте).
bool ExprEmitter::emitDictElementAccess(const Binary& n) {
    // Заголовки Dict-типа записаны при объявлении/создании объекта (emitTypeName/resolveCppTypeId);
    // здесь - только тип поля через emitTypeName (единая точка сбора).
    const TypeId rt = n.resultType.getTypeId();
    const bool concrete = (rt != INVALID_TYPE_ID && !isAnyType(rt, m_ectx.m_services.readTypes()));
    std::string concreteCpp;
    if (concrete) {
        if (auto cpp = m_driver.m_names.emitTypeName(rt)) {
            concreteCpp = std::move(*cpp);
        }
    }
    // объект
    if (n.m_left) {
        m_driver.emitExpr(n.m_left.get());
    } else {
        m_ectx.append("{}");
    }
    m_ectx.append(".at(");
    // ключ
    if (n.kind() == ParserToken::Kind::MemberAccess && n.m_right && n.m_right->kind() == ParserToken::Kind::IntLiteral) {
        m_driver.emitExpr(n.m_right.get()); // статический индекс: d.1 → at(1)
    } else if (n.kind() == ParserToken::Kind::MemberAccess && n.m_right) {
        // Имя поля: d.two → at("two").
        m_ectx.append("\"" + utils::escapeCppString(requiredText(*n.m_right)) + "\"");
    } else if (n.m_right) {
        m_driver.emitExpr(n.m_right.get()); // динамический индекс: d[expr] → at(expr)
    } else {
        FAULT("dict element access without a key or index (AST contract)");
    }
    m_ectx.append(")");
    if (concrete && !concreteCpp.empty()) {
        // Типизированный доступ к значению по C++-типу (быстрая ветка носителя).
        m_ectx.append(".getAs<" + concreteCpp + ">()");
    }
    return concrete;
}

// `<typeCpp>::<memberCpp>` (+ `(args)` при вызове). Единая точка эмиссии тип-уровневого доступа
// к члену; ветки различаются только способом получить C++-имя типа и C++-имя члена.
void ExprEmitter::emitTypeQualifiedMember(const std::string& typeCpp, std::string memberCpp, const CallExpr* call) {
    m_ectx.append(typeCpp);
    m_ectx.append("::");
    m_ectx.append(memberCpp);
    if (call != nullptr) {
        m_ectx.append("(");
        emitCallArgs(*call);
    }
}

// Статический член нативного класса: C++-имя печатается по типу-владельцу (`m_nativeOwner`), а не
// манглингом trust-имени; `emitTypeName` добавляет типовые аргументы и инклуд владельца (on-use).
void ExprEmitter::emitNativeStaticMember(TypeId owner, std::string_view trustName) {
    const auto typeCpp = m_driver.m_names.emitTypeName(owner);
    if (!typeCpp) {
        return; // диагностика уже выдана единым принтером типа
    }
    emitTypeQualifiedMember(*typeCpp, std::string(utils::shortNameOf(utils::bareName(trustName))), nullptr);
}

// Доступ к элементу словаря по имени или статическому индексу: d.two / d.1.
// Вызов метода на объекте (obj.method(args)) - нативный член C++-объекта, вставляется как есть.
ExprEmitter::FreeFunctionCalleeProjection ExprEmitter::projectFreeFunctionCallee(DeclId decl) {
    FreeFunctionCalleeProjection out;
    if (!decl.isValid()) {
        FAULT("free extension call has no resolved declaration (DeclId)");
        return out;
    }
    const AstNodeBase* declNode = m_ectx.m_services.declNodes().find(decl);
    const std::string_view nativeName = m_ectx.m_services.declCppFacts().cppNameOf(decl);
    if (!nativeName.empty()) {
        out.cppName = std::string(nativeName);
        if (declNode != nullptr) {
            if (declNode->isFilePrivate()) {
                out.cppName += m_ectx.internalNameSuffix(declNode->module);
            } else if (declNode->visibility == AstNodeBase::Visibility::Protected) {
                out.cppName += m_ectx.internalProtectedNameSuffix(declNode->module);
            }
        }
        out.native = true;
        return out;
    }
    // Встроенная операция-runtime-символ: C++-имя — целевой факт `target` по RuntimeSymbolId,
    // выведенному из записи `Callable` по `DeclId` (без второго хранилища имени, [fact.owner]/[target.facts-owner]).
    if (const BuiltinOp* builtin = m_ectx.m_services.readTypes().callables().builtinOpOf(decl); builtin != nullptr && builtin->runtime().has_value()) {
        out.cppName = std::string(runtimeSymbolName(*builtin->runtime()));
        return out;
    }
    const std::string_view projected = m_ectx.m_declFacts.functionCppNameOf(decl);
    if (!projected.empty()) {
        out.cppName = std::string(projected);
        out.defaultScope = std::string(m_ectx.m_declFacts.functionScopeOf(decl));
        return out;
    }
    // Объявление ИМПОРТИРОВАННОГО/стандартного модуля в этой единице не эмитится — C++-имя
    // проецируется из объявления и его namespace-пути (владелец — запись реестра `DeclId`).
    if (declNode != nullptr && declNode->is<FuncDecl>()) {
        const TypeReadModel& reg = m_ectx.m_services.readTypes();
        std::string nsCpp;
        if (reg.callables().contains(decl)) {
            nsCpp = namespaceCppPath(reg, reg.callables().get(decl).namespacePath);
        }
        std::string shortName = std::string(utils::shortNameOf(requiredText(*declNode)));
        out.cppName = nsCpp.empty() ? m_ectx.cppName(shortName, CppEntityKind::kFunction) : nsCpp + "::" + m_ectx.cppName(shortName, CppEntityKind::kFunction);
        if (declNode->isFilePrivate()) {
            out.cppName += m_ectx.internalNameSuffix(declNode->module);
        } else if (declNode->visibility == AstNodeBase::Visibility::Protected) {
            out.cppName += m_ectx.internalProtectedNameSuffix(declNode->module);
        }
        out.defaultScope = nsCpp;
        return out;
    }
    FAULT("free extension call: C++ name is not materialized for its declaration");
    return out;
}

void ExprEmitter::visit_MemberAccess(const Binary& n) {
    // Перегружаемый `.` (`_dot_`): семантика уже разрешила вызов; кодоген печатает готовый вызов
    // именованной реализации (в C++ `operator.` не существует): `(obj)._dot_("name")[ (args) ]`.
    if (isOperatorCall(ast::callSiteOf(n).axes())) {
        EXPECT(ast::callSiteOf(n).callee().isValid() && "dot operator: operator selection has no DeclId ([call.single-entity-and-axes])");
        const std::string cppOp = m_ectx.operatorCppName(spell::kMember, std::string_view{});
        EXPECT(!cppOp.empty() && "dot operator: missing C++ implementation name");
        const CallExpr* call = nullptr;
        std::string memberName;
        if (n.m_right && n.m_right->kind() == ParserToken::Kind::CallExpr) {
            call = n.m_right->as<CallExpr>();
            memberName = (call != nullptr && call->m_callee) ? std::string(requiredText(*call->m_callee)) : std::string();
        } else if (n.m_right) {
            memberName = std::string(requiredText(*n.m_right));
        }
        m_ectx.append("((");
        if (n.m_left) {
            m_driver.emitExpr(n.m_left.get());
        } else {
            m_ectx.append("{}");
        }
        m_ectx.append(")." + cppOp + "(\"");
        m_ectx.append(utils::escapeCppString(memberName));
        m_ectx.append("\"))");
        if (call != nullptr) {
            m_ectx.append("(");
            emitCallArgsWithCasts(*call, std::string_view{});
        }
        return;
    }
    // Получатель-строковый литерал (`"ab".size()`): материализуем его в typed-значение
    // (C-строка `"ab"` не имеет членов в C++).
    const auto isStringLiteralKind = [](ParserToken::Kind k) {
        return k == ParserToken::Kind::StrChar || k == ParserToken::Kind::StrWChar || k == ParserToken::Kind::StrTChar || k == ParserToken::Kind::StrChar8 ||
               k == ParserToken::Kind::StrChar16 || k == ParserToken::Kind::StrChar32;
    };
    const auto emitMemberObject = [&](const AstNodeBase* obj) {
        if (obj != nullptr && isStringLiteralKind(obj->kind())) {
            if (auto cpp = m_driver.m_names.emitTypeName(n.lhsType.getTypeId()); cpp.has_value() && !cpp->empty()) {
                m_ectx.append(*cpp + "(");
                m_driver.emitExpr(obj);
                m_ectx.append(")");
                return;
            }
        }
        m_driver.emitExpr(obj);
    };
    // Тип, обозначенный левым операндом-именем (enum/variant/native class), материализован
    // семантикой в `IdentName::resolvedTypeId`; кодоген НЕ резолвит имя типа в реестре.
    // Левый-имя типа — обычное имя (`C`) ИЛИ узел-типа в value-позиции (`:Type<...>`, Kind TypeName).
    const bool leftIsNameNode = n.m_left && (n.m_left->kind() == ParserToken::Kind::Ident || n.m_left->kind() == ParserToken::Kind::TypeName);
    const auto* leftIdent = leftIsNameNode ? n.m_left->as<IdentName>() : nullptr;
    const TypeId typeNameId = (leftIdent != nullptr && leftIdent->isTypeName()) ? leftIdent->resolvedTypeId : INVALID_TYPE_ID;
    // Доступ к enum через имя типа: Color.RED → c_Color::RED; Color.count()/fromName(...) →
    // c_Color::count()/... (тип-уровневые методы; члены и методы - статические члены структуры).
    if (leftIsNameNode) {
        if (typeNameId != INVALID_TYPE_ID) {
            if (isEnumType(typeNameId, m_ectx.m_services.readTypes())) {
                auto enumCpp = m_driver.m_names.emitTypeName(typeNameId);
                if (!enumCpp) {
                    return; // диагностика уже выдана единым принтером типа
                }
                if (n.m_right && n.m_right->kind() == ParserToken::Kind::CallExpr) {
                    const auto& call = static_cast<const CallExpr&>(*n.m_right);
                    const DeclId calleeId = ast::callSiteOf(call).callee();
                    const std::string_view calleeName = m_ectx.m_services.declCppFacts().cppNameOf(calleeId);
                    if (isCRepresentationEnum(typeNameId, m_ectx.m_services.readTypes()) && m_ectx.m_services.declNodes().find(calleeId) == nullptr &&
                        isEnumHelperMethodName(calleeName)) {
                        m_ectx.append(cEnumHelperCpp(*enumCpp, isNestedTypeInOwner(m_ectx.m_services.readTypes(), typeNameId), calleeName) + "(");
                        emitCallArgs(call);
                        return;
                    }
                    const CalleeProjection projection = projectCallee(ast::callSiteOf(call).selection());
                    if (projection.cppName.empty()) {
                        return;
                    }
                    m_ectx.append(projection.cppName + "(");
                    emitCallArgs(call);
                    return;
                }
                // Член enum: Color.RED → c_Color::RED.
                emitTypeQualifiedMember(*enumCpp, utils::cppIdent(requiredText(*n.m_right)), nullptr);
                return;
            }
            if (isVariantType(typeNameId, m_ectx.m_services.readTypes())) {
                auto varCpp = m_driver.m_names.emitTypeName(typeNameId);
                if (!varCpp) {
                    return;
                }
                const auto* vd = m_ectx.m_services.readTypes().store().getTypeDataAs<VariantTypeData>(typeNameId);
                if (n.m_right && n.m_right->kind() == ParserToken::Kind::CallExpr) {
                    const auto& call = static_cast<const CallExpr&>(*n.m_right);
                    std::string mname = call.m_callee ? std::string(requiredText(*call.m_callee)) : std::string();
                    // Конструирование значения-варианта: `Shape.Member(args)` → `<V>::make<I>(args...)`.
                    const std::optional<int64_t> idx = vd ? vd->alternativeIndexOf(mname) : std::nullopt;
                    if (idx) {
                        m_driver.m_includes.recordRequiredInclude("@trust/variant.hpp");
                        m_ectx.append(*varCpp + "::template make<" + std::to_string(*idx) + ">(");
                        emitCallArgsWithCasts(call, *varCpp);
                        return;
                    }
                    // Тип-уровневый метод (`Shape.count()`) → `<V>::count()` (проекция по selection).
                    const CalleeProjection projection = projectCallee(ast::callSiteOf(call).selection());
                    if (projection.cppName.empty()) {
                        return;
                    }
                    m_ectx.append(projection.cppName + "(");
                    emitCallArgs(call);
                    return;
                }
                // Bare-альтернатива как значение: `Shape.Empty` → `<V>::make<I>()` (без payload).
                {
                    const std::optional<int64_t> idx = (n.m_right && vd) ? vd->alternativeIndexOf(requiredText(*n.m_right)) : std::nullopt;
                    if (idx) {
                        m_driver.m_includes.recordRequiredInclude("@trust/variant.hpp");
                        m_ectx.append(*varCpp + "::template make<" + std::to_string(*idx) + ">()");
                        return;
                    }
                }
                // Константа-член: Value.RED → c_Value::c_RED (тип значения).
                emitTypeQualifiedMember(*varCpp, utils::cppIdent(requiredText(*n.m_right)), nullptr);
                return;
            }
        }
        // Доступ к СТАТИЧЕСКОМУ члену record-типа `Type.CONST` (тип-уровневый доступ): эмитим
        // `<C++-имя типа>::<member>` (проекция владельца), а не доступ к полю объекта.
        if (typeNameId != INVALID_TYPE_ID && m_ectx.m_services.readTypes().store().isRecordType(typeNameId)) {
            const CallExpr* call = nullptr;
            std::string mname;
            if (n.m_right && n.m_right->kind() == ParserToken::Kind::CallExpr) {
                call = static_cast<const CallExpr*>(n.m_right.get());
                mname = call->m_callee ? std::string(requiredText(*call->m_callee)) : std::string();
            } else if (n.m_right) {
                mname = std::string(requiredText(*n.m_right));
            }
            // Левый операнд — имя типа record: доступ к статическому члену (`<Type>::member`)
            // отмечен семантикой (`resolvedStaticOwner`); иначе это квалификация поля именем базы
            // (`Base.field` из тела наследника) — её обрабатывает ветка поля ниже.
            const bool staticAccess = leftIdent != nullptr && leftIdent->resolvedStaticOwner != INVALID_TYPE_ID;
            const bool staticCall = (call != nullptr) ? isQualifiedStaticCall(ast::callSiteOf(*call).axes()) : staticAccess;
            if (!mname.empty() && staticCall) {
                if (call != nullptr && ast::callSiteOf(*call).callee().isValid()) {
                    const CalleeProjection projection = projectCallee(ast::callSiteOf(*call).selection());
                    if (projection.cppName.empty()) {
                        return;
                    }
                    m_ectx.append(projection.cppName + "(");
                    emitCallArgsWithCasts(*call);
                    return;
                }
                auto typeCpp = m_driver.m_names.emitTypeName(typeNameId);
                if (!typeCpp) {
                    return;
                }
                emitTypeQualifiedMember(*typeCpp, std::string(utils::shortNameOf(utils::bareName(mname))), call);
                return;
            }
        }
        // Доступ к СТАТИЧЕСКОМУ члену нативного класса `Cls.field` / `Cls.st(...)`: левый операнд -
        // ИМЯ ТИПА (нативный класс) → эмитим `<C++-имя типа>::<name>` (инклуд on-use) тем же
        // принтером типа, что и остальные тип-уровневые доступы.
        // Инстанс-член через имя типа семантика отклоняет до кодогена, поэтому здесь только статика.
        // Нативный класс ИЛИ нативный ШАБЛОН-инстанс (`my::P.make()` при `:P ::- :p<Int32,Int8>`).
        if (typeNameId != INVALID_TYPE_ID &&
            (m_ectx.m_services.readTypes().store().isNativeClassType(typeNameId) || m_ectx.m_services.readTypes().store().isNativeTemplateType(typeNameId))) {
            const CallExpr* call = nullptr;
            std::string mname;
            if (n.m_right && n.m_right->kind() == ParserToken::Kind::CallExpr) {
                call = static_cast<const CallExpr*>(n.m_right.get());
                mname = call->m_callee ? std::string(requiredText(*call->m_callee)) : std::string();
            } else if (n.m_right) {
                mname = std::string(requiredText(*n.m_right));
            }
            if (call != nullptr && ast::callSiteOf(*call).callee().isValid()) {
                const CalleeProjection projection = projectCallee(ast::callSiteOf(*call).selection());
                if (projection.cppName.empty()) {
                    return;
                }
                m_ectx.append(projection.cppName + "(");
                emitCallArgs(*call);
                return;
            }
            const auto typeCpp = m_driver.m_names.emitTypeName(typeNameId);
            if (!typeCpp) {
                return;
            }
            emitTypeQualifiedMember(*typeCpp, std::string(utils::shortNameOf(utils::bareName(mname))), call);
            return;
        }
    }
    // Извлечение payload из ЗНАЧЕНИЯ-варианта `v.Member` (член-АЛЬТЕРНАТИВА): `std::get<I>((v).value)`.
    // Тип-уровневый доступ (`Shape.Member` по имени типа) обработан выше; здесь только значение.
    if (n.m_right && n.m_right->kind() == ParserToken::Kind::Ident) {
        const TypeId objType =
            (n.lhsType.getTypeId() != INVALID_TYPE_ID) ? m_ectx.m_services.readTypes().store().desugaredTypeId(n.lhsType.getTypeId()) : INVALID_TYPE_ID;
        if (objType != INVALID_TYPE_ID && isVariantType(objType, m_ectx.m_services.readTypes())) {
            const auto* vd = m_ectx.m_services.readTypes().store().getTypeDataAs<VariantTypeData>(objType);
            const std::optional<int64_t> idx = vd ? vd->alternativeIndexOf(requiredText(*n.m_right)) : std::nullopt;
            if (idx) {
                m_driver.m_includes.recordRequiredInclude("@trust/variant.hpp");
                m_ectx.append("std::get<" + std::to_string(*idx) + ">((");
                emitMemberObject(n.m_left.get());
                m_ectx.append(").value)");
                return;
            }
        }
    }

    if (n.m_right && n.m_right->kind() == ParserToken::Kind::CallExpr) {
        const auto& call = static_cast<const CallExpr&>(*n.m_right);
        // [call.runtime-dispatch]: план закрытого рантайм-выбора по типу получателя (Variant/набор/закрытая
        // иерархия) — генерируемое ветвление с прямыми вызовами выбранных реализаций.
        if (call.runtimeDispatch.active()) {
            emitRuntimeDispatch(n, call);
            return;
        }
        // `x.f(y)` разрешён как вызов свободной функции/расширения ([call.single-resolver]): получатель — первый
        // bound-аргумент (общий путь печати аргументов и приведений), callee — квалифицированное
        // trust-имя выбранной функции. Класс/тип получателя не меняется.
        if (isFreeExtensionCall(ast::callSiteOf(call).selection())) {
            // Свободная функция/расширение ([call.single-resolver]): C++-имя проецируется по `selection.callee()`
            // (`DeclId`) — native через target-факт объявления, trust через `DeclFacts`.
            const FreeFunctionCalleeProjection projection = projectFreeFunctionCallee(ast::callSiteOf(call).callee());
            const bool nativeExtension = projection.native;
            std::string calleeCpp = projection.cppName;
            m_ectx.append(calleeCpp);
            const std::span<const TypeId> templateArguments = ast::callSiteOf(call).templateArguments();
            if (!templateArguments.empty() && (!nativeExtension || ast::callSiteOf(call).isExplicitTemplateArgsRequired())) {
                emitTemplateTypeArgList(templateArguments);
            }
            m_ectx.append("(");
            emitCallArgsWithCasts(call, projection.defaultScope);
            return;
        }
        if (call.m_callee) {
            // Метод на объекте: (объект).<member>(args); имя/форма — из `projectMethodTarget`
            // (`selection.callee()` + владелец). const-вызов `obj.method^()` - attr::Const на ВЫЗОВЕ
            // (convertAttrsToNode/CallExpr) → const_cast<const T&>(obj) (const-перегрузка).
            // const_cast-тип T - из TypeId объекта (`n.lhsType`), кодген не восстанавливает его локально.
            TypeId objType =
                (n.lhsType.getTypeId() != INVALID_TYPE_ID) ? m_ectx.m_services.readTypes().store().desugaredTypeId(n.lhsType.getTypeId()) : INVALID_TYPE_ID;
            // CPlain-enum: синтетические helper-методы (count/fromName/fromValue) — свободные функции /
            // статические члены владельца, а не методы C++-enum: проекция без `(obj).`.
            {
                const DeclId calleeId = ast::callSiteOf(call).callee();
                const std::string_view calleeName = m_ectx.m_services.declCppFacts().cppNameOf(calleeId);
                if (objType != INVALID_TYPE_ID && isCRepresentationEnum(objType, m_ectx.m_services.readTypes()) &&
                    m_ectx.m_services.declNodes().find(calleeId) == nullptr && isEnumHelperMethodName(calleeName)) {
                    if (auto enumCpp = m_driver.m_names.emitTypeName(objType); enumCpp.has_value()) {
                        m_ectx.append(cEnumHelperCpp(*enumCpp, isNestedTypeInOwner(m_ectx.m_services.readTypes(), objType), calleeName) + "(");
                        emitCallArgsWithCasts(call, *enumCpp);
                        return;
                    }
                }
            }
            // Нативное имя: делегат реализации builtin ищется по КАНОНИЧЕСКОМУ ключу метода
            // (`mi->key.name`): алиасы пользовательских типов наследуют реализацию цели; второе имя
            // builtin (`length`) — отдельная запись с собственной привязкой `.src`.
            // Форма и C++-имя метода — единая целевая проекция (member / свободный делегат,
            // target-кодек имени), [target.facts-owner]/[call.single-entity-and-axes]. Идентичность выбранного метода — `selection.callee()`
            // ([call.single-entity-and-axes]).
            const MethodTargetProjection methodTarget = projectMethodTarget(objType, ast::callSiteOf(call).callee(), ast::callSiteOf(call).methodOwner());
            std::string native = methodTarget.callee;
            const bool freeForm = methodTarget.freeForm;
            // Свободная функция РАСШИРЕНИЯ: делегат `%trust::fn` — эмитим `<fn>((obj), args...)`
            // (не C++-метод объекта). Единая форма для добавленных членов без изменения ABI класса.
            std::string defaultScope;
            if (objType != INVALID_TYPE_ID) {
                if (auto cpp = m_driver.m_names.emitTypeName(objType)) {
                    defaultScope = std::move(*cpp);
                }
            }
            if (freeForm) {
                const auto emitFreeFormCall = [&]() {
                    m_ectx.append("(" + native + "(");
                    m_ectx.append("(");
                    emitMemberObject(n.m_left.get());
                    m_ectx.append(")");
                    const std::size_t argCount = ast::argumentCount(call);
                    if (argCount > 0) {
                        m_ectx.append(", ");
                    }
                    // `emitCallArgsWithCasts` ВСЕГДА закрывает `)` вызова — не добавляем своё.
                    emitCallArgsWithCasts(call, defaultScope);
                    m_ectx.append(")");
                };
                if (emitMethodWithMaterializedDeps(call, defaultScope, emitFreeFormCall)) {
                    return;
                }
                emitFreeFormCall();
                return;
            }
            // Пользовательский Record-тип: C++-имя уже приведено целевой проекцией.
            // const-вызов `obj.method^()` - attr::Const на вызове.
            const bool constCall = call.as_attr() && call.as_attr()->has_attr(m_ectx.m_services.attrs(), attr::Const);
            const auto emitMethodCall = [&]() {
                if (native == "has_value" && objType != INVALID_TYPE_ID) {
                    const auto& store = m_ectx.m_services.readTypes().store();
                    const TypeId canonical = store.desugaredTypeId(objType);
                    const std::optional<RefType> rt = typeRefOf(canonical);
                    // Handle-виды (таблица RefType × операция: init-tracking) — единая точка
                    // `trust::has_value(x)` (перегрузки для std/guarded); кодоген не ветвится по виду.
                    if (refOperationRule(rt, RefOperation::kInitTracking).allowed) {
                        m_ectx.append("trust::has_value(");
                        emitMemberObject(n.m_left.get());
                        m_ectx.append(")");
                        return;
                    }
                }
                if (constCall) {
                    m_ectx.append("const_cast<const ");
                    m_ectx.append(m_driver.m_names.resolveCppTypeId(objType).first);
                    m_ectx.append("&>(");
                    emitMemberObject(n.m_left.get());
                    m_ectx.append(")");
                } else {
                    m_ectx.append("(");
                    emitMemberObject(n.m_left.get());
                    m_ectx.append(")");
                }
                m_ectx.append(".");
                // Зависимый объект (внутри шаблона, напр. `Box<U>`): для явного вызова члена-шаблона
                // C++ требует disambiguator `template` перед именем (`b.template get<T>()`).
                const std::span<const TypeId> templateArguments = ast::callSiteOf(call).templateArguments();
                const bool explicitTemplateArgs = ast::callSiteOf(call).isExplicitTemplateArgsRequired();
                if (explicitTemplateArgs && !templateArguments.empty() && objType != INVALID_TYPE_ID) {
                    std::vector<TypeId> objTemplateParams;
                    collectTemplateParams(m_ectx.m_services.readTypes(), objType, objTemplateParams);
                    if (!objTemplateParams.empty()) {
                        m_ectx.append("template ");
                    }
                }
                m_ectx.append(native);
                // Привязка из целевого типа (C++-вывод из аргументов её не даёт): печатаем явные
                // типовые аргументы метода `obj.m<T>(...)`.
                if (explicitTemplateArgs && !templateArguments.empty()) {
                    m_ectx.append("<");
                    for (size_t i = 0; i < templateArguments.size(); ++i) {
                        if (i > 0) {
                            m_ectx.append(", ");
                        }
                        auto cpp = m_driver.m_names.emitTypeName(templateArguments[i]);
                        if (!cpp) {
                            FAULT("unable to generate C++ type for template argument");
                            return;
                        }
                        m_ectx.append(*cpp);
                    }
                    m_ectx.append(">");
                }
                m_ectx.append("(");
                emitCallArgsWithCasts(call, defaultScope);
            };
            if (emitMethodWithMaterializedDeps(call, defaultScope, emitMethodCall)) {
                return;
            }
            emitMethodCall();
            return;
        }
    }
    if (n.tupleIndex >= 0) {
        emitTupleElementAccess(n);
        return;
    }
    // Поле НАТИВНОГО класса: `obj.field` - правый операнд Ident (не вызов), объект - нативный
    // класс (Group::kNativeClass). Эмитим `(obj).field` (проекция владельца), а не словарный
    // `.at("...")`. Тип объекта (lhsType) ставит семантика; имя типа в кодогене не резолвится.
    if (n.m_right && n.m_right->kind() == ParserToken::Kind::Ident) {
        TypeId objType =
            (n.lhsType.getTypeId() != INVALID_TYPE_ID) ? m_ectx.m_services.readTypes().store().desugaredTypeId(n.lhsType.getTypeId()) : INVALID_TYPE_ID;
        if (objType != INVALID_TYPE_ID &&
            (m_ectx.m_services.readTypes().store().isNativeClassType(objType) || m_ectx.m_services.readTypes().store().isNativeTemplateType(objType))) {
            std::string fname(requiredText(*n.m_right));
            m_ectx.append("(");
            emitMemberObject(n.m_left.get());
            m_ectx.append(").");
            m_ectx.append(fname);
            return;
        }
        // Поле record-типа ЛИБО требование структурной границы-образца (`<T ~~ ( n: Int32, )>`):
        // прямой доступ `(obj).field` (для границы поле предоставляет тип-аргумент).
        const bool fieldView = objType != INVALID_TYPE_ID && (m_ectx.m_services.readTypes().store().isRecordType(objType) ||
                                                              m_ectx.m_services.readTypes().store().getTypeDataAs<RequirementTypeData>(objType) != nullptr);
        if (fieldView) {
            std::string fname = cppName(m_ectx.m_services.readTypes(), requiredText(*n.m_right), CppEntityKind::kField);
            // Квалификация поля ИМЕНЕМ БАЗЫ (`Base.field` из тела наследника, §4.7.1): слева —
            // ИМЯ ТИПА, а не объект-выражение. Легальна только как база текущего объекта, поэтому
            // C++-форма — `(*this).<Base>::<field>` (у `Base` нет значения-объекта; `(Base).field`
            // давало невалидный C++ `expected expression`).
            if (leftIsNameNode && typeNameId != INVALID_TYPE_ID && m_ectx.m_services.readTypes().store().isRecordType(typeNameId)) {
                const std::string& selfExpr = m_ectx.m_output.selfExpr;
                if (selfExpr.empty()) {
                    FAULT("base-qualified field '{}' is only valid inside a member function", requiredText(*n.m_right));
                    return;
                }
                auto baseCpp = m_driver.m_names.emitTypeName(typeNameId);
                if (!baseCpp) {
                    return; // диагностика уже выдана единым принтером типа
                }
                m_ectx.append(selfExpr + "." + *baseCpp + "::" + fname);
                return;
            }
            m_ectx.append("(");
            emitMemberObject(n.m_left.get());
            m_ectx.append(").");
            m_ectx.append(fname);
            return;
        }
    }
    emitDictElementAccess(n);
}

// `obj?.field` (SafeField): объект — `Optional<Record>`; результат — `Optional<поле>` (значение поля
// либо пусто). C++-тип результата — `std::optional<F>` (берётся как единый C++-тип результата,
// без отдельного разворачивания F). Объект вычисляется РОВНО один раз (лямбда).
void ExprEmitter::visit_SafeField(const Binary& n) {
    const auto optCpp = m_driver.m_names.emitTypeName(n.resultType.getTypeId());
    if (!optCpp) {
        FAULT("unable to generate C++ type for '?.' field access");
        return;
    }
    m_driver.m_includes.recordUsedType(optionalBuiltinType(m_ectx.m_services.readTypes()));
    const std::string fname = cppName(m_ectx.m_services.readTypes(), requiredText(*n.m_right), CppEntityKind::kField);
    emitSingleEval(n.m_left.get(), "__sf", *optCpp,
                   [&] { m_ectx.append("if (!__sf.has_value()) return " + *optCpp + "(); return " + *optCpp + "((*__sf)." + fname + ");"); });
}

// [call.runtime-dispatch]: закрытый рантайм-выбор по типу получателя. Диспетчер не является сущностью языка —
// план на узле вызова (семантика) печатается как генерируемое ветвление; получатель
// вычисляется ровно один раз (лямбда `emitSingleEval`).
void ExprEmitter::emitRuntimeDispatch(const Binary& n, const CallExpr& call) {
    const RuntimeDispatchPlan& plan = call.runtimeDispatch;
    const std::size_t argc = ast::argumentCount(call);
    const TypeId resultType = n.resultType.getTypeId();
    std::string retCpp;
    if (resultType != INVALID_TYPE_ID) {
        const auto cppRet = m_driver.m_names.emitTypeName(resultType);
        if (cppRet.has_value() && !cppRet->empty() && *cppRet != "void") {
            retCpp = *cppRet;
        }
    }
    if (plan.kind == RuntimeDispatchKind::kVariant) {
        m_driver.m_includes.recordRequiredInclude("@trust/variant.hpp");
    } else if (plan.kind == RuntimeDispatchKind::kTypeSet) {
        m_driver.m_includes.recordRequiredInclude("#include <variant>");
    } else {
        FAULT("runtime dispatch plan has an unsupported kind");
    }
    m_driver.m_includes.recordRequiredInclude("#include <stdexcept>");

    emitSingleEval(n.m_left.get(), "__td", retCpp, [&] {
        const auto emitFreeCallee = [&](const RuntimeDispatchAlternative& alt) {
            const FreeFunctionCalleeProjection projection = projectFreeFunctionCallee(alt.selection.callee());
            m_ectx.append(projection.cppName);
            const std::span<const TypeId> templateArguments = alt.resolution.templateArguments();
            if (!templateArguments.empty() && (!projection.native || alt.resolution.isExplicitTemplateArgsRequired())) {
                emitTemplateTypeArgList(templateArguments);
            }
        };
        const auto emitArgs = [&](const RuntimeDispatchAlternative& alt) {
            for (std::size_t i = 0; i < argc; ++i) {
                const AstNodeBase* value = ast::argumentValueAt(call, i);
                EXPECT(value != nullptr && "runtime dispatch argument has no value");
                if (i != 0) {
                    m_ectx.append(", ");
                }
                const std::span<const TypeId> casts = alt.resolution.argumentCasts();
                const TypeId castTarget = i < casts.size() ? casts[i] : INVALID_TYPE_ID;
                emitCastBoundValue(value, castTarget);
            }
        };
        const auto emitBranch = [&](const RuntimeDispatchAlternative& alt, auto&& emitReceiver) {
            m_ectx.append("return ");
            if (isFreeExtensionCall(alt.selection)) {
                emitFreeCallee(alt);
                m_ectx.append("(");
                emitReceiver();
                if (argc > 0) {
                    m_ectx.append(", ");
                }
                emitArgs(alt);
                m_ectx.append("); ");
            } else {
                const TypeId altType = m_ectx.m_services.readTypes().store().desugaredTypeId(alt.alternative);
                EXPECT(alt.selection.callee().isValid() && "runtime dispatch method alternative requires a declaration identity");
                const MethodTargetProjection target = projectMethodTarget(altType, alt.selection.callee(), alt.selection.methodOwner());
                if (target.freeForm) {
                    m_ectx.append(target.callee);
                    m_ectx.append("(");
                    emitReceiver();
                    if (argc > 0) {
                        m_ectx.append(", ");
                    }
                    emitArgs(alt);
                    m_ectx.append("); ");
                } else {
                    m_ectx.append("(");
                    emitReceiver();
                    m_ectx.append(").");
                    m_ectx.append(target.callee);
                    const std::span<const TypeId> templateArguments = alt.resolution.templateArguments();
                    if (!templateArguments.empty()) {
                        emitTemplateTypeArgList(templateArguments);
                    }
                    m_ectx.append("(");
                    emitArgs(alt);
                    m_ectx.append("); ");
                }
            }
        };
        if (plan.kind == RuntimeDispatchKind::kVariant) {
            m_ectx.append("switch (__td.value.index()) { ");
            for (const RuntimeDispatchAlternative& alt : plan.alternatives) {
                m_ectx.append("case " + std::to_string(alt.alternativeIndex) + ": ");
                emitBranch(alt, [&] { m_ectx.append("std::get<" + std::to_string(alt.alternativeIndex) + ">(__td.value)"); });
            }
            m_ectx.append("default: throw ::std::logic_error(\"runtime dispatch: unreachable variant alternative\"); }");
        } else if (plan.kind == RuntimeDispatchKind::kTypeSet) {
            m_ectx.append("switch (__td.index()) { ");
            for (const RuntimeDispatchAlternative& alt : plan.alternatives) {
                m_ectx.append("case " + std::to_string(alt.alternativeIndex) + ": ");
                emitBranch(alt, [&] { m_ectx.append("std::get<" + std::to_string(alt.alternativeIndex) + ">(__td)"); });
            }
            m_ectx.append("default: throw ::std::logic_error(\"runtime dispatch: unreachable type-set alternative\"); }");
        } else {
            FAULT("runtime dispatch plan has an unsupported kind");
        }
    });
}

} // namespace trust
