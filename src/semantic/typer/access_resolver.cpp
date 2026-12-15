#include "types/type_read.hpp"
#include "semantic/typer/access_resolver.hpp"
#include "semantic/typer/variant_access.hpp"
#include "semantic/typer/member_access.hpp"
#include "semantic/core/name_resolution.hpp"
#include "semantic/typer/ellipsis.hpp"
#include "semantic/typer/overload_call.hpp"
#include "semantic/typer/operator_resolve.hpp"
#include "semantic/typer/call_binding.hpp"
#include "types/call.hpp"
#include "types/group.hpp"
#include "types/type_data.hpp"
#include "semantic/verify/format_check.hpp"
#include "semantic/typer/tensor_source_check.hpp"
#include "semantic/solver.hpp"
#include "symbols/symbol_table.hpp"
#include "semantic/typer/type_inference.hpp"
#include "attrs/attr_builtin.hpp"
#include "ast/token.hpp"
#include "ast/ident_name.hpp"
#include "ast/ast_nodes.hpp"
#include "diag/diag.hpp"
#include "diag/options.hpp"
#include "diag/registry.hpp"
#include "semantic/diag.hpp"
#include "types/type_system.hpp"
#include "types/type/ref_operation.hpp"
#include "semantic/typer/ref_op_diag.hpp"
#include "types/type_id.hpp"
#include "utils/strings.hpp"
#include <algorithm>
#include <functional>
#include <format>
#include <string>

namespace trust {

namespace {

/// Анализ границ среза ПО ИСХОДНЫМ слотам `range.m_body`. `analyzeNode` может ЗАМЕНИТЬ узел
/// (нормализация локальной переменной в `$v`, контекст-макрос); анализ копии-псевдонима оставил бы
/// замену в копии, а исходный слот — неразрешённым (HIR-верификатор дал бы ICE).
///
/// `Binary::m_right` и `Binary::m_indices` — РАЗНЫЕ узлы-дубли первого индекса
/// (`include/ast/nodes/MEMORY.md`); обход дедуплицирует их ТОЛЬКО при совпадении адреса, а конвертер
/// их не алиасит, поэтому HIR посещает ОБА. Анализировать нужно границы КАЖДОГО индексного узла-
/// диапазона, иначе неразрешённый узел в оставшемся дойдёт до HIR-верификатора (ICE).
void analyzeSliceBoundaries(NameResolutionPass& core, Binary& n) {
    const auto analyzeOne = [&](const AstNodePtr& slot) {
        if (slot && slot->kind() == ParserToken::Kind::RangeExpr) {
            for (AstNodePtr& child : static_cast<RangeExpr&>(*slot).m_body) {
                if (child) {
                    core.analyzeNode(child);
                }
            }
        }
    };
    analyzeOne(n.m_right);
    for (AstNodePtr& idx : n.m_indices) {
        if (idx.get() != n.m_right.get()) {
            analyzeOne(idx);
        }
    }
}

// Авто-@[inbounds@] для доступа к элементу compile-time коллекции (`@[comptime@]`): при КОНСТАНТНОМ
// индексе, доказуемо лежащем в границах, проверка диапазона избыточна — эмитится прямой `(obj)[i]`.
// Рантайм-индекс сохраняет проверяемый доступ (`trust::seq_at`); явный `@[inbounds@]` не переопределяется.
void maybeAutoInbounds(AnalysisContext& actx, Binary& n, TypeId leftT) {
    if (n.kind() != ParserToken::Kind::ArrayAccess || leftT == INVALID_TYPE_ID) {
        return;
    }
    const TypeReadModel& reg = actx.registry();
    if (!reg.store().isArrayType(leftT) || n.has_attr(actx.ctx().attrs(), attr::Inbounds)) {
        return;
    }
    const auto* base = (n.m_left && n.m_left->kind() == ParserToken::Kind::Ident) ? n.m_left->as<IdentName>() : nullptr;
    const VarDecl* baseDecl =
        (base != nullptr && base->resolvedDecl != nullptr && base->resolvedDecl->is<VarDecl>()) ? base->resolvedDecl->as<VarDecl>() : nullptr;
    if (baseDecl == nullptr || !baseDecl->has_attr(actx.ctx().attrs(), attr::Comptime)) {
        return;
    }
    const AstNodeBase* idx = n.m_right.get();
    if (idx == nullptr || idx->kind() != ParserToken::Kind::IntLiteral) {
        return;
    }
    unsigned long long value = 0;
    const std::vector<uint64_t>& dims = reg.store().arrayDimensions(leftT);
    if (dims.empty() || !parseDecimalUInt(requiredText(*idx), value) || value >= dims.front()) {
        return;
    }
    if (const std::optional<AttrId> inbounds = actx.ctx().attrs().lookup(attr::Inbounds); inbounds.has_value()) {
        n.addAttr(*inbounds, /*manual=*/false);
    }
}

} // namespace

// Доступ к элементу словаря. MemberAccess (имя `d.two` или статический индекс `d.1`) и
// ArrayAccess (динамический индекс `d[1]`). Объект анализируется; имя поля справа от '.'
// НЕ резолвится как переменная; статический индекс проверяется по размерности объекта.
void AccessResolver::analyzeAccess(Binary& n) {
    if (n.m_left) {
        m_core.analyzeNode(n.m_left);
    }
    // Левый операнд — УЗЕЛ ТИПА в value-позиции (`:Type<...>.st(...)` / `:Type<...>::st(...)`):
    // обычный name-resolution значения его тип НЕ материализует, поэтому статический путь
    // (`method_call_typer`: `leftIdent->isTypeName()`) не включается. Резолвим тип-левый здесь —
    // `resolvedTypeId` делает левый «именем типа» (единый статический доступ, как у `Alias.st`).
    if (n.m_left && n.m_left->kind() == ParserToken::Kind::TypeName && n.m_left->as<IdentName>() != nullptr &&
        n.m_left->as<IdentName>()->resolvedTypeId == INVALID_TYPE_ID) {
        (void)m_actx.types().resolveTypeRef(*n.m_left);
    }
    // Доступ к члену через ссылку требует ЯВНОГО разыменования (аналога `->` в языке нет):
    // `b.field`/`b.method()` на shared/weak/unique/ptr/ptrptr/locker не эмитится как `(b).field`.
    // Сначала `(*b).field` (или `x := *b; x.field`). `b[i]` для сырого указателя — отдельный путь ниже.
    if (n.kind() == ParserToken::Kind::MemberAccess && n.m_left) {
        const TypeReadModel& treg = m_actx.registry();
        const TypeId memberLeft = treg.store().desugaredTypeId(m_actx.facts().exprType(*n.m_left));
        const RefType rk = typeRefOf(memberLeft);
        const bool memberDenied = memberLeft != INVALID_TYPE_ID && !refOperationRule(rk, RefOperation::kMemberAccess).allowed;
        if (memberDenied) {
            const RefOperationRule memberRule = refOperationRule(rk, RefOperation::kMemberAccess);
            // Handle-API ссылочной обёртки (`shared<T>`/`weak<T>`): whitelisted-методы
            // (`has_value`/`expired`/`reset`, объявленные в `.src` на маркере вида) разрешены — вызов
            // идёт на самой обёртке. Обращение к членам pointee без `*` по-прежнему запрещено.
            bool handleMethodCall = false;
            if (n.m_right && n.m_right->kind() == ParserToken::Kind::CallExpr) {
                const auto* call = n.m_right->as<CallExpr>();
                if (call != nullptr && call->m_callee) {
                    const std::string mname(requiredText(*call->m_callee));
                    handleMethodCall = m_actx.registry().read().methods().findMethodInfo(memberLeft, mname).has_value();
                }
            }
            if (!handleMethodCall) {
                m_actx.ctx().diag().reportError(trust::semantic::errorIdOf(memberRule.diagnostic), n.range(),
                                                std::string(treg.printer().typeNameOf(memberLeft)));
                n.resultType = n.commonType = QualType{};
                m_actx.facts().setExprType(&n, INVALID_TYPE_ID);
                if (n.m_right && n.m_right->kind() == ParserToken::Kind::CallExpr) {
                    m_core.analyzeNode(n.m_right);
                }
                return;
            }
        }
    }
    // Тензорные методы `sum()/matmul(t)/reshape(dims...)`: сигнатура зависит от самого тензора,
    // поэтому обрабатываются ДО общего реестра методов.
    if (n.kind() == ParserToken::Kind::MemberAccess && n.m_right && n.m_right->kind() == ParserToken::Kind::CallExpr && n.m_left) {
        const TypeId leftTensor = m_actx.ctx().readTypes().store().desugaredTypeId(m_actx.facts().exprType(*n.m_left));
        if (m_actx.ctx().readTypes().store().isTensorType(leftTensor) && resolveTensorMethodCall(n, leftTensor)) {
            return;
        }
    }
    // Вызов метода на объекте: obj.method(args) - MemberAccess(left=obj, right=CallExpr).
    if (n.kind() == ParserToken::Kind::MemberAccess && n.m_right && n.m_right->kind() == ParserToken::Kind::CallExpr) {
        // Конструирование значения-варианта `Shape.Member(args)`/`Shape.Member` (член-АЛЬТЕРНАТИВА)
        // обрабатывается ДО общего метода типа (единственный путь создания значения, R1).
        if (resolveVariantConstruction(m_actx, m_core, n)) {
            return;
        }
        handleMethodCall(n);
        return;
    }
    const TypeReadModel& reg = m_actx.registry();
    const TypeId leftT = n.m_left ? reg.store().desugaredTypeId(m_actx.facts().exprType(*n.m_left)) : INVALID_TYPE_ID;
    maybeAutoInbounds(m_actx, n, leftT);
    // @[inbounds@] (opt-out проверки границ) применим ТОЛЬКО к индексному доступу Array/Str, где
    // рантайм проверяет диапазон (`trust::seq_at`). Срез `a[i..j]` границ не проверяет, на прочих
    // типах opt-out снимать нечего - явная ошибка (не тихий игнор).
    if (n.kind() == ParserToken::Kind::ArrayAccess && n.has_attr(m_actx.ctx().attrs(), attr::Inbounds)) {
        const RefType ik = leftT != INVALID_TYPE_ID ? typeRefOf(leftT) : RefType::kValue;
        const bool rawPtr = ik == RefType::kPtr || ik == RefType::kPtrPtr;
        const bool checkedBuiltin = leftT != INVALID_TYPE_ID && (reg.store().isArrayType(leftT) || reg.store().isStringType(leftT) || rawPtr);
        if (!checkedBuiltin) {
            m_actx.ctx().report(n.range(), semantic::DiagId::InboundsAttr,
                                "'@[inbounds@]' applies only to indexing of a bounds-checked built-in container (Array/Str)");
        } else if (isRangeIndexAccess(n)) {
            m_actx.ctx().report(
                n.range(), semantic::DiagId::InboundsAttr,
                "'@[inbounds@]' has no effect on a range slice 'a[i..j]' (slices are clamp-based, not bounds-checked); apply it to element indexing 'a[i]'");
        }
    }
    if (n.kind() == ParserToken::Kind::SafeField) {
        resolveSafeFieldAccess(n, leftT);
        return;
    }
    // Индексация СЫРОГО указателя `p[i]` (C-семантика доступа к элементу): прямой непроверяемый
    // доступ `(p)[i]` (не словарный `.at(i)`). Сырые указатели (kPtr/kPtrPtr) не несут объявленного
    // `_getitem_`, поэтому словарный путь для них невалиден; элемент — pointee.
    if (n.kind() == ParserToken::Kind::ArrayAccess && leftT != INVALID_TYPE_ID) {
        const RefType refKind = typeRefOf(leftT);
        if (refKind == RefType::kPtr || refKind == RefType::kPtrPtr) {
            resolvePointerSubscriptAccess(n, leftT);
            return;
        }
    }
    if (resolveObjectAccess(n, leftT)) {
        return;
    }
    resolveDictAccess(n);
}

// `obj?.field` (SafeField): объект — `Optional<Record>`, результат — `Optional<тип поля>`.
void AccessResolver::resolveSafeFieldAccess(Binary& n, TypeId leftT) {
    const TypeReadModel& treg = m_actx.registry();
    if (!n.m_right || n.m_right->kind() != ParserToken::Kind::Ident) {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticRequires, n.range());
        m_actx.facts().setExprType(&n, INVALID_TYPE_ID);
        return;
    }
    const TypeId desug = (leftT == INVALID_TYPE_ID) ? INVALID_TYPE_ID : treg.store().desugaredTypeId(leftT);
    if (desug == INVALID_TYPE_ID || !isOptionalTypeId(treg, desug)) {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticLeft, n.range(),
                                        leftT == INVALID_TYPE_ID ? std::string("?") : std::string(treg.printer().typeNameOf(desug)));
        m_actx.facts().setExprType(&n, INVALID_TYPE_ID);
        return;
    }
    const TypeId inner = optionalInnerTypeOf(treg, desug);
    const TypeId innerD = (inner == INVALID_TYPE_ID) ? INVALID_TYPE_ID : treg.store().desugaredTypeId(inner);
    if (innerD == INVALID_TYPE_ID || !treg.store().isRecordType(innerD)) {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticRequiresAn, n.range(), std::string(treg.printer().typeNameOf(desug)));
        m_actx.facts().setExprType(&n, INVALID_TYPE_ID);
        return;
    }
    n.lhsType = QualType::fromTypeId(leftT);
    const QualType ftype = treg.store().findField(innerD, requiredText(*n.m_right));
    if (!ftype.isValid()) {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticTypeHas, n.range(), std::string(treg.printer().typeNameOf(innerD)),
                                        requiredText(*n.m_right));
        n.resultType = n.commonType = QualType{};
        m_actx.facts().setExprType(&n, INVALID_TYPE_ID);
        return;
    }
    if (const auto acc = treg.store().findFieldAccess(innerD, requiredText(*n.m_right))) {
        checkMemberAccess(m_actx, n.range(), acc->owner, innerD, acc->access, requiredText(*n.m_right));
    }
    const TypeId result = makeOptionalType(m_actx.registry(), ftype.getTypeId());
    n.resultType = n.commonType = QualType::fromTypeId(result);
    m_actx.facts().setExprType(&n, result);
}

