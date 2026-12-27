// Типизация контейнерных литералов и выражений: Dict/Array/Tensor/Range (фасад - `ExprTyper`).
#include "types/type_read.hpp"
#include "semantic/typer/bound_extensions.hpp"
#include "semantic/typer/overload_call.hpp"
#include "semantic/typer/call_resolver.hpp"
#include "semantic/typer/call_binding.hpp"
#include "types/subst/template_subst.hpp"
#include "semantic/typer/native_string_conversion.hpp"
#include "semantic/typer/template_param.hpp"
#include "semantic/core/ast_view.hpp"
#include "semantic/typer/literal_annotation.hpp"
#include "semantic/typer/container_typer.hpp"
#include "semantic/typer/tensor_source_check.hpp"
#include "semantic/core/name_resolution.hpp"
#include "semantic/core/reflect/reflect_member.hpp"
#include "semantic/typer/ellipsis.hpp"
#include "semantic/typer/array_literal_target.hpp"
#include "semantic/verify/format_check.hpp"
#include "semantic/solver.hpp"
#include "symbols/symbol_table.hpp"
#include "semantic/typer/type_inference.hpp"
#include "semantic/typer/char_literal.hpp"
#include "semantic/core/deprecated_use.hpp"
#include "attrs/attr_builtin.hpp"
#include "ast/ref_syntax.hpp"
#include "ast/token.hpp"
#include "ast/token_type.hpp"
#include "ast/enum_variant_decl.hpp"
#include "ast/value_slots.hpp"
#include "diag/diag.hpp"
#include "diag/options.hpp"
#include "semantic/diag.hpp"
#include "types/call.hpp"
#include "types/group.hpp"
#include "types/tensor_source.hpp"
#include "types/type_system.hpp"
#include "target/target.hpp"
#include "target/cpp_features.hpp"
#include "target/cpp_standard.hpp"
#include "types/type_id.hpp"
#include "types/typekind.hpp"
#include "types/names.hpp"
#include "utils/strings.hpp"
#include <algorithm>
#include <format>
#include <string>

namespace trust {

namespace {

// Форма вложенности и признак вложенного литерала — ЕДИНЫЙ владелец в
// semantic/typer/tensor_source_check.hpp (общий с проверкой размерности источника).
using tensor_source::inferTensorShapeFromNesting;
using tensor_source::isNestedArrayLiteral;

// Собирает типы ЛИСТЬЕВ (скалярных значений) тензорного литерала, включая вложенные
// `[[...],[...]]`. Чисел/типов больше, чем нужно для dtype: порядок обхода row-major.
void collectTensorLeaves(const DictLiteralNode& node, std::vector<TypeId>& raw, int64_t& count) {
    for (const auto& el : node.m_body) {
        if (!el || !el->is<ElementMember>()) {
            continue;
        }
        const auto& a = static_cast<const ElementMember&>(*el);
        if (!a.m_value) {
            continue;
        }
        if (isNestedArrayLiteral(a.m_value.get())) {
            collectTensorLeaves(static_cast<const DictLiteralNode&>(*a.m_value), raw, count);
            continue;
        }
        if (a.resultType.getTypeId() != INVALID_TYPE_ID) {
            raw.push_back(a.resultType.getTypeId());
        }
        ++count;
    }
}

int64_t shapeProduct(const std::vector<uint64_t>& shape) {
    int64_t n = 1;
    for (const uint64_t d : shape) {
        n *= static_cast<int64_t>(d);
    }
    return n;
}

} // namespace

// Анализ литерала словаря. Контракт: все элементы m_body - ElementMember (имя в text(), значение в
// m_value), строятся из канонических пар грамматики `args` (term_to_ast::visit_DICT).
// Значение анализируем полностью (резолв/типизация); имя-метку НЕ резолвим как переменную и
// НЕ регистрируем в таблице символов. Тип значения сохраняем на элементе (ElementMember::resultType
// из exprType) - единый источник для кодогенерации Any (не только Literal::typeState).
void ContainerTyper::analyzeDictLiteral(Sequence& dict_node) {
    // Enum/Variant-объявление (ПОСТФИКС `(...):Enum`/`(...):Variant`): это правая часть `::=`,
    // обрабатывается analyzeTypeDecl (analyzeEnumDecl/analyzeVariantDecl); как обычный словарь НЕ
    // анализируется (иначе голые члены `B` резолвились бы как переменные). Форму различает единый
    // предикат `enumVariantDeclKindOf` ([fact.single-derivation]): префикс `:Enum(...)` — type-call, не объявление.
    if (enumVariantDeclKindOf(static_cast<const DictLiteralNode&>(dict_node)) != EnumVariantDeclKind::None) {
        return;
    }
    // Уникальность ИМЁН элементов словаря (ключей таблицы, в т.ч. `@[comptime@]`): повтор имени делает
    // доступ `d.name` неоднозначным. Позиционные элементы (`(1, 2,)`) имени не имеют — не проверяются.
    {
        std::vector<std::string_view> seenNames;
        for (const auto& el : dict_node.m_body) {
            if (!el || !el->is<ElementMember>()) {
                continue;
            }
            const std::string_view elementName = static_cast<const ElementMember&>(*el).text();
            if (elementName.empty()) {
                continue;
            }
            if (std::find(seenNames.begin(), seenNames.end(), elementName) != seenNames.end()) {
                m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticDictDuplicate, el->range(), elementName);
                continue;
            }
            seenNames.push_back(elementName);
        }
    }
    auto& dl = static_cast<DictLiteralNode&>(dict_node);
    // Явные типовые аргументы вызова функции: `:f<:Int32>(args)` парсится как префиксный
    // DictLiteralNode с `m_type = IdentType(f<...>)` (tmpl_ctor). Если `f` — ФУНКЦИЯ (не тип), это
    // вызов с явными типовыми аргументами: они подставляются в сигнатуру вместо вывода.
    const IdentType* explicitCallIdent = nullptr;
    std::string explicitCallName;
    const Symbol* explicitCallSymbol = nullptr;
    if (dl.prefix && dl.m_type && dl.m_type->kind() == ParserToken::Kind::TypeName) {
        explicitCallIdent = dl.m_type->as<IdentType>();
        if (explicitCallIdent != nullptr && explicitCallIdent->isTemplate()) {
            explicitCallName = std::string(requiredText(*dl.m_type));
            if (!explicitCallName.empty() && m_actx.types().lookupTypeName(explicitCallName).value_or(INVALID_TYPE_ID) == INVALID_TYPE_ID) {
                explicitCallSymbol = m_actx.symbols().resolve(explicitCallName);
                if (explicitCallSymbol != nullptr && explicitCallSymbol->overloads.empty()) {
                    explicitCallSymbol = nullptr;
                }
            }
        }
    }
    const bool explicitFunctionCallForm = explicitCallSymbol != nullptr;
    // Целевой тип одиночной конструкции/каста `:T(expr)`: цель известна ДО анализа выражения —
    // аннотация резолвится молча (resolveTypeRef диагностик не выдаёт); штатный resolve с
    // диагностикой выполняется ниже, после анализа элементов.
    TypeId singleCastTarget = INVALID_TYPE_ID;
    if (!explicitFunctionCallForm && dl.prefix && dl.m_type && dl.m_body.size() == 1 && dl.m_body.front() && dl.m_body.front()->is<ElementMember>()) {
        const auto& only = static_cast<const ElementMember&>(*dl.m_body.front());
        if (only.m_value) {
            const std::optional<TypeId> resolvedTarget = m_actx.types().resolveTypeRef(*dl.m_type);
            if (resolvedTarget.has_value() && *resolvedTarget != INVALID_TYPE_ID) {
                singleCastTarget = *resolvedTarget;
            }
        }
    }
    for (auto& el : dict_node.m_body) {
        if (!el || !el->is<ElementMember>()) {
            continue;
        }
        auto& a = static_cast<ElementMember&>(*el);
        // Аннотация элемента (`true` → `1:Bool`) принадлежит ElementMember, а не значению: резолвим
        // её здесь, чтобы факт был материализован для кодогена (иначе тип узла не разрешён).
        if (a.m_type) {
            TypeId annotationType = INVALID_TYPE_ID;
            (void)m_actx.types().resolveAnnotationWithDiagnostic(*a.m_type, annotationType);
        }
        if (!a.m_value) {
            continue;
        }
        if (singleCastTarget != INVALID_TYPE_ID && dl.m_body.size() == 1) {
            m_actx.state().setExpectedType(a.m_value.get(), singleCastTarget);
        }
        m_core.analyzeNode(a.m_value);
        a.resultType = m_actx.facts().exprState(*a.m_value);
    }
    // Тип литерала определяется по АННОТАЦИИ m_type через реестр типов (никаких строк/enum):
    //   - если аннотация резолвится в тип Tuple → kind узла меняется на Tuple, а тип выражения -
    //     на интернированный структурный кортеж (TupleTypeData; источник `t.name`/`t.0`);
    //   - иначе (аннотация-каст/конструктор или её нет) - тип литерала = резолвленной аннотации
    //     (скаляр/класс) или универсального словаря Dict.
    TypeSystem& reg = m_actx.registry();
    // Явные типовые аргументы вызова функции: `:f<:Int32>(args)` парсится как префиксный
    // DictLiteralNode с `m_type = IdentType(f<...>)` (tmpl_ctor). Если `f` — ФУНКЦИЯ (не тип), это
    // вызов с явными типовыми аргументами: они подставляются в сигнатуру вместо вывода.
    if (explicitFunctionCallForm) {
        if (scanArrayEllipsis(dl).form != EllipsisForm::None) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticEllipsis, dl.range(), "call with explicit template arguments");
            discardEllipsisElements(dl.m_body, true);
            m_actx.facts().setExprType(&dl, INVALID_TYPE_ID);
            return;
        }
        const auto* typeIdent = explicitCallIdent;
        const std::string& fname = explicitCallName;
        const Symbol* sym = explicitCallSymbol;
        const FuncDecl* fdecl = (sym->decl != nullptr && sym->decl->is<FuncDecl>()) ? sym->decl->as<FuncDecl>() : nullptr;
        for (const auto& el : dl.m_body) {
            if (el && el->is<ElementMember>() && !el->as<ElementMember>()->text().empty()) {
                m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticNamed, dl.range(),
                                                std::string("function call with explicit template arguments"));
                m_actx.facts().setExprType(&dl, INVALID_TYPE_ID);
                return;
            }
        }
        CallArgs callArgs;
        for (const auto& el : dl.m_body) {
            if (el && el->is<ElementMember>()) {
                const auto& an = static_cast<const ElementMember&>(*el);
                // Позиция аргумента — единый проектор (`makeCallArgSite`): тип/нативная ссылка/char-литерал
                // считаются так же, как у обычного вызова ([fact.single-derivation]).
                callArgs.args.push_back(makeCallArgSite(m_actx, an.m_value.get(), an.text()));
            }
        }
        // Явные шаблонные аргументы — единым разбором по биндерам (value-аргументы остаются в AST
        // для кодогена; типовой pack забирает остаток).
        std::vector<TypeId> concrete;
        if (fdecl != nullptr) {
            const semantic::ExplicitTemplateArgBinding bind = semantic::bindExplicitTemplateArgs(m_actx.types(), *fdecl, *typeIdent);
            if (!reportExplicitTemplateArgFailure(m_actx, dl.range(), fname, bind)) {
                m_actx.facts().setExprType(&dl, INVALID_TYPE_ID);
                return;
            }
            for (const TypeId sig : overloadSignatures(m_actx.ctx().readTypes().callables(), *sym)) {
                concrete.push_back(trust::instantiateDeclaredSignature(TypeWriteContext{reg.read(), reg.interner()}, sig, bind.bindings));
            }
        } else {
            for (const TypeId sig : overloadSignatures(m_actx.ctx().readTypes().callables(), *sym)) {
                concrete.push_back(sig);
            }
        }
        if (std::find(concrete.begin(), concrete.end(), INVALID_TYPE_ID) != concrete.end()) {
            // Инстанциация объявленной сигнатуры не удалась (type-pack в единичной позиции и т.п.):
            // явная диагностика, а не молчаливый пропуск кандидата ([diag.fail-closed]).
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticFunctionTemplateArgUnresolved, dl.range(), fname);
            m_actx.facts().setExprType(&dl, INVALID_TYPE_ID);
            return;
        }
        if (!concrete.empty()) {
            BoundExtensionScope explicitCallScope = BoundExtensionScope::forSymbol(m_actx, *sym);
            const BoundFreeExtensionProvider explicitCallProvider = explicitCallScope.provider();
            const CallCandidateSet candidateSet =
                symbolCallCandidates(reg.read(), m_actx.ctx().readTypes().callables(), *sym, concrete, explicitTemplateAxes());
            const CallSite site = makeCallSite(std::move(callArgs), CallSiteSpec{dl.range(), CallSubject{CallDiagnosticForm::kFunction, fname}});
            const CallOutcome out = resolveCallSite(m_actx, site, candidateSet.entries, explicitCallProvider);
            const FinalizedCall finalized = finalizeCallSite(m_actx, dl, out);
            m_actx.facts().setExprType(&dl, finalized.effectiveSignature != INVALID_TYPE_ID ? finalized.returnType : INVALID_TYPE_ID);
            return;
        }
    }
    // Тип операнда одиночной конструкции/каста (`:T(x)`): нужен кодогенерации, чтобы отличить
    // явную конверсию Any (any_to) от проверяемого numeric-каста (checked_cast).
    dl.castSourceType = QualType{};
    if (dl.m_body.size() == 1 && dl.m_body.front() && dl.m_body.front()->is<ElementMember>()) {
        const auto& only = static_cast<const ElementMember&>(*dl.m_body.front());
        if (only.m_value) {
            dl.castSourceType = only.resultType;
        }
    }
    TypeId target = INVALID_TYPE_ID;
    if (dl.m_type) {
        if (!m_actx.types().resolveAnnotationWithDiagnostic(*dl.m_type, target)) {
            m_actx.facts().setExprType(&dict_node, INVALID_TYPE_ID);
            return;
        }
    }
    // F3: `StrChar → native class ctor` (напр. `std::filesystem::path(s)`) — семантическая диагностика
    // ДО C++-компилятора (единый помощник; строковый литерал и `std::string` допускаются).
    if (dl.prefix && target != INVALID_TYPE_ID && dl.castSourceType.getTypeId() != INVALID_TYPE_ID && !dl.m_body.empty()) {
        const ElementMember* only = dl.m_body.front() ? dl.m_body.front()->as<ElementMember>() : nullptr;
        if (only != nullptr && only->m_value != nullptr &&
            semantic::rejectStrCharNativeConstructor(m_actx.ctx(), dl.castSourceType.getTypeId(), target, *only->m_value)) {
            m_actx.facts().setExprType(&dict_node, INVALID_TYPE_ID);
            return;
        }
    }
    // Сверхразрядный целочисленный литерал под явной конверсией `:T(<literal>)`: если значение
    // влезает в диапазон целой ЦЕЛИ (напр. UINT64_MAX в `:UInt64`, где Int64 тесен), литерал
    // принимает ТИП ЦЕЛИ — кодоген печатает сырое значение, а не `BigInteger(...)`. Единое правило
    // с присваиванием (`typer_base`: BigInteger-литерал → фиксированная цель).
    if (dl.prefix && target != INVALID_TYPE_ID && dl.m_body.size() == 1 && dl.m_body.front() && dl.m_body.front()->is<ElementMember>()) {
        const auto& only = static_cast<const ElementMember&>(*dl.m_body.front());
        if (only.m_value && only.m_value->kind() == ParserToken::Kind::IntLiteral) {
            const TypeId tgtD = reg.read().store().desugaredTypeId(target);
            const TypeKind targetKind = getTypeKind(tgtD);
            const Group tg = reg.read().groupOf(tgtD);
            if ((tg == Group::kIntegers || tg == Group::kUnsigned) && intFitsTarget(requiredText(*only.m_value), targetKind)) {
                static_cast<Literal&>(*only.m_value).typeState = QualType::fromTypeId(target);
                dl.castSourceType = QualType::fromTypeId(target);
            } else if ((tg == Group::kIntegers || tg == Group::kUnsigned || tg == Group::kChars) && !intFitsTarget(requiredText(*only.m_value), targetKind)) {
                // Константный литерал вне диапазона цели диагностируется на компиляции
                // (а не откладывается до runtime `checked_cast`).
                m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticIntegerLiteralRange, only.m_value->range(),
                                                std::string(requiredText(*only.m_value)), reg.read().printer().typeNameOf(target));
                m_actx.facts().setExprType(&dict_node, INVALID_TYPE_ID);
                return;
            }
        }
    }
    // Объявленная конверсия `T(): T` у источника: `:T(x)` вызывает член-конверсию (ключ —
    // целевой тип, не перегрузка по параметрам). Цель обязана совпадать с типом возврата метода.
    if (dl.prefix && target != INVALID_TYPE_ID && dl.m_body.size() == 1 && dl.castSourceType.getTypeId() != INVALID_TYPE_ID) {
        const TypeReadModel& treg = reg.read();
        const TypeId srcD = treg.store().desugaredTypeId(dl.castSourceType.getTypeId());
        const TypeId tgtD = treg.store().desugaredTypeId(target);
        const bool sourceIsClass = treg.store().isRecordType(srcD) || treg.store().isNativeClassType(srcD) || treg.store().isNativeTemplateType(srcD);
        if (sourceIsClass && srcD != tgtD) {
            // Имя члена-конверсии — типизированное свойство целевого типа (descriptor name), а не
            // разбор напечатанной формы с `<...>`/`::` ([antipatterns.forbidden]: stringly-typed identity запрещена).
            const std::string_view methodName = treg.store().nameOf(tgtD);
            if (!methodName.empty()) {
                const std::optional<::trust::MethodRef> member = treg.methods().findMethodInfo(srcD, methodName);
                if (member.has_value() && !member->isNative) {
                    const std::vector<TypeId> sigs = effectiveMethodSignatures(m_actx.registry(), srcD, *member);
                    if (sigs.size() == 1) {
                        const auto* fd = treg.store().getTypeDataAs<FunctionTypeData>(getUnqualifiedType(sigs.front()));
                        if (fd != nullptr && fd->paramTypes.empty() && treg.store().desugaredTypeId(fd->returnType) == tgtD) {
                            // [call.single-entity-and-axes]: идентичность конверсии — `DeclId` члена-конверсии (без bool-флага и повторного имени).
                            EXPECT(member->entries.size() == 1 && member->entries.front().decl.isValid() &&
                                   "declared conversion: chosen member has no DeclId ([call.single-entity-and-axes])");
                            if (member->entries.size() == 1 && member->entries.front().decl.isValid()) {
                                applyCallSelection(dl, member->entries.front().decl, getUnqualifiedType(sigs.front()), conversionCallAxes(), member->owner);
                            }
                        }
                    }
                }
            }
        }
    }
    // Устаревший конструктор (`@[deprecated@]` на ctor-члене `.src`): предупреждение на построении
    // `:T(args)`. Ключ — тип-владелец (шаблон для инстанса) + арность.
    if (dl.prefix && target != INVALID_TYPE_ID && !dl.m_body.empty()) {
        const TypeId ctorOwner = reg.read().store().nativeTemplateOwner(target);
        if (const std::string* msg = m_actx.registry().annotations().deprecatedCtorMessage(ctorOwner, dl.m_body.size()); msg != nullptr) {
            semantic::reportDeprecatedMessage(m_actx.ctx(), *msg, dl.range());
        }
    }
    // Номинальный каст из стёртого `:Any` через `:T(...)` ЗАПРЕЩЁН: для class/record-цели это
    // именно динамический каст, его выражает `~>`/`~>?`. Numeric/string/dict-конверсии (не класс)
    // и конструирование из словаря (:Dict источник) правилом НЕ затрагиваются — это разные операции.
    if (dl.prefix && target != INVALID_TYPE_ID && dl.castSourceType.getTypeId() != INVALID_TYPE_ID) {
        const TypeReadModel& treg = reg.read();
        const TypeId srcD = treg.store().desugaredTypeId(dl.castSourceType.getTypeId());
        const TypeId anyD = treg.store().desugaredTypeId(treg.getType(type_generic::Any));
        // class-цель каста `:T(...)` — record / нативный класс / ПОЛЬЗОВАТЕЛЬСКИЙ нативный шаблон.
        // Встроенные производные типы (строки) — конверсии (`any_to`), не класс-каст.
        const bool targetIsClass = treg.store().isRecordType(target) || treg.store().isNativeClassType(target) ||
                                   (treg.store().isNativeTemplateType(target) && !isBuiltinDerivedType(target, treg));
        if (srcD == anyD && targetIsClass) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCasting, dl.range());
            m_actx.facts().setExprType(&dict_node, INVALID_TYPE_ID);
            return;
        }
    }
    // Обратная объявленная конверсия Tensor→Str: требует rank-1 (коды одной размерности). Tensor→Dict
    // ранг не ограничивает (форма задаёт вложенность) — тип цели Dict устанавливается ниже общим путём.
    if (dl.prefix && target != INVALID_TYPE_ID && tensorReverseKindOf(reg.read(), dl.castSourceType.getTypeId(), target) == TensorReverseKind::ToString) {
        const auto& dims = reg.read().store().tensorDimensions(dl.castSourceType.getTypeId());
        if (!dims.empty() && dims.size() != 1) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticTensorTo, dl.range());
            m_actx.facts().setExprType(&dict_node, INVALID_TYPE_ID);
            return;
        }
    }
    const TypeId tupleId = reg.read().getType(type_category::Tuple);
    // Именованные аргументы конструкции: для record с объявленным конструктором — вызов
    // конструктора; без конструктора — агрегатная инициализация полей (designated). Для прочих
    // типов (native class/template) named-binding выполняется ниже/диагностируется.
    // Конструкция record-типа `:T(args)` с объявленным конструктором — ВЫЗОВ конструктора,
    // а не каст: резолвим перегрузку единым bound-резолвером (как CallExpr).
    bool constructorHandled = false;
    // Синтаксические аргументы конструкции `:T(...)` как список вызова: элементам `name = value`
    // — имя (именованный аргумент), прочим — позиционный. Единый сборщик для record/native-конструкторов.
    const auto collectCtorRawArgs = [&](bool* hasNamedOut) {
        std::vector<AstNodePtr> rawArgs;
        rawArgs.reserve(dl.m_body.size());
        bool namedFound = false;
        for (const auto& el : dl.m_body) {
            if (!el || !el->is<ElementMember>()) {
                continue;
            }
            const auto& member = static_cast<const ElementMember&>(*el);
            if (!member.m_value) {
                continue;
            }
            const std::string memberName(member.text());
            if (memberName.empty()) {
                rawArgs.push_back(member.m_value);
            } else {
                namedFound = true;
                rawArgs.push_back(std::make_shared<CallArgument>(memberName, member.m_value, &m_actx.ctx().attrs()));
            }
        }
        if (hasNamedOut != nullptr) {
            *hasNamedOut = namedFound;
        }
        return rawArgs;
    };
    if (dl.prefix && target != INVALID_TYPE_ID && dl.m_type && dl.m_type->kind() == ParserToken::Kind::TypeName && reg.read().store().isRecordType(target)) {
        const Symbol* typeSym = m_actx.symbols().resolve(requiredText(*dl.m_type));
        const AstNodeBase* recordDeclNode = (typeSym != nullptr && typeSym->decl != nullptr) ? reflect_internal::recordNodeOf(*typeSym->decl) : nullptr;
        if (recordDeclNode != nullptr && recordDeclNode->kind() == ParserToken::Kind::StructDecl) {
            const std::vector<AstNodePtr> rawArgs = collectCtorRawArgs(nullptr);
            const TypeStore& store = reg.read().store();
            TypeId ownerType = store.desugaredTypeId(target);
            if (const auto inst = store.instanceOf(ownerType); inst.has_value()) {
                ownerType = inst->templateOf;
            }
            const ResolvedBoundConstructor resolved = resolveRecordConstructorBound(m_actx, ownerType, rawArgs, dl.range(), target);
            if (resolved.resolved()) {
                applyResolvedConstructor(m_actx, dl, resolved);
                checkNonConstNativeRefArguments(m_actx, dl, resolved.signature());
                constructorHandled = true;
            } else if (!resolved.candidateSignatures.empty()) {
                reportConstructorFailure(m_actx, resolved);
                m_actx.facts().setExprType(&dl, INVALID_TYPE_ID);
                return;
            }
        }
    }
    if (!constructorHandled && dl.prefix && target != INVALID_TYPE_ID &&
        (reg.read().store().isNativeClassType(target) || reg.read().store().isNativeTemplateType(target))) {
        const TypeId td = reg.read().store().desugaredTypeId(target);
        bool hasNamed = false;
        const std::vector<AstNodePtr> rawArgs = collectCtorRawArgs(&hasNamed);
        const ResolvedBoundConstructor resolved = resolveNativeConstructorBound(m_actx, td, rawArgs, dl.range());
        if (resolved.resolved()) {
            applyResolvedConstructor(m_actx, dl, resolved);
            checkNonConstNativeRefArguments(m_actx, dl, resolved.signature());
            constructorHandled = true;
        } else if (hasNamed && !resolved.candidateSignatures.empty()) {
            reportConstructorFailure(m_actx, resolved);
            m_actx.facts().setExprType(&dl, INVALID_TYPE_ID);
            return;
        }
        if (!constructorHandled && hasNamed) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticNamedConstructor, dl.range(), reg.read().printer().typeNameOf(target));
            m_actx.facts().setExprType(&dl, INVALID_TYPE_ID);
            return;
        }
    }
    if (!constructorHandled && dl.prefix && target != INVALID_TYPE_ID && reg.read().store().isRecordType(target)) {
        bool hasNamed = false;
        for (const auto& el : dl.m_body) {
            if (el && el->is<ElementMember>() && !static_cast<const ElementMember&>(*el).text().empty()) {
                hasNamed = true;
                break;
            }
        }
        if (hasNamed) {
            if (reg.read().store().isRecordTemplate(target)) {
                m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticNamedConstructor, dl.range(), reg.read().printer().typeNameOf(target));
                m_actx.facts().setExprType(&dl, INVALID_TYPE_ID);
                return;
            }
            if (!m_actx.ctx().target().supportsCppStandard(cppFeatureMinStandard(CppFeature::DesignatedInitializer))) {
                m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCppStandardTooLow, dl.range(), "designated initializer",
                                                cppStandardSpelling(cppFeatureMinStandard(CppFeature::DesignatedInitializer)),
                                                m_actx.ctx().target().targetInfo().cpp_standard);
                m_actx.facts().setExprType(&dl, INVALID_TYPE_ID);
                return;
            }
            std::vector<std::pair<std::string, const AstNodeBase*>> raw;
            for (const auto& el : dl.m_body) {
                if (!el || !el->is<ElementMember>()) {
                    continue;
                }
                const auto& member = static_cast<const ElementMember&>(*el);
                raw.emplace_back(std::string(member.text()), member.m_value.get());
            }
            AggregateFieldBinding binding = bindAggregateFields(m_actx, target, raw);
            if (!binding.ok) {
                const std::string what = std::format("aggregate initialization of '{}'", reg.read().printer().typeNameOf(target));
                m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticNoMatchingOverload, dl.range(), what,
                                                formatAggregateFieldBindingError(binding));
                m_actx.facts().setExprType(&dl, INVALID_TYPE_ID);
                return;
            }
            applyAggregateInitialization(dl, std::move(binding.boundArguments));
        } else {
            // Позиционная агрегатная конструкция `:T(args)` без объявленного конструктора:
            // лишние аргументы/несовместимые типы отвергаются семантикой ([diag.fail-closed]).
            std::vector<const AstNodeBase*> positionalValues;
            for (const auto& el : dl.m_body) {
                if (el && el->is<ElementMember>() && static_cast<const ElementMember&>(*el).m_value) {
                    positionalValues.push_back(static_cast<const ElementMember&>(*el).m_value.get());
                }
            }
            const PositionalAggregateFailure failure = checkPositionalAggregate(m_actx, target, positionalValues);
            if (failure.failed()) {
                reportPositionalAggregateFailure(m_actx, dl.range(), target, failure);
                m_actx.facts().setExprType(&dl, INVALID_TYPE_ID);
                return;
            }
        }
    }
    // Тензорная value-конструкция `:Tensor[2,2](1,2,3,4)` / `:Tensor[3](1,2,3):Float32`:
    // dims сохраняются в IdentType (см. term_to_ast), dtype - из хвостовой аннотации или
    // join значений. Абстрактный `:Tensor` без dims/dtype достраивается в analyzeTensorInit.
    if (dl.prefix && dl.m_type && dl.m_type->kind() == ParserToken::Kind::TypeName) {
        const auto* it = dynamic_cast<const IdentType*>(dl.m_type.get());
        const auto baseTid = m_actx.types().lookupTypeName(requiredText(*dl.m_type));
        if (it != nullptr && baseTid.has_value() && reg.store().isTensorLike(*baseTid)) {
            const bool sparse = reg.read().store().desugaredTypeId(*baseTid) == reg.read().getType(type::SparseTensor);
            std::vector<uint64_t> dims;
            if (it->dims()) {
                for (const auto& d : *it->dims()) {
                    if (!d || d->kind() != ParserToken::Kind::IntLiteral) {
                        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticTensorShape, d ? d->range() : dl.range());
                        m_actx.facts().setExprType(&dl, INVALID_TYPE_ID);
                        return;
                    }
                    unsigned long long v = 0;
                    if (!parseDecimalUInt(requiredText(*d), v)) {
                        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticTensorDimension, d->range(), std::string(requiredText(*d)));
                        m_actx.facts().setExprType(&dl, INVALID_TYPE_ID);
                        return;
                    }
                    dims.push_back(v);
                }
            }
            // Одиночный операнд Str/Dict/Tensor — ОБЪЯВЛЕННАЯ конверсия (`:Tensor("str")`,
            // `:Tensor((dict,))`, `:Tensor(t)`): кодоген эмитит именованную фабрику провайдера
            // (fromString — коды символов, fromDict — структура словаря) либо reshape. Решение —
            // tensorSourceKindOf (единый владелец, общий с семантикой присваивания и кодогеном).
            if (dl.m_body.size() == 1 && dl.m_body.front() && dl.m_body.front()->is<ElementMember>()) {
                const auto& only = static_cast<const ElementMember&>(*dl.m_body.front());
                const TensorSourceKind srcKind = only.m_value ? tensorSourceKindOf(reg, only.resultType.getTypeId()) : TensorSourceKind::Other;
                if (srcKind != TensorSourceKind::Other) {
                    TypeId convElem = INVALID_TYPE_ID;
                    if (dl.arrayElementAnnotation) {
                        if (!m_actx.types().resolveAnnotationWithDiagnostic(*dl.arrayElementAnnotation, convElem)) {
                            m_actx.facts().setExprType(&dl, INVALID_TYPE_ID);
                            return;
                        }
                    }
                    if (convElem == INVALID_TYPE_ID && srcKind == TensorSourceKind::Str) {
                        convElem = reg.read().store().stringElementType(only.resultType.getTypeId());
                    } else if (convElem == INVALID_TYPE_ID && srcKind == TensorSourceKind::Tensor) {
                        convElem = reg.read().store().tensorElementType(only.resultType.getTypeId());
                    } else if (convElem == INVALID_TYPE_ID && srcKind == TensorSourceKind::Dict && isNestedArrayLiteral(only.m_value.get())) {
                        std::vector<TypeId> raw;
                        int64_t count = 0;
                        collectTensorLeaves(static_cast<const DictLiteralNode&>(*only.m_value), raw, count);
                        convElem = resolveUnionType(raw, ScalarWidthPolicy::kDeclared, &dl);
                    } else if (convElem == INVALID_TYPE_ID && srcKind == TensorSourceKind::Range) {
                        convElem = reg.read().store().rangeElementType(only.resultType.getTypeId());
                    }
                    if (convElem == INVALID_TYPE_ID) {
                        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCannotInferThe, dl.range());
                        m_actx.facts().setExprType(&dl, INVALID_TYPE_ID);
                        return;
                    }
                    convElem = getUnqualifiedType(convElem);
                    // Источник-литерал (строка/словарь) + статическая форма: размер проверяется
                    // СТАТИЧЕСКИ единым правилом (tensor_source_check, общий с присваиванием `t := src`).
                    if (only.m_value) {
                        if (const auto shapeError = tensor_source::tensorSourceShapeError(only.m_value.get(), dims)) {
                            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticError7, dl.range(), *shapeError);
                            m_actx.facts().setExprType(&dl, INVALID_TYPE_ID);
                            return;
                        }
                    }
                    const TypeId convType = reg.interner().getOrCreateTensorType(convElem, dims, sparse);
                    dl.tensorType = QualType::fromTypeId(convType);
                    m_actx.facts().setExprType(&dl, convType);
                    return;
                }
            }
            TypeId elem = INVALID_TYPE_ID;
            if (dl.arrayElementAnnotation) {
                if (!m_actx.types().resolveAnnotationWithDiagnostic(*dl.arrayElementAnnotation, elem)) {
                    m_actx.facts().setExprType(&dl, INVALID_TYPE_ID);
                    return;
                }
            }
            if (elem == INVALID_TYPE_ID) {
                std::vector<TypeId> raw;
                int64_t count = 0;
                collectTensorLeaves(dl, raw, count);
                elem = resolveUnionType(raw, ScalarWidthPolicy::kDeclared, &dl);
            }
            const TypeId targetTensor = (elem != INVALID_TYPE_ID) ? reg.interner().getOrCreateTensorType(elem, dims, sparse) : *baseTid;
            analyzeTensorInit(dl, targetTensor);
            return;
        }
    }
    if (reg.store().isTensorLike(target)) {
        analyzeTensorInit(dl, target);
        return;
    }
    if (target != INVALID_TYPE_ID && (reg.read().store().desugaredTypeId(target) == tupleId ||
                                      reg.read().store().getTypeDataAs<TupleTypeData>(reg.read().store().desugaredTypeId(target)) != nullptr)) {
        dl.setKind(ParserToken::Kind::Tuple);
        // Объявленный СТРУКТУРНЫЙ Tuple (`Tuple(:Int32,:Int32)`): результат — сам объявленный тип;
        // число элементов обязано совпасть, иначе кодоген собрал бы невалидный C++ (тихого fallback нет).
        if (const auto* td = reg.read().store().getTypeDataAs<TupleTypeData>(reg.read().store().desugaredTypeId(target)); td != nullptr) {
            std::size_t provided = 0;
            for (const auto& el : dl.m_body) {
                if (el && el->is<ElementMember>()) {
                    ++provided;
                }
            }
            if (provided != td->elements.size()) {
                m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticTupleArity, dl.range(), provided, td->elements.size());
                m_actx.facts().setExprType(&dict_node, INVALID_TYPE_ID);
                return;
            }
            m_actx.facts().setExprType(&dict_node, target);
            return;
        }
        std::vector<std::pair<std::string, QualType>> elems;
        elems.reserve(dl.m_body.size());
        for (const auto& el : dl.m_body) {
            if (!el || !el->is<ElementMember>()) {
                continue;
            }
            const auto& a = static_cast<const ElementMember&>(*el);
            elems.emplace_back(std::string(a.text()), a.resultType);
        }
        const TypeId t = reg.interner().getOrCreateTupleType(std::move(elems));
        if (t != INVALID_TYPE_ID) {
            m_actx.facts().setExprType(&dict_node, t);
        }
        return;
    }
    // Конструкция шаблон-типа-массива `:vector<Int32>(...)` (нативный шаблон → интернированный
    // Array<Elem>): элемент уже известен из шаблона - фиксируем arrayType для emitArrayLiteral
    // (`std::vector<Elem>{...}`), не выводя элемент по значениям.
    if (target != INVALID_TYPE_ID && reg.read().store().isArrayType(target)) {
        dl.arrayType = QualType::fromTypeId(target);
        m_actx.facts().setExprType(&dict_node, target);
        return;
    }
    // Конструкция контейнера с префиксной аннотацией:
    //   `:Array(...)` / `:Array^(...)` → ФИКСИРОВАННЫЙ Array<Elem,[N]> (C++ std::array);
    //   `:Vector(...)`                 → ДИНАМИЧЕСКИЙ Vector<Elem>     (C++ std::vector).
    // Элементный тип выводится из значений (join) либо хвостовой аннотации `):Elem`.
    // Вид задаёт trust-тип-цель, НЕ константность ([fact.owner]): константность — только QualType-квалификатор.
    const TypeId arrayId = reg.read().getType(type::Array);
    const TypeId vectorId = reg.read().getType(type::Vector);
    const TypeId targetCanon = (target != INVALID_TYPE_ID) ? reg.read().store().desugaredTypeId(target) : INVALID_TYPE_ID;
    const bool toArray = targetCanon != INVALID_TYPE_ID && targetCanon == reg.read().store().desugaredTypeId(arrayId);
    const bool toVector = targetCanon != INVALID_TYPE_ID && targetCanon == reg.read().store().desugaredTypeId(vectorId);
    if (toArray || toVector) {
        bool isConst = false;
        if (const AstNodeBase* mtype = dl.m_type.get()) {
            if (const AstNodeAttr* a = mtype->as_attr()) {
                isConst = a->has_attr(m_actx.ctx().attrs(), attr::Const);
            }
        }
        // Элементный тип: хвостовая аннотация `:Array(...):Elem` (arrayElementAnnotation)
        // приоритетнее; иначе join значений.
        TypeId elemType = INVALID_TYPE_ID;
        if (dl.arrayElementAnnotation) {
            if (!m_actx.types().resolveAnnotationWithDiagnostic(*dl.arrayElementAnnotation, elemType)) {
                m_actx.facts().setExprType(&dl, INVALID_TYPE_ID);
                return;
            }
        }
        if (elemType == INVALID_TYPE_ID) {
            std::vector<TypeId> raw;
            for (const auto& el : dl.m_body) {
                if (!el || !el->is<ElementMember>()) {
                    continue;
                }
                const auto& a = static_cast<const ElementMember&>(*el);
                TypeId et = a.resultType.getTypeId();
                if (et == INVALID_TYPE_ID && a.m_value) {
                    et = m_actx.facts().exprType(*a.m_value);
                }
                if (et != INVALID_TYPE_ID) {
                    raw.push_back(et);
                }
            }
            // Узкая разрядность (как у литерала `[...]`): `:Array(1,2,3)` → std::array<int8_t, 3>.
            elemType = resolveUnionType(raw, ScalarWidthPolicy::kDeclared, &dl);
        }
        if (elemType == INVALID_TYPE_ID) {
            elemType = reg.read().getType(type_generic::Any);
        }
        elemType = getUnqualifiedType(elemType);
        // FILLING `... expr ...`: число позиций неизвестно. Для фиксированного Array это делает N
        // невыводимым (кодоген выдаст диагностику); Vector от числа позиций не зависит.
        const EllipsisInfo ell = scanArrayEllipsis(dl);
        TypeId arrBase = INVALID_TYPE_ID;
        if (toVector) {
            arrBase = reg.interner().getOrCreateVectorType(elemType);
        } else {
            const std::vector<uint64_t> dims =
                (ell.form != EllipsisForm::None) ? std::vector<uint64_t>{} : std::vector<uint64_t>{static_cast<uint64_t>(dl.m_body.size())};
            arrBase = reg.interner().getOrCreateArrayType(elemType, dims);
        }
        if (arrBase != INVALID_TYPE_ID) {
            const QualType arr = isConst ? QualType::fromTypeId(arrBase).withConst() : QualType::fromTypeId(arrBase);
            dl.arrayType = arr;
            m_actx.facts().setExprState(&dict_node, arr);
        }
        return;
    }
    // Явный каст между семействами Char/Str<Element> НЕ определён: семейства — разные типы, а
    // checked_cast проверяет только числовой диапазон. Конверсия — методы toNarrow()/toWide()/toUtf8()/toUtf16()/toUtf32().
    // источник `:Any` (извлечение по тегу, any_to) правилом не затрагивается.
    if (dl.prefix && target != INVALID_TYPE_ID && dl.castSourceType.getTypeId() != INVALID_TYPE_ID) {
        const TypeReadModel& treg = reg.read();
        TypeId src = treg.store().desugaredTypeId(dl.castSourceType.getTypeId());
        // Нативная ссылка `ref` читается как значение: `:StrChar(s)` для `s: ref<StrChar>` —
        // копия целевого семейства, а не кросс-семейный каст.
        const std::optional<RefType> srcRefKind = typeRefOf(treg.store().desugaredTypeId(src));
        if (srcRefKind.has_value() && isLvalueNativeRefKind(*srcRefKind)) {
            const TypeId pointee = treg.store().getPointeeType(src);
            if (pointee != INVALID_TYPE_ID) {
                src = treg.store().desugaredTypeId(pointee);
            }
        }
        const TypeId dst = treg.store().desugaredTypeId(target);
        const Group sg = typeGroupOf(src);
        if (isCharStringFamilyGroup(sg) && sg == typeGroupOf(dst) && src != dst) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCharacter, dl.range(), treg.printer().typeNameOf(src),
                                            treg.printer().typeNameOf(dst));
            m_actx.facts().setExprType(&dict_node, INVALID_TYPE_ID);
            return;
        }
    }
    // `:Char(" ")` — односимвольный строковый литерал коэрцируется в элемент-символ СВОЕЙ семьи
    // (цель — символьный тип). По умолчанию литерал остаётся строкой; несовпадение размера/семьи —
    // явная диагностика (иначе C++ получал бы `checked_cast<char>(" ")`).
    if (dl.prefix && target != INVALID_TYPE_ID && dl.m_body.size() == 1 && dl.m_body.front() && dl.m_body.front()->is<ElementMember>()) {
        const auto& only = static_cast<const ElementMember&>(*dl.m_body.front());
        if (only.m_value && is_string_literal_kind(only.m_value->kind())) {
            const TypeReadModel& treg = reg.read();
            const TypeId dst = treg.store().desugaredTypeId(target);
            if (treg.groupOf(dst) == Group::kChars && !typeRefOf(getTypeKind(dst)).has_value()) {
                const auto& lit = static_cast<const Literal&>(*only.m_value);
                const std::optional<StringLiteralChar> cls = classifyStringLiteral(lit, treg, m_actx.ctx().target());
                if (cls.has_value()) {
                    if (treg.store().stringFamilyCodeOf(cls->element) != treg.store().stringFamilyCodeOf(dst)) {
                        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCharacter, dl.range(), treg.printer().typeNameOf(cls->element),
                                                        treg.printer().typeNameOf(dst));
                        m_actx.facts().setExprType(&dict_node, INVALID_TYPE_ID);
                        return;
                    }
                    if (cls->count != 1) {
                        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCharLiteral, dl.range(), cls->count, treg.printer().typeNameOf(dst));
                        m_actx.facts().setExprType(&dict_node, INVALID_TYPE_ID);
                        return;
                    }
                    const_cast<Literal&>(lit).convertedCharType = dst;
                }
            }
        }
    }
    const TypeId litType = (target != INVALID_TYPE_ID) ? target : reg.read().getType(type::Dict);
    if (litType != INVALID_TYPE_ID) {
        m_actx.facts().setExprType(&dict_node, litType);
    }
}