// Кортеж/массив/тензор/enum/native-поле/record-поле: true — узел обработан.
bool AccessResolver::resolveObjectAccess(Binary& n, TypeId leftT) {
    const TypeReadModel& treg = m_actx.registry();
    if (isTupleType(leftT, treg)) {
        resolveTupleAccess(n, leftT);
        return true;
    }
    const TypeId memberView = boundViewOf(treg, leftT);
    if (isUnionBoundParam(treg, leftT)) {
        // Объединение веток границы: единственного источника членов нет (и в C++ не выразить).
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCannot, n.range(), std::string(treg.printer().typeNameOf(leftT)));
        n.resultType = n.commonType = QualType{};
        m_actx.facts().setExprType(&n, INVALID_TYPE_ID);
        return true;
    }
    // Срез Array/Str `a[i..j]` → view `SeqView<Elem>` (Rust/Go-семантика: НЕ владеет буфером).
    // Срез — отдельная форма (результат — view, не элемент), маршрутизируется ДО оператора `[]`.
    if (n.kind() == ParserToken::Kind::ArrayAccess && leftT != INVALID_TYPE_ID && (treg.store().isArrayType(leftT) || treg.store().isStringType(leftT)) &&
        isRangeIndexAccess(n)) {
        resolveContainerSlice(n, leftT);
        return true;
    }
    // Единый оператор индексации `[]`: `a[i]` (и мульти-индекс тензора `t[i,j]`) обслуживается
    // ОБЪЯВЛЕННЫМ `_getitem_` типа — builtin (Array/Str/Dict/Tensor) так же, как пользовательские
    // record/native. Форму целевого C++-доступа задаёт native-привязка (R37); компиляторных веток
    // по виду контейнера нет.
    if (n.kind() == ParserToken::Kind::ArrayAccess && memberView != INVALID_TYPE_ID &&
        treg.methods().findMethodInfo(memberView, op::indexFunctionName()).has_value()) {
        // Ранг и постоянные границы МУЛЬТИ-индекса тензора проверяет тензорная зона (единая);
        // тип результата элемента даёт объявленный `_getitem_`. Одиночный `t[i]` — плоский
        // доступ (ранг не проверяется); его граница — `reportStaticIndexOutOfRange`.
        // Расширенный индекс (`...`/`:None`) разбирает оси сам (`resolveSubscriptOperatorAccess`),
        // поэтому поэлементную проверку ранга для него не применяем.
        if (!isExtendedTensorIndex(n) && leftT != INVALID_TYPE_ID && treg.store().isTensorType(leftT) && n.m_indices.size() > 1u &&
            checkTensorElementIndices(n, leftT)) {
            n.resultType = n.commonType = QualType{};
            m_actx.facts().setExprType(&n, INVALID_TYPE_ID);
            return true;
        }
        resolveSubscriptOperatorAccess(n, memberView);
        return true;
    }
    // Статический индекс массива `a.0` (MemberAccess): не подписочная форма, отдельный путь.
    if (n.kind() == ParserToken::Kind::MemberAccess && leftT != INVALID_TYPE_ID && treg.store().isArrayType(leftT)) {
        resolveArrayAccess(n, leftT);
        return true;
    }
    // Контейнер без зарегистрированного `_getitem_` (реализация не загружена): тихого доступа
    // в словарный путь `.at()` для него нет - явная ошибка (AGENTS п.5, provider-gate).
    if (n.kind() == ParserToken::Kind::ArrayAccess && leftT != INVALID_TYPE_ID &&
        (treg.store().isArrayType(leftT) || treg.store().isStringType(leftT) || treg.store().isTensorType(leftT))) {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticOperatorOf, n.range(), std::string(treg.printer().typeNameOf(leftT)));
        n.resultType = n.commonType = QualType{};
        m_actx.facts().setExprType(&n, INVALID_TYPE_ID);
        if (n.m_right) {
            m_core.analyzeNode(n.m_right);
        }
        return true;
    }
    // record/native-класс БЕЗ объявленного `[]`: контейнерного доступа нет - явная ошибка
    // (не уходим в словарный путь `.at()`, который для такого типа невалиден).
    if (n.kind() == ParserToken::Kind::ArrayAccess && memberView != INVALID_TYPE_ID &&
        (treg.store().isRecordType(memberView) || treg.store().isNativeClassType(memberView) || treg.store().isNativeTemplateType(memberView))) {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticTypeHasNoOperator, n.range(), treg.printer().typeNameOf(leftT), "[]");
        n.resultType = n.commonType = QualType{};
        m_actx.facts().setExprType(&n, INVALID_TYPE_ID);
        if (n.m_right) {
            m_core.analyzeNode(n.m_right);
        }
        return true;
    }
    // Доступ к члену enum/variant через имя типа — ЕДИНЫЙ вход (общий guard/`mname`), далее по виду:
    // enum `Color.RED` → тип enum (члены методов не несут, работа идёт через имя типа); variant —
    // тип-уровневая константа / bare-альтернатива / извлечение payload из значения.
    if (n.kind() == ParserToken::Kind::MemberAccess && n.m_right && leftT != INVALID_TYPE_ID) {
        const std::string mname = std::string(requiredText(*n.m_right));
        if (isEnumType(leftT, treg)) {
            const auto* ed = treg.store().getTypeDataAs<EnumTypeData>(leftT);
            if (ed) {
                if (ed->findMember(mname) == nullptr) {
                    m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticEnum, n.range(), treg.printer().typeNameOf(leftT), mname);
                    n.resultType = n.commonType = QualType{};
                    m_actx.facts().setExprType(&n, INVALID_TYPE_ID);
                } else {
                    n.resultType = n.commonType = QualType::fromTypeId(leftT);
                    m_actx.facts().setExprType(&n, leftT);
                }
                return true;
            }
        }
        // Доступ к члену Variant (`Value.MEMBER`). Различаем ПРИРОДУ левого операнда: имя ТИПА
        // (тип-уровень) vs ЗНАЧЕНИЕ. Легаси-член (со значением) — константа уровня типа; альтернатива —
        // либо bare-значение без вызова (`Shape.Empty`), либо извлечение payload из значения (`v.Member`).
        if (isVariantType(leftT, treg)) {
            const auto* vd = treg.store().getTypeDataAs<VariantTypeData>(leftT);
            if (vd) {
                const VariantMemberData* member = vd->findMember(mname);
                const auto* leftIdent = (n.m_left && n.m_left->kind() == ParserToken::Kind::Ident) ? n.m_left->as<IdentName>() : nullptr;
                const bool leftIsTypeName = leftIdent != nullptr && leftIdent->isTypeName();
                // lhsType = тип варианта: кодоген по нему отличает извлечение из ЗНАЧЕНИЯ
                // (`std::get<I>(value)`) от тип-уровневого доступа (`Type.MEMBER` → `Type::MEMBER`).
                n.lhsType = QualType::fromTypeId(leftT);
                if (member == nullptr) {
                    m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticVariantHas, n.range(), treg.printer().typeNameOf(leftT), mname);
                    n.resultType = n.commonType = QualType{};
                    m_actx.facts().setExprType(&n, INVALID_TYPE_ID);
                } else if (member->alternative && leftIsTypeName && member->type == INVALID_TYPE_ID) {
                    // bare-альтернатива как значение: `Shape.Empty` → `Shape::make<I>()` (без payload).
                    n.resultType = n.commonType = QualType::fromTypeId(leftT);
                    m_actx.facts().setExprType(&n, leftT);
                } else if (member->alternative && leftIsTypeName) {
                    // payload-альтернативу без аргументов не создать: нужен вызов `Shape.Member(args)`.
                    m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticVariant, n.range(), treg.printer().typeNameOf(leftT), mname,
                                                    treg.printer().typeNameOf(leftT), mname);
                    n.resultType = n.commonType = QualType{};
                    m_actx.facts().setExprType(&n, INVALID_TYPE_ID);
                } else if (member->alternative && member->type == INVALID_TYPE_ID) {
                    // Извлечение из bare-альтернативы: payload отсутствует.
                    m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticVariantAlternative, n.range(), treg.printer().typeNameOf(leftT), mname);
                    n.resultType = n.commonType = QualType{};
                    m_actx.facts().setExprType(&n, INVALID_TYPE_ID);
                } else {
                    // Легаси-константа (тип-уровень) ИЛИ извлечение payload из значения.
                    n.resultType = n.commonType = QualType::fromTypeId(member->type);
                    m_actx.facts().setExprType(&n, member->type);
                }
                return true;
            }
        }
    }
    // Тип-уровневый доступ к СТАТИЧЕСКОМУ члену `Cls.field`: левый операнд - ИМЯ ТИПА (нативный
    // класс), а не переменная: различаем по материализованному `IdentName::resolvedTypeId`.
    // Член - статический (зарегистрированный ключ содержит '::'). Доступ как к полю
    // (`Cls.field`) - диагностика -Wstatic-member-as-field; `Cls::name` сюда не попадает.
    if (n.kind() == ParserToken::Kind::MemberAccess && n.m_left && n.m_left->kind() == ParserToken::Kind::Ident) {
        const auto* leftIdent = n.m_left->as<IdentName>();
        const TypeId declaredType = leftIdent->isTypeName() ? leftIdent->resolvedTypeId : INVALID_TYPE_ID;
        if (declaredType != INVALID_TYPE_ID &&
            (treg.store().isNativeClassType(declaredType) || treg.store().isNativeTemplateType(declaredType) || treg.store().isRecordType(declaredType))) {
            const std::string name = n.m_right ? std::string(requiredText(*n.m_right)) : std::string();
            const std::vector<TypeId> statics = treg.methods().findStaticMethod(declaredType, name);
            // Статический ЧЛЕН как поле: ровно одна сигнатура (returnType = тип поля).
            // Перегруженное имя как поле неоднозначно - оставляем диагностику «нет поля».
            if (statics.size() == 1) {
                const auto* sfd = treg.store().getTypeDataAs<FunctionTypeData>(statics.front());
                const TypeId rtype = sfd ? sfd->returnType : INVALID_TYPE_ID;
                if (rtype != INVALID_TYPE_ID) {
                    const std::string tname = std::string(treg.printer().typeNameOf(declaredType));
                    m_actx.ctx().report(n.range(), semantic::DiagId::StaticMemberAsField, "static member '{}' accessed as an instance field; use '{}::{}'",
                                        name, tname, name);
                    n.resultType = n.commonType = QualType::fromTypeId(rtype);
                    m_actx.facts().setExprType(&n, rtype);
                    return true;
                }
            }
        }
    }
    // Доступ к ПОЛЮ нативного класса `s.field` (правый операнд - имя, НЕ вызов): объект -
    // нативный класс (Group::kNativeClass). lhsType нужен кодгену, чтобы эмитить `(obj).field`
    // (нативное имя без '%'), а не словарный `.at(...)`. Тип поля - из интерфейса (если поле
    // зарегистрировано как член) или Any.
    if (n.kind() == ParserToken::Kind::MemberAccess && n.m_right && memberView != INVALID_TYPE_ID &&
        (treg.store().isNativeClassType(memberView) || treg.store().isNativeTemplateType(memberView))) {
        n.lhsType = QualType::fromTypeId(memberView);
        TypeId ftype = INVALID_TYPE_ID;
        // Поле как член типа: ключ `%field` (как у метода); тип поля - returnType члена.
        // Поле однозначно: ровно одна сигнатура (перегруженное имя полем не является).
        if (const auto mi = treg.methods().findMethodInfo(memberView, requiredText(*n.m_right)); mi && mi->entries.size() == 1) {
            checkMemberAccess(m_actx, n.range(), mi->owner, memberView, mi->entries.front().access, requiredText(*n.m_right));
            const std::vector<TypeId> memberSigs = effectiveMethodSignatures(m_actx.registry(), memberView, *mi);
            const TypeId memberSig = memberSigs.front();
            if (const auto* fd = treg.store().getTypeDataAs<FunctionTypeData>(memberSig)) {
                ftype = fd->returnType;
            }
        }
        // У нативного поля тип не может быть неопределённым: не найден член или тип INVALID -
        // явная ошибка, а НЕ тихий `Any` (см. правило «нет fallback для невалидных данных»).
        if (ftype == INVALID_TYPE_ID) {
            const std::string tname = std::string(treg.printer().typeNameOf(leftT));
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticTypeHas, n.range(), tname, requiredText(*n.m_right));
            n.resultType = n.commonType = QualType{};
            m_actx.facts().setExprType(&n, INVALID_TYPE_ID);
            return true;
        }
        n.resultType = n.commonType = QualType::fromTypeId(ftype);
        m_actx.facts().setExprType(&n, ftype);
        return true;
    }
    // Доступ к ПОЛЮ пользовательского Record-типа (Struct/Class): `obj.field` → `(obj).c_field`.
    // Тип поля даёт аксессор формы владельца (обход базовых классов — внутри `types`). Тип объекта
    // сохраняем в lhsType (кодген эмитит прямое `.`-обращение к члену struct). Не найдено - ошибка.
    if (n.kind() == ParserToken::Kind::MemberAccess && n.m_right && memberView != INVALID_TYPE_ID && treg.store().isRecordType(memberView)) {
        // Статический член record-типа (`Type.CONST`, тип-уровневый доступ): не поле формы, а
        // `static`-данные. Тип — returnType сигнатуры члена; `lhsType` = тип владельца, чтобы кодоген
        // эмитил `<Cpp>::<member>` (проекция владельца, R37/R53), а не доступ к полю.
        {
            const std::vector<TypeId> statics = treg.methods().findStaticMethod(memberView, requiredText(*n.m_right));
            if (statics.size() == 1) {
                const auto* sfd = treg.store().getTypeDataAs<FunctionTypeData>(statics.front());
                const TypeId rtype = sfd ? sfd->returnType : INVALID_TYPE_ID;
                if (rtype != INVALID_TYPE_ID) {
                    // Точечный доступ к статике диагностируется `-Wstatic-member-as-field`
                    // (канон адресации — `Type::name`), как у нативных классов.
                    const std::string memberName(requiredText(*n.m_right));
                    const std::string tname = std::string(treg.printer().typeNameOf(memberView));
                    m_actx.ctx().report(n.range(), semantic::DiagId::StaticMemberAsField, "static member '{}' accessed as an instance field; use '{}::{}'",
                                        memberName, tname, memberName);
                    n.lhsType = QualType::fromTypeId(memberView);
                    n.resultType = n.commonType = QualType::fromTypeId(rtype);
                    m_actx.facts().setExprType(&n, rtype);
                    return true;
                }
            }
        }
        // Поле члена типового параметра: поиск от имени границы; статический тип — параметр.
        n.lhsType = QualType::fromTypeId(memberView);
        const std::string memberName(requiredText(*n.m_right));
        QualType ftype = treg.store().findField(memberView, memberName);
        bool fromNativeBase = false;
        if (!ftype.isValid()) {
            // Поля нативного базового класса хранятся в MethodTable (члены интерфейса), а не в
            // форме record: ищем по цепочке баз (record → native base), зеркально нативной ветке.
            std::function<bool(TypeId)> findInNativeBases = [&](TypeId type) -> bool {
                const TypeId canon = treg.store().desugaredTypeId(type);
                for (const BaseClass& base : treg.store().basesOf(canon)) {
                    const TypeId bt = treg.store().desugaredTypeId(base.type);
                    const bool nativeBase = treg.store().isNativeClassType(bt) || treg.store().isNativeTemplateType(bt);
                    if (nativeBase) {
                        const auto mi = treg.methods().findMethodInfo(bt, memberName);
                        if (mi && mi->entries.size() == 1) {
                            const std::vector<TypeId> sigs = effectiveMethodSignatures(m_actx.registry(), bt, *mi);
                            if (!sigs.empty()) {
                                if (const auto* fd = treg.store().getTypeDataAs<FunctionTypeData>(treg.store().desugaredTypeId(sigs.front())); fd != nullptr) {
                                    checkMemberAccess(m_actx, n.range(), mi->owner, bt, mi->entries.front().access, memberName);
                                    ftype = QualType::fromTypeId(fd->returnType);
                                    return true;
                                }
                            }
                        }
                    } else if (treg.store().isRecordType(bt) && findInNativeBases(bt)) {
                        return true;
                    }
                }
                return false;
            };
            fromNativeBase = findInNativeBases(memberView);
        }
        if (!ftype.isValid()) {
            const std::string tname = std::string(treg.printer().typeNameOf(leftT));
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticTypeHas, n.range(), tname, memberName);
            n.resultType = n.commonType = QualType{};
            m_actx.facts().setExprType(&n, INVALID_TYPE_ID);
            return true;
        }
        n.resultType = n.commonType = ftype;
        m_actx.facts().setExprState(&n, ftype);
        // C++-доступ: private/protected член доступен только из тела владельца (protected — и его
        // наследников). Уровень берётся из реестра (поставлен семантикой из объявления поля).
        if (!fromNativeBase) {
            if (const auto acc = treg.store().findFieldAccess(memberView, memberName)) {
                checkMemberAccess(m_actx, n.range(), acc->owner, memberView, acc->access, memberName);
                // Идентичность поля материализуется здесь — единственной точкой, где поле
                // разрешено через `findFieldAccess` (R1); потребители (`function_attrs` и др.)
                // читают `IdentName::resolvedDecl`, не полагаясь на его случайное заполнение.
                if (n.m_right->kind() == ParserToken::Kind::Ident) {
                    if (auto* fieldId = n.m_right->as<IdentName>(); fieldId != nullptr && acc->declId.isValid()) {
                        fieldId->resolvedDecl = m_actx.ctx().declNodes().find(acc->declId);
                    }
                }
            }
        }
        return true;
    }
    // Доступ к ПОЛЮ через структурную границу-ОБРАЗЕЦ (`<T ~~ ( n: Int32, )>` + `x.n`):
    // член берётся из ТРЕБОВАНИЯ (вид — `RequirementTypeData`), а не из записи. Тип поля задан
    // требованием (`n: Type`) — без типа доступ невозможен (явная ошибка, не тихий Any).
    if (n.kind() == ParserToken::Kind::MemberAccess && n.m_right && memberView != INVALID_TYPE_ID) {
        const auto* requirement = treg.store().getTypeDataAs<RequirementTypeData>(treg.store().desugaredTypeId(memberView));
        if (requirement != nullptr) {
            n.lhsType = QualType::fromTypeId(memberView);
            const std::string fname(requiredText(*n.m_right));
            for (const MemberRequirementTag& member : requirement->shape.members) {
                if (member.kind == MemberRequirementKind::kField && member.name == fname) {
                    if (member.type == INVALID_TYPE_ID) {
                        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticFieldIs, n.range(), fname, fname);
                        n.resultType = n.commonType = QualType{};
                        m_actx.facts().setExprType(&n, INVALID_TYPE_ID);
                        return true;
                    }
                    n.resultType = n.commonType = QualType::fromTypeId(member.type);
                    m_actx.facts().setExprType(&n, member.type);
                    m_actx.facts().setExprState(&n, QualType::fromTypeId(member.type));
                    return true;
                }
            }
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticTheBound, n.range(), std::string(treg.printer().typeNameOf(leftT)), fname);
            n.resultType = n.commonType = QualType{};
            m_actx.facts().setExprType(&n, INVALID_TYPE_ID);
            return true;
        }
    }
    return false;
}