// Анализ литерала массива `[1,2:Int8,3,]` / `[1,2,3,]:Int32` / `[[1,2,],[3,4,],]` (вложенный).
// Элементы - ElementMember (имя пустое, значение в m_value, явный тип в m_type). Тип элемента: явная
// аннотация `]:Type` (приоритет), затем явная аннотация элемента (`2:Int8`), затем общий тип
// (если все элементы одного канонического типа - напр. вложенные Array<Elem> для многомерных),
// затем join'элементных типов. Результат - интернированный структурный массив `Array<Elem>`
// (инстанс `:Array`); тип сохраняется на узле (DictLiteralNode::arrayType) и в кеше выражений.
// Вложенные массивы-литералы строят многомерный `Array<Array<...>>` (анализ работает;
// «не реализовано» - только на кодогенерации тензора).
void ContainerTyper::analyzeArrayInit(DictLiteralNode& node) {
    TypeId declaredType = INVALID_TYPE_ID;
    {
        TypeSystem& reg0 = m_actx.registry();
        if (node.m_type) {
            if (!m_actx.types().resolveAnnotationWithDiagnostic(*node.m_type, declaredType)) {
                m_actx.facts().setExprType(&node, INVALID_TYPE_ID);
                return;
            }
            if (reg0.store().isTensorLike(declaredType)) {
                analyzeTensorInit(node, declaredType);
                return;
            }
        }
    }
    TypeSystem& reg = m_actx.registry();
    // Семейство «замыкающего» многоточия (`... expr ...` / `...`): структурные правила проверяются
    // здесь (не зависят от типа-цели); capacity/типы и МАТЕРИАЛИЗАЦИЯ - в coerceArrayInitToTarget.
    const EllipsisInfo ell = scanArrayEllipsis(node);
    if (!validateEllipsis(ell, node, m_actx, "array elements")) {
        discardEllipsisElements(node.m_body, true);
    }
    std::vector<TypeId> raw;           // сырые (clearInferred) типы элементов
    std::vector<TypeId> explicitTypes; // типы из явных аннотаций элементов (`2:Int8`)
    bool hasArrayElement = false;      // хотя бы один элемент - массив (многомерный литерал)
    TypeId firstArrayElemType = INVALID_TYPE_ID;
    for (auto& el : node.m_body) {
        if (!el || !el->is<ElementMember>()) {
            continue;
        }
        auto& a = static_cast<ElementMember&>(*el);
        // Элемент-многоточие (`... expr ...` / `...`): НЕ явный элемент (число позиций задаёт
        // тип-цель). Операнд Fill всё же участвует в выводе элементного типа (join).
        if (a.m_value && (a.m_value->kind() == ParserToken::Kind::Filling || a.m_value->kind() == ParserToken::Kind::Ellipsis)) {
            if (a.m_value->kind() == ParserToken::Kind::Filling) {
                m_core.analyzeNode(a.m_value);
                const TypeId ft = m_actx.facts().exprType(*a.m_value);
                a.resultType = QualType::fromTypeId(ft);
                if (ft != INVALID_TYPE_ID) {
                    raw.push_back(getUnqualifiedType(ft));
                }
            }
            continue;
        }
        TypeId et = INVALID_TYPE_ID;
        if (a.m_value) {
            m_core.analyzeNode(a.m_value);
            et = m_actx.facts().exprType(*a.m_value);
        }
        // Явная аннотация элемента (`2:Int8`) имеет приоритет над выведенным типом.
        if (a.m_type) {
            TypeId annType = INVALID_TYPE_ID;
            if (m_actx.types().resolveAnnotationWithDiagnostic(*a.m_type, annType)) {
                et = annType;
                explicitTypes.push_back(et);
            }
        }
        a.resultType = QualType::fromTypeId(et);
        if (et != INVALID_TYPE_ID) {
            const TypeId ct = getUnqualifiedType(et);
            raw.push_back(ct);
            // Элемент - массив (вложенный литерал/многомерность): детектируем независимо от типа.
            if (reg.read().store().isArrayType(ct)) {
                hasArrayElement = true;
                if (firstArrayElemType == INVALID_TYPE_ID) {
                    firstArrayElemType = ct;
                }
            }
        }
    }
    // Тип элемента: явная аннотация `]:Type` приоритетнее; затем явные аннотации элементов
    // (`2:Int8` типизирует весь массив); затем общий тип (узкая разрядность, resolveUnionType).
    TypeId elemType = INVALID_TYPE_ID;
    if (declaredType != INVALID_TYPE_ID) {
        elemType = declaredType;
    }
    if (elemType == INVALID_TYPE_ID && !explicitTypes.empty()) {
        elemType = getUnqualifiedType(explicitTypes.front());
    }
    if (elemType == INVALID_TYPE_ID) {
        elemType = resolveUnionType(raw, ScalarWidthPolicy::kDeclared, &node);
    }
    // Многомерный литерал: если есть элементы-массивы, а выведенный элементный тип не массив
    // (гетерогенные внутренние массивы, напр. `[[1,2],[3,4]]`), берём тип первого массива-элемента -
    // так внешний тип становится Array<Array<...>> и кодогенерация выдаёт «не реализовано».
    if (elemType == INVALID_TYPE_ID && hasArrayElement && firstArrayElemType != INVALID_TYPE_ID) {
        elemType = firstArrayElemType;
    }
    if (elemType == INVALID_TYPE_ID) {
        elemType = reg.read().getType(type_generic::Any);
    }
    elemType = getUnqualifiedType(elemType);
    // Литерал `[...]` без явного типа: неконстантный → ДИНАМИЧЕСКИЙ Vector (C++ std::vector).
    // Фиксированный Array (std::array, N) задаётся аннотацией `:Elem[N]` / `:Array(...)`;
    // константная цель коэрцируется в coerceArrayInitToTarget. Число позиций в identity Vector
    // не входит (размер — рантайм-факт), проверка границ остаётся в trust::seq_at.
    const TypeId arrType = reg.interner().getOrCreateVectorType(elemType);
    if (arrType != INVALID_TYPE_ID) {
        node.arrayType = QualType::fromTypeId(arrType);
        m_actx.facts().setExprType(&node, arrType);
    }
}