void AccessResolver::resolveDictAccess(Binary& n) {
    if (n.kind() == ParserToken::Kind::ArrayAccess) {
        // Динамический индекс - обычное выражение (резолв/типизация).
        if (n.m_right) {
            m_core.analyzeNode(n.m_right);
            // Ключ Dict поддерживает ТОЛЬКО строку семейства Char или целое; прочие типы —
            // жёсткая TrustLang-диагностика (иначе сырой вывод компилятора по `dict.at(k)`).
            const TypeReadModel& reg = m_actx.registry().read();
            const TypeId keyType = m_actx.facts().exprType(*n.m_right);
            if (keyType != INVALID_TYPE_ID) {
                const TypeId keyCanon = reg.store().desugaredTypeId(keyType);
                const Group group = typeGroupOf(keyCanon);
                const TypeId charType = reg.getType(type::Char);
                const std::uint8_t charFamily = charType != INVALID_TYPE_ID ? reg.store().stringFamilyCodeOf(reg.store().desugaredTypeId(charType)) : 0;
                const bool stringKey = group == Group::kStrings && charFamily != 0 && reg.store().stringFamilyOf(keyCanon) == charFamily;
                const bool intKey = group == Group::kIntegers || group == Group::kUnsigned;
                if (!stringKey && !intKey) {
                    m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticDictKey, n.m_right->range(), reg.printer().typeNameOf(keyType));
                }
            }
        }
    } else {
        // MemberAccess: m_right - имя поля или статический индекс (литерал). Не резолвим.
        if (n.m_right && n.m_right->kind() == ParserToken::Kind::IntLiteral) {
            // Статический индекс `d.1`: проверка по статической размерности объекта.
            const int64_t size = m_core.typer().dictSizeOf(n.m_left.get());
            if (size < 0) {
                m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticStaticDict, n.range());
            } else {
                unsigned long long idx = 0;
                if (parseDecimalUInt(requiredText(*n.m_right), idx) && static_cast<int64_t>(idx) >= size) {
                    // Ошибка на доступе к индексу: каретка на всём `d.N` (Clang-style).
                    m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticStatic, n.range(), idx, size);
                }
            }
        }
    }
    // Тип поля: конкретный (из Dims литерала: `d.two` → Int8/...) или Any (гетерогенный/
    // неизвестный). Сохраняем на узле (транспилятор/каст читают тип результата).
    const TypeId t = m_core.typer().dictFieldTypeOf(n);
    n.resultType = n.commonType = QualType::fromTypeId(t);
    m_actx.facts().setExprType(&n, t);
}

// Левый операнд - структурный Tuple-тип (TupleTypeData). Резолвим имя/статический индекс в
// списке элементов; тип результата = тип элемента. Для динамического индекса `t[expr]`
// (без константы) - статически нерезолвимо (std::get требует константу) → диагностика.
void AccessResolver::resolveTupleAccess(Binary& n, TypeId tupleType) {
    const TypeReadModel& reg = m_actx.registry();
    const auto* td = reg.store().getTypeDataAs<TupleTypeData>(tupleType);
    EXPECT(td && "resolveTupleAccess: not a structural tuple type");
    int64_t index = -1;
    const bool isMember = n.kind() == ParserToken::Kind::MemberAccess;
    if (n.m_right && n.m_right->kind() == ParserToken::Kind::IntLiteral) {
        unsigned long long v = 0;
        if (parseDecimalUInt(requiredText(*n.m_right), v)) {
            index = static_cast<int64_t>(v);
        }
    } else if (isMember && n.m_right) {
        const std::string name = std::string(requiredText(*n.m_right));
        for (size_t i = 0; i < td->elements.size(); ++i) {
            if (td->elements[i].name == name) {
                index = static_cast<int64_t>(i);
                break;
            }
        }
        if (index < 0) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticTupleHas, n.range(), name);
            m_actx.facts().setExprType(&n, INVALID_TYPE_ID);
            return;
        }
    }
    if (index < 0 || index >= static_cast<int64_t>(td->elements.size())) {
        if (isMember) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticTupleIndex, n.range(), index, td->elements.size());
        } else {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticTuple, n.range());
        }
        m_actx.facts().setExprType(&n, INVALID_TYPE_ID);
        return;
    }
    const QualType et = td->elements[static_cast<size_t>(index)].type;
    n.resultType = n.commonType = et;
    n.tupleIndex = index; // транспилятор: std::get<index>(obj)
    m_actx.facts().setExprState(&n, et);
}