// Анализ тензорного литерала/конструкции: `[1,2,3,]:Tensor`, `[...]:Float32` в тензорной
// цели, `:Tensor[2,2](:Float32)(1,2,3,4)` и `:Tensor[3](1,2,3)`. Тип элемента: цель →
// хвостовая аннотация → join типов листьев. Форма: цель → вывод из вложенности → [count].
void ContainerTyper::analyzeTensorInit(DictLiteralNode& node, TypeId target) {
    TypeSystem& reg = m_actx.registry();
    const bool sparse = reg.read().store().isSparseTensorType(target) || reg.read().store().desugaredTypeId(target) == reg.read().getType(type::SparseTensor);

    // Диапазон как ЕДИНСТВЕННЫЙ инициализатор (`:Elem[dims](a..b)`): элементы берутся из диапазона
    // (фабрика `fromRange`), форма — из типа-цели; это НЕ литерал значений.
    if (node.m_body.size() == 1 && node.m_body.front() && node.m_body.front()->is<ElementMember>()) {
        auto& onlyNode = static_cast<ElementMember&>(*node.m_body.front());
        if (onlyNode.m_value && m_actx.facts().exprType(*onlyNode.m_value) == INVALID_TYPE_ID) {
            m_core.analyzeNode(onlyNode.m_value);
        }
        const TypeId srcType = onlyNode.m_value ? m_actx.facts().exprType(*onlyNode.m_value) : INVALID_TYPE_ID;
        if (srcType != INVALID_TYPE_ID && tensorSourceKindOf(reg.read(), srcType) == TensorSourceKind::Range) {
            TypeId elem = reg.read().store().tensorElementType(target);
            if (elem == INVALID_TYPE_ID || elem == reg.read().getType(type_generic::Auto)) {
                elem = reg.read().store().rangeElementType(srcType);
            }
            if (elem != INVALID_TYPE_ID) {
                elem = getUnqualifiedType(elem);
            }
            if (elem == INVALID_TYPE_ID) {
                m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCannotInferTheElementType, node.range());
                m_actx.facts().setExprType(&node, INVALID_TYPE_ID);
                return;
            }
            const std::vector<uint64_t> targetShape = reg.read().store().tensorDimensions(target);
            if (onlyNode.m_value) {
                if (const auto shapeError = tensor_source::tensorSourceShapeError(onlyNode.m_value.get(), targetShape)) {
                    m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticError8, node.range(), *shapeError);
                    m_actx.facts().setExprType(&node, INVALID_TYPE_ID);
                    return;
                }
            }
            const TypeId tt = reg.interner().getOrCreateTensorType(elem, targetShape, sparse);
            node.tensorType = QualType::fromTypeId(tt);
            m_actx.facts().setExprType(&node, tt);
            return;
        }
    }

    // Анализ значений (вложенные литералы анализируются рекурсивно своими путями).
    for (auto& el : node.m_body) {
        if (!el || !el->is<ElementMember>()) {
            continue;
        }
        auto& a = static_cast<ElementMember&>(*el);
        if (a.m_value) {
            m_core.analyzeNode(a.m_value);
            a.resultType = m_actx.facts().exprState(*a.m_value);
        }
        if (a.m_type) {
            TypeId annType = INVALID_TYPE_ID;
            if (m_actx.types().resolveAnnotationWithDiagnostic(*a.m_type, annType)) {
                a.resultType = QualType::fromTypeId(annType);
            }
        }
    }
    // Элементный тип: цель → хвостовая аннотация `:Tensor(...):Elem` → join листьев.
    TypeId elem = reg.read().store().tensorElementType(target);
    if (elem == reg.read().getType(type_generic::Auto)) {
        elem = INVALID_TYPE_ID; // dtype выводится из инициализатора
    }
    if (elem == INVALID_TYPE_ID && node.arrayElementAnnotation) {
        if (!m_actx.types().resolveAnnotationWithDiagnostic(*node.arrayElementAnnotation, elem)) {
            m_actx.facts().setExprType(&node, INVALID_TYPE_ID);
            return;
        }
    }
    // Литерал `[...]:Elem` в тензорной цели: `Elem` лежит в m_type (не arrayElementAnnotation),
    // если это не тензорная аннотация.
    TypeId declaredElem = INVALID_TYPE_ID;
    if (elem == INVALID_TYPE_ID && node.m_type) {
        if (!m_actx.types().resolveAnnotationWithDiagnostic(*node.m_type, declaredElem)) {
            m_actx.facts().setExprType(&node, INVALID_TYPE_ID);
            return;
        }
        if (declaredElem != INVALID_TYPE_ID && !reg.store().isTensorLike(declaredElem)) {
            elem = declaredElem;
        }
    }
    std::vector<TypeId> raw;
    int64_t count = 0;
    collectTensorLeaves(node, raw, count);
    if (elem == INVALID_TYPE_ID) {
        elem = resolveUnionType(raw, ScalarWidthPolicy::kDeclared, &node);
    }
    if (elem == INVALID_TYPE_ID) {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCannotInferTheElement, node.range());
        m_actx.facts().setExprType(&node, INVALID_TYPE_ID);
        return;
    }
    elem = getUnqualifiedType(elem);

    // Форма: цель → вывод из вложенности. `...`/`... expr ...` требуют ИЗВЕСТНОЙ формы цели
    // (число позиций = произведение размерностей); раскрытие — ЕДИНЫЙ примитив ellipsis.cpp
    // (общий с массивами/аргументами вызова), без отдельного механизма.
    std::vector<uint64_t> shape = reg.read().store().tensorDimensions(target);
    const EllipsisInfo ell = scanArrayEllipsis(node);
    if (ell.form != EllipsisForm::None) {
        if (shape.empty()) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticTensorFiller, node.range());
            m_actx.facts().setExprType(&node, INVALID_TYPE_ID);
            return;
        }
        if (!validateEllipsis(ell, node, m_actx, "tensor elements")) {
            discardEllipsisElements(node.m_body, true);
            m_actx.facts().setExprType(&node, INVALID_TYPE_ID);
            return;
        }
        const size_t capacity = static_cast<size_t>(shapeProduct(shape));
        if (!expandArrayEllipsis(node, m_actx, ell, capacity, elem)) {
            m_actx.facts().setExprType(&node, INVALID_TYPE_ID);
            return;
        }
        raw.clear();
        count = 0;
        collectTensorLeaves(node, raw, count);
    }
    if (shape.empty()) {
        // Вывод формы из вложенных литералов; нерегулярная вложенность - ошибка.
        std::optional<std::vector<uint64_t>> inferred = inferTensorShapeFromNesting(node);
        if (!inferred) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticTensorInitializerIs, node.range());
            m_actx.facts().setExprType(&node, INVALID_TYPE_ID);
            return;
        }
        shape = std::move(*inferred);
    }

    const int64_t expected = shapeProduct(shape);
    if (expected != count) {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticTensorInitializer, node.range(), count, expected);
        m_actx.facts().setExprType(&node, INVALID_TYPE_ID);
        return;
    }
    const TypeId tensorType = reg.interner().getOrCreateTensorType(elem, shape, sparse);
    if (tensorType == INVALID_TYPE_ID) {
        m_actx.facts().setExprType(&node, INVALID_TYPE_ID);
        return;
    }
    node.tensorType = QualType::fromTypeId(tensorType);
    m_actx.facts().setExprType(&node, tensorType);
}