// Статическая проверка постоянного индекса по известной форме контейнера. ЕДИНАЯ точка для всех
// форм доступа `[]` (операторный путь и `a.0`): границы проверяются по умолчанию (аналог Rust/Go/
// Java/C#/Kotlin; C++ — исключение). Динамический индекс проверяется рантаймом (`at`/element-ref).
// true — индекс вне диапазона (диагностика выдана).
bool AccessResolver::reportStaticIndexOutOfRange(const Binary& n, TypeId containerType, const AstNodeBase* idxNode) {
    if (idxNode == nullptr || idxNode->kind() != ParserToken::Kind::IntLiteral) {
        return false;
    }
    unsigned long long idx = 0;
    if (!parseDecimalUInt(requiredText(*idxNode), idx)) {
        return false;
    }
    const TypeReadModel& reg = m_actx.registry();
    std::vector<uint64_t> dims;
    std::string_view what;
    if (reg.store().isArrayType(containerType)) {
        dims = reg.store().arrayDimensions(containerType);
        what = "array";
    } else if (reg.store().isTensorType(containerType)) {
        dims = reg.store().tensorDimensions(containerType);
        what = "tensor";
    } else {
        return false;
    }
    if (dims.empty() || idx < dims.front()) {
        return false;
    }
    m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticIndex, n.range(), what, idx, dims.front());
    return true;
}

// Доступ к элементу массива `a[i]` / `a.0`: левый операнд - структурный Array-тип.
// Тип результата = элементный тип массива (`arrayElementType`). Статический индекс
// (литерал) проверяется по известной размерности массива. Индекс-выражение анализируется.
void AccessResolver::resolveArrayAccess(Binary& n, TypeId arrayType) {
    const TypeReadModel& reg = m_actx.registry();
    const TypeId et = reg.store().arrayElementType(arrayType);
    // Индекс - выражение: анализируем/типизируем (для `a[expr]`).
    if (n.m_right) {
        m_core.analyzeNode(n.m_right);
    }
    // Статический индекс: проверка границы по известной размерности (единый helper, как у `[]`).
    if (reportStaticIndexOutOfRange(n, arrayType, n.m_right.get())) {
        n.resultType = n.commonType = QualType{};
        m_actx.facts().setExprType(&n, INVALID_TYPE_ID);
        return;
    }
    n.resultType = n.commonType = QualType::fromTypeId(et);
    n.lhsType = QualType::fromTypeId(arrayType); // транспилятор: определяет, что это доступ к массиву (std::vector::at)
    m_actx.facts().setExprType(&n, et);
}

// Срез Array/Str `a[i..j]` → view `SeqView<Elem>`: тип-результат — инстанциация native-шаблона
// `SeqView<Elem>` (объявлен в stdlib `builtin/sequence_view.src`, C++ `trust::TSeqView<Elem>`).
// Срез НЕ владеет буфером (view-семантика Rust/Go `&v[a..b]`/`s[a:b]`); границы проверяются
// кодогеном (`trust::seq_slice`), шаг среза не поддерживается (вид — непрерывный диапазон).
void AccessResolver::resolveContainerSlice(Binary& n, TypeId containerType) {
    TypeSystem& reg = m_actx.registry();
    const bool fromString = reg.read().store().isStringType(containerType);
    const TypeId elem = fromString ? reg.read().store().stringElementType(containerType) : reg.read().store().arrayElementType(containerType);
    EXPECT(elem != INVALID_TYPE_ID && "resolveContainerSlice: container must expose an element type");
    AstNodePtr& idxSlot = !n.m_indices.empty() ? n.m_indices.front() : n.m_right;
    EXPECT(idxSlot != nullptr && "resolveContainerSlice: slice index node must be present");
    // Границы анализируются по ИСХОДНЫМ слотам ОБОИХ индексных узлов (`m_right` и `m_indices`).
    analyzeSliceBoundaries(m_core, n);
    if (static_cast<RangeExpr&>(*idxSlot).hasStep()) {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticSlice, n.range());
        n.resultType = n.commonType = QualType{};
        m_actx.facts().setExprType(&n, INVALID_TYPE_ID);
        return;
    }
    const std::optional<TypeId> viewTemplate = reg.read().findType(type::TSeqView);
    if (!viewTemplate.has_value()) {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticSliceViews, n.range());
        n.resultType = n.commonType = QualType{};
        m_actx.facts().setExprType(&n, INVALID_TYPE_ID);
        return;
    }
    const TypeId viewType = reg.interner().getOrCreateNativeTemplateType(*viewTemplate, {elem});
    n.resultType = n.commonType = QualType::fromTypeId(viewType);
    n.lhsType = QualType::fromTypeId(containerType);
    m_actx.facts().setExprType(&n, viewType);
}

// Срез тензора `t[a..b]` (rank-1) — полуоткрытый `[a, b)`; результат — Tensor<Elem, [size]>
// (size выводится для литеральных границ общим `rangeLiteralElementCount`; иначе форма динамическая).
void AccessResolver::resolveTensorSlice(Binary& n, TypeId tensorType) {
    TypeSystem& reg = m_actx.registry();
    const TypeId elem = reg.read().store().tensorElementType(tensorType);
    const auto& dims = reg.read().store().tensorDimensions(tensorType);
    AstNodePtr& idxSlot = !n.m_indices.empty() ? n.m_indices.front() : n.m_right;
    EXPECT(idxSlot != nullptr && "resolveTensorSlice: slice index node must be present");
    EXPECT(idxSlot->kind() == ParserToken::Kind::RangeExpr && "resolveTensorSlice: slice index must be a range");
    n.lhsType = QualType::fromTypeId(tensorType);
    // Анализ границ диапазона (единообразно с `resolveContainerSlice`, по ИСХОДНЫМ слотам обоих
    // индексных узлов): типы литералов нужны кодогену.
    analyzeSliceBoundaries(m_core, n);
    if (dims.size() != 1) {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticTensorSlice, n.range());
        n.resultType = n.commonType = QualType{};
        m_actx.facts().setExprType(&n, INVALID_TYPE_ID);
        return;
    }
    // Статическая форма среза — ЕДИНЫЙ владелец «число элементов диапазона» (tensor_source_check,
    // общий с конструированием тензора из диапазона); полуоткрытый `[start, stop)`.
    std::vector<uint64_t> resultShape;
    if (const auto count = tensor_source::rangeLiteralElementCount(idxSlot.get()); count.has_value() && *count >= 0) {
        resultShape.push_back(static_cast<uint64_t>(*count));
    }
    const TypeId sliceType = reg.interner().getOrCreateTensorType(elem, resultShape, reg.read().store().isSparseTensorType(tensorType));
    n.resultType = n.commonType = QualType::fromTypeId(sliceType);
    m_actx.facts().setExprType(&n, sliceType);
}

// Валидация ЭЛЕМЕНТНОГО доступа к тензору (`t[i]`, `t[i,j]`): ранг и постоянные границы. Единая
// тензорная зона; тип результата элемента даёт объявленный `_getitem_` (операторный путь).
// Вызывается только для МУЛЬТИ-индекса; true — ошибка выдана.
bool AccessResolver::checkTensorElementIndices(const Binary& n, TypeId tensorType) {
    const auto& dims = m_actx.registry().read().store().tensorDimensions(tensorType);
    if (dims.empty()) {
        return false; // форма динамическая - статических проверок нет
    }
    if (n.m_indices.size() != dims.size()) {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticTensorRequires, n.range(), dims.size(), n.m_indices.size());
        return true;
    }
    // Статическая проверка постоянных неотрицательных индексов по известной форме.
    for (size_t axis = 0; axis < n.m_indices.size(); ++axis) {
        const AstNodeBase* idxNode = n.m_indices[axis].get();
        if (idxNode == nullptr || idxNode->kind() != ParserToken::Kind::IntLiteral) {
            continue;
        }
        unsigned long long idx = 0;
        if (parseDecimalUInt(requiredText(*idxNode), idx) && idx >= dims[axis]) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticTensorIndexOut, idxNode->range(), idx, dims[axis]);
            return true;
        }
    }
    return false;
}