// Target-directed материализация литерала-массива к ЦЕЛЕВОМУ контейнерному типу
// (`Vector<Elem>` / `Array<Elem,N>`): рекурсивно приводит вложенные литералы и элементы к
// элементному типу цели; строгая длина `Array<Elem,N>` без явного заполнителя (`... expr ...`/`...`,
// разворачиваются существующим `expandArrayEllipsis` с capacity=N). Форма/элементы используют
// единое правило `arrayLiteralTargetCompatible` (то же, что при ранжировании перегрузок).
void ContainerTyper::coerceArrayInitToTarget(DictLiteralNode& node, TypeId targetType) {
    TypeSystem& reg = m_actx.registry();
    if (targetType == INVALID_TYPE_ID) {
        return;
    }
    if (reg.store().isTensorLike(targetType)) {
        analyzeTensorInit(node, targetType);
        return;
    }
    // Цель — набор-значение (variant): контейнерный литерал относится к КОНТЕЙНЕРНОЙ ветке.
    if (isTypeSetType(targetType, reg.read())) {
        if (const auto* set = reg.read().store().getTypeDataAs<TypeSetTypeData>(reg.read().store().desugaredTypeId(targetType)); set != nullptr) {
            for (const TypeSetBranchData& branch : set->branches) {
                if (reg.read().store().isArrayType(branch.root)) {
                    coerceArrayInitToTarget(node, branch.root);
                    return;
                }
            }
        }
        return;
    }
    if (!reg.read().store().isArrayType(targetType)) {
        return;
    }
    const TypeId targetElem = reg.read().store().arrayElementType(targetType);
    if (targetElem == INVALID_TYPE_ID) {
        return;
    }
    const bool targetIsVector = reg.read().store().isVectorType(targetType);
    const auto& targetDims = reg.read().store().arrayDimensions(targetType);
    const auto fail = [&]() {
        node.arrayType = QualType{};
        m_actx.facts().setExprType(&node, INVALID_TYPE_ID);
    };
    const EllipsisInfo ell = scanArrayEllipsis(node);
    if (ell.form != EllipsisForm::None) {
        if (ell.form == EllipsisForm::Spread || targetIsVector) {
            return; // spread/без известной capacity — диагностику выдаст пост-проход семантики
        }
        if (targetDims.empty() || targetDims.size() > 1) {
            return;
        }
        if (!validateEllipsis(ell, node, m_actx, "array elements")) {
            discardEllipsisElements(node.m_body, true);
            fail();
            return;
        }
        if (!expandArrayEllipsis(node, m_actx, ell, static_cast<std::size_t>(targetDims.front()), targetElem)) {
            fail();
            return;
        }
    } else if (!targetIsVector) {
        if (targetDims.empty() || targetDims.size() > 1) {
            return;
        }
        const std::size_t count = semantic::arrayLiteralExplicitCount(node);
        const std::size_t required = static_cast<std::size_t>(targetDims.front());
        if (count != required) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticArrayInitializer, node.range(), count, required);
            fail();
            return;
        }
    }
    const TypeId targetElemCanon = reg.read().store().desugaredTypeId(getUnqualifiedType(targetElem));
    for (auto& el : node.m_body) {
        if (!el || !el->is<ElementMember>()) {
            continue;
        }
        auto& a = static_cast<ElementMember&>(*el);
        if (!a.m_value) {
            continue;
        }
        if (a.m_value->kind() == ParserToken::Kind::ArrayInit && reg.read().store().isArrayType(getUnqualifiedType(targetElem))) {
            coerceArrayInitToTarget(static_cast<DictLiteralNode&>(*a.m_value), targetElem);
            const TypeId childType = m_actx.facts().exprType(*a.m_value);
            if (childType == INVALID_TYPE_ID) {
                fail();
                return;
            }
            a.resultType = QualType::fromTypeId(childType);
            continue;
        }
        TypeId src = m_actx.facts().exprType(*a.m_value);
        if (src == INVALID_TYPE_ID) {
            src = a.resultType.getTypeId();
        }
        const Group targetGroup = typeGroupOf(getTypeKind(targetElemCanon));
        if (a.m_value->kind() == ParserToken::Kind::IntLiteral && (targetGroup == Group::kIntegers || targetGroup == Group::kUnsigned) &&
            intFitsTarget(requiredText(*a.m_value), getTypeKind(targetElemCanon))) {
            static_cast<Literal&>(*a.m_value).typeState = QualType::fromTypeId(targetElemCanon);
            a.resultType = QualType::fromTypeId(targetElemCanon);
            continue;
        }
        if (semantic::arrayElementValueCompatible(reg.read(), a.m_value.get(), src, targetElemCanon)) {
            a.resultType = QualType::fromTypeId(targetElemCanon);
            continue;
        }
        const std::string dstName = reg.printer().typeNameOf(targetElemCanon);
        const std::string srcName = src == INVALID_TYPE_ID ? std::string("unknown") : reg.printer().typeNameOf(src);
        auto* entry = m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticValue, a.m_value->range(), srcName, dstName, dstName);
        if (entry != nullptr && fixitCanWrapExpression(a.m_value.get()) && !reg.read().store().isStaticViewType(targetElemCanon)) {
            if (const std::optional<std::string> text = fixitTextOf(a.m_value.get()); text.has_value()) {
                m_actx.ctx().diag().fixit(entry, a.m_value->range(), std::format(":{}({})", dstName, *text));
            }
        }
        fail();
        return;
    }
    const TypeId arr = targetIsVector ? reg.interner().getOrCreateVectorType(targetElem) : reg.interner().getOrCreateArrayType(targetElem, targetDims);
    if (arr != INVALID_TYPE_ID) {
        node.arrayType = QualType::fromTypeId(arr);
        m_actx.facts().setExprType(&node, arr);
    }
}