// Тензорные методы, сигнатура которых зависит от самого тензора:
//   `sum()` → Tensor<Elem> (0-dim), `matmul(t)` → Tensor<Elem, [m,n]>, `reshape(dims...)`.
// Методы `rank/size/shape/at` объявлены в реестре и идут общим путём.
bool AccessResolver::resolveTensorMethodCall(Binary& n, TypeId tensorType) {
    auto& call = static_cast<CallExpr&>(*n.m_right);
    std::string name = call.m_callee ? std::string(requiredText(*call.m_callee)) : std::string();
    const bool isSum = name == "sum";
    const bool isMatmul = name == "matmul";
    const bool isReshape = name == "reshape";
    const bool isUnary = name == "abs" || name == "exp" || name == "log" || name == "sqrt" || name == "neg";
    const bool isReduce = name == "max" || name == "min" || name == "mean";
    const bool isTranspose = name == "transpose";
    const bool isFlatten = name == "flatten";
    const bool isSqueeze = name == "squeeze";
    const bool isUnsqueeze = name == "unsqueeze";
    const bool isToSparse = name == "toSparse";
    const bool isToDense = name == "toDense";
    if (!isSum && !isMatmul && !isReshape && !isUnary && !isReduce && !isTranspose && !isFlatten && !isSqueeze && !isUnsqueeze && !isToSparse && !isToDense) {
        return false;
    }
    const size_t argc = call.m_args ? call.m_args->size() : 0;
    if (call.m_args) {
        for (auto& arg : *call.m_args) {
            if (arg) {
                m_core.analyzeNode(arg);
            }
        }
    }
    TypeSystem& reg = m_actx.registry();
    const TypeId elem = reg.read().store().tensorElementType(tensorType);
    n.lhsType = QualType::fromTypeId(tensorType);
    auto finish = [&](TypeId result) {
        n.resultType = n.commonType = QualType::fromTypeId(result);
        m_actx.facts().setExprType(&n, result);
        return true;
    };
    auto fail = [&](const MapperRange& range, std::string_view msg) {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticError5, range, msg);
        n.resultType = n.commonType = QualType{};
        m_actx.facts().setExprType(&n, INVALID_TYPE_ID);
        return true;
    };
    if (isSum) {
        if (argc != 0) {
            return fail(call.range(), "sum() takes no arguments");
        }
        if (reg.read().store().desugaredTypeId(elem) == reg.read().store().desugaredTypeId(reg.read().getType(type::Bool))) {
            return fail(n.range(), "sum() is not defined for Bool tensors");
        }
        return finish(reg.interner().getOrCreateTensorType(elem, {}, reg.read().store().isSparseTensorType(tensorType)));
    }
    if (isMatmul) {
        if (argc != 1 || !call.m_args || !call.m_args->front()) {
            return fail(call.range(), "matmul() requires exactly one tensor argument");
        }
        const TypeId other = m_actx.facts().exprType(*call.m_args->front());
        if (!reg.read().store().isTensorType(other)) {
            return fail(call.range(), "matmul() argument must be a tensor");
        }
        if (reg.read().store().desugaredTypeId(reg.read().store().tensorElementType(other)) != reg.read().store().desugaredTypeId(elem)) {
            return fail(call.range(), "matmul() requires tensors with the same element type");
        }
        const auto& ls = reg.read().store().tensorDimensions(tensorType);
        const auto& rs = reg.read().store().tensorDimensions(other);
        std::vector<uint64_t> shape;
        if (ls.size() == 1 && rs.size() == 1) {
            if (ls[0] != rs[0]) {
                return fail(call.range(), "matmul() vector lengths do not match");
            }
            // vector·vector → 0-dim tensor (scalar)
        } else if (ls.size() == 2 && rs.size() == 2) {
            if (ls[1] != rs[0]) {
                return fail(call.range(), "matmul() inner dimensions do not match");
            }
            shape = {ls[0], rs[1]};
        } else if (!ls.empty() && !rs.empty()) {
            return fail(call.range(), "matmul() supports 1-D and 2-D tensors only");
        }
        return finish(reg.interner().getOrCreateTensorType(elem, shape, reg.read().store().isSparseTensorType(tensorType)));
    }
    const auto tensorOf = [&](const std::vector<uint64_t>& shape) {
        return reg.interner().getOrCreateTensorType(elem, shape, reg.read().store().isSparseTensorType(tensorType));
    };
    const bool boolElem = reg.read().store().desugaredTypeId(elem) == reg.read().store().desugaredTypeId(reg.read().getType(type::Bool));
    if (isUnary) {
        if (argc != 0) {
            return fail(call.range(), std::format("{}() takes no arguments", name));
        }
        const bool needsFloat = name == "exp" || name == "log" || name == "sqrt";
        if (boolElem || (needsFloat && reg.read().groupOf(elem) != Group::kNumbers)) {
            return fail(n.range(), std::format("{}() requires a numeric{} tensor", name, needsFloat ? " floating-point" : ""));
        }
        return finish(tensorType);
    }
    if (isReduce) {
        if (argc != 0) {
            return fail(call.range(), std::format("{}() takes no arguments", name));
        }
        if (boolElem || (name == "mean" && reg.read().groupOf(elem) != Group::kNumbers)) {
            return fail(n.range(), std::format("{}() requires a numeric{} tensor", name, name == "mean" ? " floating-point" : ""));
        }
        return finish(tensorOf({}));
    }
    if (isTranspose) {
        if (argc != 0) {
            return fail(call.range(), "transpose() takes no arguments");
        }
        const auto& src = reg.read().store().tensorDimensions(tensorType);
        if (src.empty()) {
            return finish(tensorOf({}));
        }
        if (src.size() != 2) {
            return fail(n.range(), "transpose() requires a two-dimensional tensor");
        }
        return finish(tensorOf({src[1], src[0]}));
    }
    if (isFlatten) {
        if (argc != 0) {
            return fail(call.range(), "flatten() takes no arguments");
        }
        const auto& src = reg.read().store().tensorDimensions(tensorType);
        if (src.empty()) {
            return finish(tensorOf({}));
        }
        uint64_t count = 1;
        for (const uint64_t d : src) {
            count *= d;
        }
        return finish(tensorOf({count}));
    }
    if (isSqueeze) {
        if (argc != 0) {
            return fail(call.range(), "squeeze() takes no arguments");
        }
        const auto& src = reg.read().store().tensorDimensions(tensorType);
        if (src.empty()) {
            return finish(tensorOf({}));
        }
        std::vector<uint64_t> shape;
        for (const uint64_t d : src) {
            if (d != 1) {
                shape.push_back(d);
            }
        }
        return finish(tensorOf(shape));
    }
    // unsqueeze(axis): вставить ось размера 1 в позицию axis.
    if (isUnsqueeze) {
        if (argc != 1 || !call.m_args || !call.m_args->front() || call.m_args->front()->kind() != ParserToken::Kind::IntLiteral) {
            return fail(call.range(), "unsqueeze(axis) requires one integer literal axis");
        }
        unsigned long long axis = 0;
        if (!parseDecimalUInt(requiredText(*call.m_args->front()), axis)) {
            return fail(call.m_args->front()->range(), "unsqueeze() axis is out of range");
        }
        const auto& src = reg.read().store().tensorDimensions(tensorType);
        if (src.empty()) {
            return finish(tensorOf({}));
        }
        if (axis > src.size()) {
            return fail(call.m_args->front()->range(), "unsqueeze() axis is out of range");
        }
        std::vector<uint64_t> shape = src;
        shape.insert(shape.begin() + static_cast<long>(axis), 1);
        return finish(tensorOf(shape));
    }
    // toSparse()/toDense(): смена вида хранения (dense<->sparse COO); dtype/форма сохраняются.
    if (isToSparse || isToDense) {
        if (argc != 0) {
            return fail(call.range(), std::format("{}() takes no arguments", name));
        }
        return finish(reg.interner().getOrCreateTensorType(elem, reg.read().store().tensorDimensions(tensorType), isToSparse));
    }
    // reshape(d1, d2, ...): форма обязана быть статически известной.
    if (argc == 0) {
        return fail(call.range(), "reshape() requires at least one dimension");
    }
    std::vector<uint64_t> shape;
    for (const auto& arg : *call.m_args) {
        if (!arg || arg->kind() != ParserToken::Kind::IntLiteral) {
            return fail(arg ? arg->range() : call.range(), "reshape() dimensions must be integer literals");
        }
        unsigned long long v = 0;
        if (!parseDecimalUInt(requiredText(*arg), v)) {
            return fail(arg->range(), std::format("reshape() dimension '{}' is out of range", std::string(requiredText(*arg))));
        }
        shape.push_back(v);
    }
    const auto& src = reg.read().store().tensorDimensions(tensorType);
    if (!src.empty()) {
        uint64_t srcCount = 1;
        uint64_t dstCount = 1;
        for (const uint64_t d : src) {
            srcCount *= d;
        }
        for (const uint64_t d : shape) {
            dstCount *= d;
        }
        if (srcCount != dstCount) {
            return fail(call.range(), "reshape() changes the number of elements");
        }
    }
    return finish(reg.interner().getOrCreateTensorType(elem, shape, reg.read().store().isSparseTensorType(tensorType)));
}

// `(obj)[idx]`. Тип результата = возвращаемый тип оператора (из его функционального типа);
// lhsType = тип объекта (кодген по нему отличает операторную индексацию от контейнерной).
void AccessResolver::resolveSubscriptOperatorAccess(Binary& n, TypeId objType) {
    // Срез тензора `t[a..b]` — ТОТ ЖЕ индекс-оператор `[]` (единая точка доступа): тензорная зона
    // вычисляет тип результата-среза (Tensor<Elem,[count]>). Кодоген эмитит C++-форму `.slice`.
    if (n.m_indices.size() <= 1u && isRangeIndexAccess(n) && objType != INVALID_TYPE_ID && m_actx.registry().read().store().isTensorType(objType)) {
        resolveTensorSlice(n, objType);
        return;
    }
    // Расширенный тензорный индекс `t[..., i]`/`t[_, i]` (`...` — остальные оси, `_` — новая ось).
    // Тот же индекс-оператор `[]`; результат — под-тензор по оставшимся осям. Разбор осей — ЕДИНЫЙ
    // помощник `expandTensorIndex` (общий с кодогеном).
    if (n.kind() == ParserToken::Kind::ArrayAccess && objType != INVALID_TYPE_ID && m_actx.registry().read().store().isTensorType(objType)) {
        TypeSystem& treg = m_actx.registry();
        const auto& dims = treg.read().store().tensorDimensions(objType);
        std::vector<TensorIndexSpec> specs;
        std::string idxErr;
        for (auto& idx : n.m_indices) {
            if (!idx) {
                continue;
            }
            const auto k = idx->kind();
            if (k == ParserToken::Kind::Ellipsis || k == ParserToken::Kind::Filling) {
                continue;
            }
            if (isNoneMarker(idx.get())) {
                continue;
            }
            m_core.analyzeNode(idx);
        }
        if (expandTensorIndex(n, dims.empty() ? 0u : dims.size(), specs, idxErr)) {
            const auto failIdx = [&]() {
                n.resultType = n.commonType = QualType{};
                m_actx.facts().setExprType(&n, INVALID_TYPE_ID);
            };
            if (dims.empty()) {
                m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticExtendedTensor, n.range());
                failIdx();
                return;
            }
            if (!idxErr.empty()) {
                m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticError6, n.range(), idxErr);
                failIdx();
                return;
            }
            std::vector<uint64_t> outShape;
            std::size_t orig = 0;
            for (const TensorIndexSpec& s : specs) {
                if (s.kind == TensorIndexKind::Keep) {
                    outShape.push_back(dims[orig]);
                    ++orig;
                } else if (s.kind == TensorIndexKind::NewAxis) {
                    outShape.push_back(1);
                } else { // Select
                    const TypeId it = m_actx.facts().exprType(*s.value);
                    const Group g = (it == INVALID_TYPE_ID) ? Group::kAuto : treg.read().groupOf(it);
                    if (!(g == Group::kIntegers || g == Group::kUnsigned)) {
                        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticTensorIndex, s.value->range());
                        failIdx();
                        return;
                    }
                    if (s.value->kind() == ParserToken::Kind::IntLiteral) {
                        unsigned long long v = 0;
                        if (parseDecimalUInt(requiredText(*s.value), v) && v >= dims[orig]) {
                            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticTensorIndexOut, s.value->range(), v, dims[orig]);
                            failIdx();
                            return;
                        }
                    }
                    ++orig; // ось потреблена; позиция в текущем тензоре не смещается
                }
            }
            // Не проиндексированные хвостовые оси — неявный полный охват (как Python).
            while (orig < dims.size()) {
                outShape.push_back(dims[orig]);
                ++orig;
            }
            const TypeId elem = treg.read().store().tensorElementType(objType);
            const TypeId res = treg.interner().getOrCreateTensorType(elem, outShape, treg.read().store().isSparseTensorType(objType));
            n.lhsType = QualType::fromTypeId(objType);
            n.resultType = n.commonType = QualType::fromTypeId(res);
            m_actx.facts().setExprType(&n, res);
            return;
        }
    }
    // `m_right` — отдельный узел первого индекса (его читают SMT/кодоген); `m_indices` — полный
    // список. Анализируются оба.
    if (n.m_right) {
        m_core.analyzeNode(n.m_right);
    }
    for (auto& idx : n.m_indices) {
        if (idx) {
            m_core.analyzeNode(idx);
        }
    }
    // Статическая проверка постоянного индекса (границы проверяются по умолчанию; единый helper).
    // Мульти-индекс тензора проверяется в тензорном спецпути.
    {
        const AstNodeBase* singleIdx = !n.m_indices.empty() ? n.m_indices.front().get() : n.m_right.get();
        if (n.m_indices.size() <= 1u && reportStaticIndexOutOfRange(n, objType, singleIdx)) {
            n.resultType = n.commonType = QualType{};
            m_actx.facts().setExprType(&n, INVALID_TYPE_ID);
            return;
        }
    }
    TypeSystem& reg = m_actx.registry();
    EXPECT(reg.read().methods().findMethodInfo(objType, op::indexFunctionName()).has_value() &&
           "resolveSubscriptOperatorAccess: '_getitem_' must be declared on the type");
    // Единый оператор `[]`: разрешение — общий резолвер (символ+арность); тексты неуспеха
    // принадлежат форме `[]`. Операнды: получатель (объект) первым, далее индексы (мульти-индекс
    // `m_indices` либо одиночный `m_right`).
    std::vector<TypeId> operands;
    operands.push_back(objType);
    for (auto& idx : n.m_indices) {
        if (idx) {
            operands.push_back(m_actx.facts().exprType(*idx));
        }
    }
    if (operands.size() == 1u && n.m_right) {
        operands.push_back(m_actx.facts().exprType(*n.m_right));
    }
    const std::string objName = std::string(reg.printer().typeNameOf(objType));
    const CallFailureText failure{std::format("call to overloaded operator '[]' of '{}' is ambiguous", objName),
                                  std::format("no matching overload for operator '[]' of '{}'", objName),
                                  std::format("operator '[]' of native template '{}' cannot be instantiated", objName)};
    const std::string what = std::format("operator '[]' of '{}'", objName);
    const auto resolved = semantic::resolveUserOperator(m_actx, op::symbolOfFunction(op::indexFunctionName()), op::Arity::kIndex, operands, /*postfix=*/false,
                                                        n.range(), &failure, what);
    if (!resolved.has_value()) {
        n.resultType = n.commonType = QualType{};
        m_actx.facts().setExprType(&n, INVALID_TYPE_ID);
        return;
    }
    const TypeId ret = resolved->returnType;
    if (ret == INVALID_TYPE_ID) {
        // void operator[] не даёт значения в выражении - явная ошибка (без тихого Any).
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticOperatorOfMust, n.range(), objName);
        n.resultType = n.commonType = QualType{};
        m_actx.facts().setExprType(&n, INVALID_TYPE_ID);
        return;
    }
    n.lhsType = QualType::fromTypeId(objType); // транспилятор: (obj)[idx] - вызов C++ operator[]
    semantic::applyResolvedOperator(n, *resolved);
    n.resultType = n.commonType = QualType::fromTypeId(ret);
    m_actx.facts().setExprType(&n, ret);
}

// Raw-pointer element access p[i] (C semantics): direct (p)[i], NOT dict .at();
// element = pointee, no bounds check. Codegen routes the pointer via n.lhsType.
void AccessResolver::resolvePointerSubscriptAccess(Binary& n, TypeId pointerType) {
    if (n.m_right) {
        m_core.analyzeNode(n.m_right);
    }
    for (auto& idx : n.m_indices) {
        if (idx) {
            m_core.analyzeNode(idx);
        }
    }
    if (n.m_indices.empty() && !n.m_right) {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticPointer, n.range());
        n.resultType = n.commonType = QualType{};
        m_actx.facts().setExprType(&n, INVALID_TYPE_ID);
        return;
    }
    const TypeReadModel& reg = m_actx.registry();
    const QualType elt = reg.store().getPointeeType(QualType::fromTypeId(pointerType));
    n.lhsType = QualType::fromTypeId(pointerType);
    n.resultType = n.commonType = elt;
    m_actx.facts().setExprType(&n, elt.getTypeId());
}

void AccessResolver::handleMethodCall(Binary& n) {
    m_core.typer().typeMethodCall(n);
}

} // namespace trust