// Материализация литералов-массивов в аргументах вызова к выбранной сигнатуре: после выбора
// перегрузки (в т.ч. по target-directed совместимости) литералы получают тип элемента параметра.
void ContainerTyper::materializeCallArrayLiterals(const CallExpr& call, TypeId funcSig) {
    const TypeReadModel& reg = m_actx.registry();
    const auto* fd = reg.store().getTypeDataAs<FunctionTypeData>(reg.store().desugaredTypeId(funcSig));
    if (fd == nullptr) {
        return;
    }
    const auto targetAt = [&](std::size_t i) -> TypeId {
        return i < fd->paramTypes.size() ? fd->paramTypes[i] : (i == fd->paramTypes.size() ? fd->variadicType : INVALID_TYPE_ID);
    };
    const auto materializeIfArray = [&](const AstNodeBase* value, std::size_t index) {
        if (value == nullptr || value->kind() != ParserToken::Kind::ArrayInit) {
            return;
        }
        const TypeId target = targetAt(index);
        if (target == INVALID_TYPE_ID || !reg.store().isArrayType(getUnqualifiedType(target))) {
            return;
        }
        coerceArrayInitToTarget(*const_cast<DictLiteralNode*>(static_cast<const DictLiteralNode*>(value)), target);
    };
    if (ast::callSiteOf(call).hasBoundArguments()) {
        const std::span<const BoundArgument> boundArguments = ast::callSiteOf(call).boundArguments();
        for (std::size_t i = 0; i < boundArguments.size(); ++i) {
            const BoundArgument& bound = boundArguments[i];
            if (!bound.isDefault()) {
                materializeIfArray(bound.value, i);
            }
        }
        return;
    }
    if (!call.m_args) {
        return;
    }
    for (std::size_t i = 0; i < call.m_args->size(); ++i) {
        const AstNodeBase* value = (*call.m_args)[i].get();
        if (value != nullptr && value->is<ElementMember>()) {
            value = static_cast<const ElementMember*>(value)->m_value.get();
        }
        materializeIfArray(value, i);
    }
}

// ЕДИНСТВЕННЫЙ владелец сведения множества элементов к общему типу ([fact.single-derivation]). Политика `policy`
// задаёт ширину результата: `kDeclared` сохраняет узкую разрядность (`[1,2,3,]` → Int8,
// `[100,300,]` → Int16, `[1.5,2.5,]` → Float64), `kRuntime` берёт ширину хранилища Dict
// (целые → Int64, unsigned → UInt64, float → Double). Строки не смешиваются с числами/прочим;
// несводимое множество → INVALID (нет общего типа). Классификация — по Group (TypeKind), без
// строковых имён типов. Именно эта точка решает «общий тип или нет»; разрешение замкнутого
// множества (variant) добавляется здесь же.
TypeId ContainerTyper::resolveUnionType(const std::vector<TypeId>& types, ScalarWidthPolicy policy, const AstNodeBase* literal) const {
    const TypeReadModel& reg = m_actx.registry();
    if (types.empty()) {
        return INVALID_TYPE_ID;
    }
    // kDeclared: однотипный нечисловой/вложенный набор литерала массива сохраняется как есть
    // (`[true,true]` → Bool, вложенные однотипные Array<Elem>). Для kRuntime вход уже нормализован
    // naturalRuntimeType, поэтому ярлык не применяется (иначе изменил бы «сырые» вызовы).
    if (policy == ScalarWidthPolicy::kDeclared) {
        const TypeId first = reg.store().desugaredTypeId(types[0]);
        bool allSame = true;
        for (const TypeId t : types) {
            if (reg.store().desugaredTypeId(t) != first) {
                allSame = false;
                break;
            }
        }
        if (allSame) {
            return first;
        }
    }
    bool hasInt = false, hasUInt = false, hasFloat = false, hasBool = false;
    bool hasChar = false, mixedChar = false;
    bool hasStr = false, mixedStr = false, hasOther = false;
    TypeId strType = INVALID_TYPE_ID;
    TypeId charType = INVALID_TYPE_ID;
    uint8_t widestWidth = 0;
    TypeId widestNumeric = INVALID_TYPE_ID;
    // Смешение семейств Char/Str<Element> в ЛИТЕРАЛЕ коллекции — ошибка типа (это не T2-вариант
    // разнородных ГРУПП): элементы — разные несовместимые кодировки одного вида значения.
    bool familyMixReported = false;
    const auto reportLiteralFamilyMix = [&](TypeId a, TypeId b) {
        if (literal == nullptr || familyMixReported) {
            return;
        }
        familyMixReported = true;
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCollection, literal->range(), reg.printer().typeNameOf(a),
                                        reg.printer().typeNameOf(b));
    };
    for (const TypeId t : types) {
        const TypeId c = reg.store().desugaredTypeId(t);
        switch (typeGroupOf(c)) {
        case Group::kLogical:
            hasBool = true; // Bool - вырожденное целое
            break;
        case Group::kIntegers:
            hasInt = true;
            if (typeDataOf(c) > widestWidth) {
                widestWidth = typeDataOf(c);
                widestNumeric = c;
            }
            break;
        case Group::kUnsigned:
            hasUInt = true;
            if (typeDataOf(c) > widestWidth) {
                widestWidth = typeDataOf(c);
                widestNumeric = c;
            }
            break;
        case Group::kNumbers:
            hasFloat = true;
            if (typeDataOf(c) > widestWidth) {
                widestWidth = typeDataOf(c);
                widestNumeric = c;
            }
            break;
        case Group::kStrings:
            // Семейство строки — часть идентичности: смешение семейств не даёт общего типа.
            if (!hasStr) {
                hasStr = true;
                strType = c;
            } else if (strType != c) {
                mixedStr = true;
                reportLiteralFamilyMix(strType, c);
            }
            break;
        case Group::kChars:
            // Символ — не число: смешение семейств символов не даёт общего типа.
            if (!hasChar) {
                hasChar = true;
                charType = c;
            } else if (charType != c) {
                mixedChar = true;
                reportLiteralFamilyMix(charType, c);
            }
            break;
        default:
            hasOther = true;
            break;
        }
    }
    const bool hasNumeric = hasInt || hasUInt || hasFloat || hasBool;
    // Нет общего типа у ЗАМКНУТОГО конкретного множества → интернируется набор-значение (variant);
    // открытое множество (есть Auto/Any) → INVALID (вызывающий даёт `Any`).
    const auto closedOrInvalid = [&]() -> TypeId {
        return closedUnionOf(m_actx.registry(), types, UnionReduction::kMaximalTypes).type.value_or(INVALID_TYPE_ID);
    };
    if (policy == ScalarWidthPolicy::kRuntime) {
        if (hasOther) {
            return INVALID_TYPE_ID; // неизвестный элемент → открытый набор
        }
        if (hasStr) {
            // Строки не смешиваются ни с числами, ни с символами, ни с другим семейством строк.
            return (mixedStr || hasNumeric || hasChar) ? closedOrInvalid() : strType;
        }
        if (hasChar) {
            // Символы не числа: в динамическом хранилище они остаются `Any` (INVALID → Any),
            // но замкнутое множество разных семейств/с числами — variant.
            return (mixedChar || hasNumeric) ? closedOrInvalid() : INVALID_TYPE_ID;
        }
        if (hasFloat) {
            return reg.store().desugaredTypeId(reg.getType(type::Double));
        }
        if (hasInt) {
            return reg.store().desugaredTypeId(reg.getType(type::Int64));
        }
        if (hasUInt) {
            return reg.store().desugaredTypeId(reg.getType(type::UInt64));
        }
        if (hasBool) {
            return reg.store().desugaredTypeId(reg.getType(type::Bool));
        }
        return INVALID_TYPE_ID;
    }
    // kDeclared: сохранение узкой разрядности.
    if (hasStr) {
        if (mixedStr || hasNumeric || hasChar) {
            return closedOrInvalid(); // строки не смешиваются с числами/символами/другими семействами
        }
        return hasOther ? INVALID_TYPE_ID : strType;
    }
    if (hasChar) {
        if (mixedChar || hasNumeric) {
            return closedOrInvalid(); // символ — не число; смешение семейств — variant
        }
        return hasOther ? INVALID_TYPE_ID : charType;
    }
    if (hasOther) {
        return INVALID_TYPE_ID;
    }
    if (hasFloat) {
        // Наибольший float (Float64 при наличии); иначе Double.
        return (widestNumeric != INVALID_TYPE_ID && typeGroupOf(widestNumeric) == Group::kNumbers) ? widestNumeric
                                                                                                   : reg.store().desugaredTypeId(reg.getType(type::Double));
    }
    if (hasNumeric) {
        // Наибольшая целая разрядность (Int8/16/32/64, UInt); только Bool → Int8.
        return widestNumeric != INVALID_TYPE_ID ? widestNumeric : reg.store().desugaredTypeId(reg.getType(type::Int8));
    }
    return INVALID_TYPE_ID;
}

// Анализ литерала диапазона `start..stop` / `start..stop..step`. Универсальный тип `:Range`
// (как `:Dict`): тип ВЫРАЖЕНИЯ - `:Range`, элементный тип выводится правилом арифметического
// продвижения и параметризует `trust::Range<Elem>` при кодогенерации. Операнды — числа
// (Int/UInt/Float/Rational/BigInteger) либо порядковые (Any/Auto); Bool изолированно → Bool,
// Bool с числами — несовместимость; строки и прочее — диагностика.
void ContainerTyper::analyzeRangeExpr(RangeExpr& range_node) {
    TypeSystem& reg = m_actx.registry();
    std::vector<TypeId> types;
    types.reserve(range_node.m_body.size());
    for (std::size_t i = 0; i < range_node.m_body.size(); ++i) {
        auto& child = range_node.m_body[i];
        if (!child) {
            continue;
        }
        m_core.analyzeNode(child);
        TypeId t = m_actx.facts().exprType(*child);
        // Явная аннотация типа операнда (`stop:Type`, напр. `0..100:Rational`) имеет приоритет
        // над выведенным типом: грамматика кладёт её в m_type терма-операнда, конвертер - в
        // RangeExpr::operandTypes. Аннотация `:Rational` делает элементный тип Rational.
        if (i < range_node.operandTypes.size() && range_node.operandTypes[i]) {
            if (auto ann = m_actx.types().resolveTypeRef(*range_node.operandTypes[i]); ann) {
                t = *ann;
            }
        }
        types.push_back(t);
    }
    // D2: статически вырожденный диапазон с ДЕФОЛТНЫМ шагом (+1): литеральные start>stop — ошибка
    // по умолчанию (рантайм-случай даёт пустой диапазон без диагностики). Обратный диапазон требует
    // явного отрицательного шага.
    if (!range_node.hasStep() && range_node.start() && range_node.stop() && range_node.start()->kind() == ParserToken::Kind::IntLiteral &&
        range_node.stop()->kind() == ParserToken::Kind::IntLiteral) {
        unsigned long long s = 0, t = 0;
        if (parseDecimalUInt(requiredText(*range_node.start()), s) && parseDecimalUInt(requiredText(*range_node.stop()), t) && s > t) {
            m_actx.ctx().report(range_node.range(), semantic::DiagId::EmptyRange,
                                "range is empty: with the default ascending step start ({}) must be < stop ({}); for a descending range write an explicit step "
                                "(e.g. '{}..{}..-1')",
                                s, t, s, t);
        }
    }
    // Валидация + элементный тип. Числовое расширение — ЕДИНАЯ функция promotion.hpp
    // (`commonArithmeticType(reg, types)`); здесь — только диапазонная категоризация операндов:
    // числовые → набор, Bool изолированно → Bool, Bool с числами → несовместимость, прочее → ошибка.
    bool hasBool = false, bad = false;
    std::vector<TypeId> numeric;
    for (const TypeId t : types) {
        const TypeId ct = reg.read().store().desugaredTypeId(t);
        switch (typeGroupOf(ct)) {
        case Group::kIntegers:
        case Group::kUnsigned:
        case Group::kNumbers:
        case Group::kArbitraryPrecision:
            numeric.push_back(ct);
            break;
        case Group::kLogical:
            hasBool = true;
            break;
        case Group::kAuto:
        case Group::kTemplateParam:
            break; // тип ещё не выведен; элементный тип определяют числовые операнды
        default:
            bad = true; // Any/Complex/символы/строки/прочее — не упорядоченная арифметика
            break;
        }
    }
    if (bad) {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticRangeOperandsMust, range_node.range());
        m_actx.facts().setExprType(&range_node, INVALID_TYPE_ID);
        return;
    }
    const bool boolMixed = hasBool && !numeric.empty();
    if (boolMixed) {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticRange, range_node.range());
        m_actx.facts().setExprType(&range_node, INVALID_TYPE_ID);
        return;
    }
    TypeId elem = INVALID_TYPE_ID;
    if (!numeric.empty()) {
        elem = commonArithmeticType(reg.read(), numeric);
        if (elem == INVALID_TYPE_ID) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticRangeOperands, range_node.range());
            m_actx.facts().setExprType(&range_node, INVALID_TYPE_ID);
            return;
        }
        if (reg.read().groupOf(elem) == Group::kNumbers && typeDataOf(elem) == 16) {
            elem = reg.read().getType(type::Float32); // Range-арифметика не поддерживает float16
        }
    } else if (hasBool) {
        elem = reg.read().store().desugaredTypeId(reg.read().getType(type::Bool));
    } else {
        // Элементный тип не арифметический — ошибка (fail-closed, без тихой универсализации).
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCannotInfer, range_node.range());
        m_actx.facts().setExprType(&range_node, INVALID_TYPE_ID);
        return;
    }
    range_node.elementType = QualType::fromTypeId(elem);
    // Тип выражения - параметризованный структурный Range<Elem> (элементный тип Elem):
    // литерал `1..10` → Range<Int32>, `0..100:Rational` → Range<Rational>.
    const TypeId rangeT = reg.interner().getOrCreateRangeType(elem);
    if (rangeT != INVALID_TYPE_ID) {
        m_actx.facts().setExprType(&range_node, rangeT);
    }
}

// Статическая размерность объекта: для литерала словаря - число элементов; для переменной -
// известный состав символа (`dictElements`). -1 = неизвестна.
int64_t ContainerTyper::dictSizeOf(const AstNodeBase* obj) const {
    if (!obj) {
        return -1;
    }
    if (is_collection_literal_kind(obj->kind())) {
        return static_cast<int64_t>(static_cast<const Sequence&>(*obj).m_body.size());
    }
    if (obj->kind() == ParserToken::Kind::Ident) {
        if (const Symbol* s = m_actx.symbols().resolve(requiredText(*obj))) {
            if (s->dictElements.has_value()) {
                return static_cast<int64_t>(s->dictElements->size());
            }
        }
    }
    return -1;
}

// Тип значения элемента словаря по его узлу (литерал → единый решатель/текст; иначе exprType).
QualType ContainerTyper::dictElementType(const AstNodeBase* valueNode) const {
    if (!valueNode) {
        return QualType{};
    }
    if (is_literal_kind(valueNode->kind())) {
        const auto& lit = static_cast<const Literal&>(*valueNode);
        // Авторитетная типизация + диагностика литерала — в typeExpr (annotatedLiteralType +
        // (этот узел всегда обходится затем); здесь — ТОЛЬКО чистый выбор типа через единый
        // решатель annotatedLiteralType (без репорта, без fallback на «сырой» номинал аннотации:
        // невалидная аннотация → INVALID, а не Bool/Int8 по имени типа).
        if (lit.typeAnnotation) {
            const LiteralAnnotResult r = annotatedLiteralType(lit, m_actx.types().resolveTypeRef(*lit.typeAnnotation), m_actx.registry());
            return (r.type != INVALID_TYPE_ID) ? QualType::fromTypeId(r.type).withInferred() : QualType{};
        }
        // Тип значения литерала - по его тексту (минимальный знаковый Int / Float / ...).
        return QualType::fromTypeId(literalType(lit, m_actx.registry())).withInferred();
    }
    return m_actx.facts().exprState(*valueNode);
}

// Типы элементов словаря-источника ПО ИНДЕКСУ (для вывода типов целей деструктуризации,
// аналогично кортежу): литерал → тип каждого элемента m_body; переменная → dictElements.
// Возвращаются СЫРЫЕ типы (с битом inferred у литералов) - по нему определяется нетипизированный
// словарь. Неизвестный/неприменимый элемент → INVALID_TYPE_ID. Пустой вектор - типы недоступны.
std::vector<QualType> ContainerTyper::dictElementTypes(const AstNodeBase* src) const {
    std::vector<QualType> result;
    if (!src) {
        return result;
    }
    if (is_collection_literal_kind(src->kind())) {
        const auto& dl = static_cast<const Sequence&>(*src);
        for (const auto& el : dl.m_body) {
            std::string name;
            const AstNodeBase* valueNode = nullptr;
            collectionElementNameValue(el.get(), name, valueNode);
            (void)name;
            result.push_back(dictElementType(valueNode));
        }
        return result;
    }
    if (src->kind() == ParserToken::Kind::Ident) {
        if (const Symbol* s = m_actx.symbols().resolve(requiredText(*src))) {
            if (s->dictElements.has_value()) {
                for (const DictSlot& slot : *s->dictElements) {
                    result.push_back(slot.type);
                }
            }
        }
    }
    return result;
}

// «Естественный» runtime-тип элемента словаря (как хранит Dict): integers → Int64,
// unsigned → UInt64, numbers(float) → Double, logical → Bool, строки — своё семейство.
// Нечисловой/неизвестный (в т.ч. символ — не число) → INVALID_TYPE_ID (→ Any). Классификация - по
// битовой структуре TypeKind (getTypeKind/typeGroupOf), а НЕ по строковым именам типов.
TypeId ContainerTyper::naturalRuntimeType(TypeId nominal) const {
    const TypeReadModel& reg = m_actx.registry();
    if (nominal == INVALID_TYPE_ID) {
        return INVALID_TYPE_ID;
    }
    const Group g = reg.groupOf(nominal);
    switch (g) {
    case Group::kIntegers:
        return reg.store().desugaredTypeId(reg.getType(type::Int64));
    case Group::kUnsigned:
        return reg.store().desugaredTypeId(reg.getType(type::UInt64));
    case Group::kNumbers:
        return reg.store().desugaredTypeId(reg.getType(type::Double));
    case Group::kLogical:
        return reg.store().desugaredTypeId(reg.getType(type::Bool));
    case Group::kStrings:
        // Строковое семейство сохраняет свою идентичность (Data — код семейства).
        return reg.store().desugaredTypeId(nominal);
    default:
        // Символы (kChars) не числа: в динамическом хранилище остаются `Any`.
        return INVALID_TYPE_ID;
    }
}

// «Естественный» runtime-тип элемента словаря (как хранит Dict): integers → Int64,

// Тип поля объекта по ключу доступа (имя/статический индекс для MemberAccess, индекс для
// ArrayAccess). INVALID - тип неизвестен (гетерогенный/динамический) → Any.
TypeId ContainerTyper::dictFieldTypeOf(const Binary& access) const {
    const AstNodeBase* obj = access.m_left.get();
    if (!obj) {
        return INVALID_TYPE_ID;
    }
    std::vector<std::pair<std::string, TypeId>> fields;
    if (is_collection_literal_kind(obj->kind())) {
        const auto& dl = static_cast<const Sequence&>(*obj);
        for (const auto& el : dl.m_body) {
            std::string n;
            const AstNodeBase* v = nullptr;
            collectionElementNameValue(el.get(), n, v);
            fields.emplace_back(n, v ? dictElementType(v).getTypeId() : INVALID_TYPE_ID);
        }
    } else if (obj->kind() == ParserToken::Kind::Ident) {
        if (const Symbol* s = m_actx.symbols().resolve(requiredText(*obj))) {
            if (s->dictElements.has_value()) {
                fields.reserve(s->dictElements->size());
                for (const DictSlot& slot : *s->dictElements) {
                    fields.emplace_back(slot.name, slot.type.getTypeId());
                }
            }
        }
    }
    if (fields.empty()) {
        return INVALID_TYPE_ID;
    }
    if (access.kind() == ParserToken::Kind::MemberAccess && access.m_right) {
        if (access.m_right->kind() == ParserToken::Kind::IntLiteral) {
            unsigned long long idx = 0;
            if (parseDecimalUInt(requiredText(*access.m_right), idx) && idx < fields.size()) {
                return fields[idx].second;
            }
        } else {
            const std::string name = std::string(requiredText(*access.m_right));
            for (const auto& [n, t] : fields) {
                if (n == name) {
                    return t;
                }
            }
        }
    } else if (access.kind() == ParserToken::Kind::ArrayAccess && access.m_right && access.m_right->kind() == ParserToken::Kind::IntLiteral) {
        unsigned long long idx = 0;
        if (parseDecimalUInt(requiredText(*access.m_right), idx) && idx < fields.size()) {
            return fields[idx].second;
        }
    }
    return INVALID_TYPE_ID;
}

} // namespace trust
