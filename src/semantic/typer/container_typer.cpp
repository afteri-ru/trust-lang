// Типизация контейнерных литералов и выражений: Dict/Array/Tensor/Range (фасад - `ExprTyper`).
#include "types/type_read.hpp"
#include "semantic/typer/overload_call.hpp"
#include "semantic/typer/template_param.hpp"
#include "semantic/core/ast_view.hpp"
#include "semantic/typer/literal_annotation.hpp"
#include "semantic/typer/container_typer.hpp"
#include "semantic/typer/tensor_source_check.hpp"
#include "semantic/core/name_resolution.hpp"
#include "semantic/typer/ellipsis.hpp"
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
#include "diag/diag.hpp"
#include "diag/options.hpp"
#include "semantic/diag.hpp"
#include "types/call.hpp"
#include "types/group.hpp"
#include "types/tensor_source.hpp"
#include "types/type_system.hpp"
#include "types/type_id.hpp"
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
        if (!el || el->kind() != ParserToken::Kind::ArgNode) {
            continue;
        }
        const auto& a = static_cast<const ArgNode&>(*el);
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

// Анализ литерала словаря. Контракт: все элементы m_body - ArgNode (имя в text(), значение в
// m_value), строятся из канонических пар грамматики `args` (term_to_ast::visit_DICT).
// Значение анализируем полностью (резолв/типизация); имя-метку НЕ резолвим как переменную и
// НЕ регистрируем в таблице символов. Тип значения сохраняем на элементе (ArgNode::resultType
// из exprType) - единый источник для кодогенерации Any (не только Literal::typeState).
void ContainerTyper::analyzeDictLiteral(Sequence& dict_node) {
    // Enum/Variant-объявление (ПОСТФИКС `(...):Enum`/`(...):Variant`): это правая часть `::=`,
    // обрабатывается analyzeTypeDecl (analyzeEnumDecl/analyzeVariantDecl); как обычный словарь НЕ
    // анализируется (иначе голые члены `B` резолвились бы как переменные). Форму различает единый
    // предикат `enumVariantDeclKindOf` (R2): префикс `:Enum(...)` — type-call, не объявление.
    if (enumVariantDeclKindOf(static_cast<const DictLiteralNode&>(dict_node)) != EnumVariantDeclKind::None) {
        return;
    }
    // Уникальность ИМЁН элементов словаря (ключей таблицы, в т.ч. `@[comptime]`): повтор имени делает
    // доступ `d.name` неоднозначным. Позиционные элементы (`(1, 2,)`) имени не имеют — не проверяются.
    {
        std::vector<std::string_view> seenNames;
        for (const auto& el : dict_node.m_body) {
            if (!el || el->kind() != ParserToken::Kind::ArgNode) {
                continue;
            }
            const std::string_view elementName = static_cast<const ArgNode&>(*el).text();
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
    for (auto& el : dict_node.m_body) {
        if (!el || el->kind() != ParserToken::Kind::ArgNode) {
            continue;
        }
        auto& a = static_cast<ArgNode&>(*el);
        // Аннотация элемента (`true` → `1:Bool`) принадлежит ArgNode, а не значению: резолвим
        // её здесь, чтобы факт был материализован для кодогена (иначе тип узла не разрешён).
        if (a.m_type) {
            (void)m_actx.types().resolveTypeRef(*a.m_type);
        }
        if (!a.m_value) {
            continue;
        }
        m_core.analyzeNode(a.m_value);
        a.resultType = m_actx.facts().exprState(*a.m_value);
    }
    // Тип литерала определяется по АННОТАЦИИ m_type через реестр типов (никаких строк/enum):
    //   - если аннотация резолвится в тип Tuple → kind узла меняется на Tuple, а тип выражения -
    //     на интернированный структурный кортеж (TupleTypeData; источник `t.name`/`t.0`);
    //   - иначе (аннотация-каст/конструктор или её нет) - тип литерала = резолвленной аннотации
    //     (скаляр/класс) или универсального словаря Dict.
    auto& dl = static_cast<DictLiteralNode&>(dict_node);
    TypeSystem& reg = m_actx.registry();
    // Явные типовые аргументы вызова функции: `:f<:Int32>(args)` парсится как префиксный
    // DictLiteralNode с `m_type = IdentType(f<...>)` (tmpl_ctor). Если `f` — ФУНКЦИЯ (не тип), это
    // вызов с явными типовыми аргументами: они подставляются в сигнатуру вместо вывода.
    if (dl.prefix && dl.m_type && dl.m_type->kind() == ParserToken::Kind::TypeName) {
        const auto* typeIdent = dl.m_type->as<IdentType>();
        const std::string fname{requiredText(*dl.m_type)};
        if (typeIdent != nullptr && typeIdent->isTemplate() && !fname.empty() &&
            m_actx.types().lookupTypeName(fname).value_or(INVALID_TYPE_ID) == INVALID_TYPE_ID) {
            const Symbol* sym = m_actx.symbols().resolve(fname);
            if (sym != nullptr && !sym->overloads.empty()) {
                const FuncDecl* fdecl = (sym->decl != nullptr && sym->decl->is<FuncDecl>()) ? sym->decl->as<FuncDecl>() : nullptr;
                const std::vector<AstNodePtr>* binders = (fdecl != nullptr && fdecl->m_templateParams.has_value()) ? &*fdecl->m_templateParams : nullptr;
                // Явные типовые аргументы — по порядку; позиция value-параметра типового аргумента
                // не даёт (его значение в типовую привязку не входит).
                std::vector<TypeId> typeArgs;
                bool argsOk = true;
                std::size_t argPos = 0;
                for (const TemplateArg& ta : *typeIdent->templateArgs()) {
                    const bool valueArg = binders != nullptr && argPos < binders->size() && (*binders)[argPos] && (*binders)[argPos]->is<ArgNode>() &&
                                          (*binders)[argPos]->as<ArgNode>()->isValueTemplateParam;
                    ++argPos;
                    if (valueArg || !ta.node) {
                        continue;
                    }
                    const TypeId at = m_actx.types().resolveTypeRef(*ta.node).value_or(INVALID_TYPE_ID);
                    if (at == INVALID_TYPE_ID) {
                        argsOk = false;
                        break;
                    }
                    typeArgs.push_back(getUnqualifiedType(at));
                }
                std::vector<TypeId> argTypes;
                for (const auto& el : dl.m_body) {
                    if (el && el->kind() == ParserToken::Kind::ArgNode) {
                        const auto& an = static_cast<const ArgNode&>(*el);
                        argTypes.push_back(an.m_value ? m_actx.facts().exprType(*an.m_value) : INVALID_TYPE_ID);
                    }
                }
                // Привязки «типовой параметр -> типовой аргумент» — ПО БИНДЕРАМ в порядке объявления;
                // TypeId параметра берётся тем же единым путём, что и в сигнатуре
                // (semantic::templateParamTypeId), иначе ключи привязок разошлись бы (R1/R2).
                TemplateBindings bindings;
                bool bindOk = true;
                std::size_t typeArgIdx = 0;
                if (binders != nullptr) {
                    for (const auto& bnode : *binders) {
                        if (!bnode || !bnode->is<ArgNode>() || bnode->as<ArgNode>()->isValueTemplateParam) {
                            continue;
                        }
                        if (typeArgIdx >= typeArgs.size()) {
                            bindOk = false;
                            break;
                        }
                        const TypeId pid = semantic::templateParamTypeId(m_actx.types(), m_actx.registry(), *bnode->as<ArgNode>(), INVALID_TYPE_ID, 0, 0);
                        bindings.push_back(TemplateBinding{pid, false, {typeArgs[typeArgIdx++]}});
                    }
                }
                std::vector<TypeId> concrete;
                if (bindOk) {
                    for (const TypeId sig : overloadSignatures(*sym)) {
                        concrete.push_back(trust::substituteTemplateParams(TypeWriteContext{reg.read(), reg.interner()}, bindings, sig));
                    }
                }
                if (argsOk && !concrete.empty()) {
                    const OverloadResolution r = resolveCallOverload(m_actx, concrete, argTypes, dl.range(), std::format("function '{}'", fname));
                    const auto* fd = r.chosen != INVALID_TYPE_ID ? reg.read().store().getTypeDataAs<FunctionTypeData>(r.chosen) : nullptr;
                    if (fd != nullptr && sym->decl != nullptr && sym->decl->is<FuncDecl>()) {
                        dl.m_explicitCalleeDecl = sym->decl->as<FuncDecl>();
                        m_actx.facts().setExprType(&dl, fd->returnType);
                        return;
                    }
                    m_actx.facts().setExprType(&dl, INVALID_TYPE_ID);
                    return;
                }
            }
        }
    }
    // Тип операнда одиночной конструкции/каста (`:T(x)`): нужен кодогенерации, чтобы отличить
    // явную конверсию Any (any_to) от проверяемого numeric-каста (checked_cast).
    dl.castSourceType = QualType{};
    if (dl.m_body.size() == 1 && dl.m_body.front() && dl.m_body.front()->kind() == ParserToken::Kind::ArgNode) {
        const auto& only = static_cast<const ArgNode&>(*dl.m_body.front());
        if (only.m_value) {
            dl.castSourceType = only.resultType;
        }
    }
    TypeId target = INVALID_TYPE_ID;
    if (dl.m_type) {
        target = m_actx.types().resolveTypeRef(*dl.m_type).value_or(INVALID_TYPE_ID);
    }
    // Устаревший конструктор (`@[deprecated]` на ctor-члене `.src`): предупреждение на построении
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
    // Именованные аргументы конструктора record/native-типа пока не привязываются к полям:
    // молчаливый порядок исходника изменил бы инициализацию. Явная диагностика вместо
    // неверной генерации; позиционная форма остаётся доступной.
    if (target != INVALID_TYPE_ID &&
        (reg.read().store().isRecordType(target) || reg.read().store().isNativeClassType(target) || reg.read().store().isNativeTemplateType(target))) {
        for (const auto& el : dl.m_body) {
            if (el && el->kind() == ParserToken::Kind::ArgNode && !static_cast<const ArgNode&>(*el).text().empty()) {
                m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticNamedConstructor, el->range(), reg.read().printer().typeNameOf(target));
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
            if (dl.m_body.size() == 1 && dl.m_body.front() && dl.m_body.front()->kind() == ParserToken::Kind::ArgNode) {
                const auto& only = static_cast<const ArgNode&>(*dl.m_body.front());
                const TensorSourceKind srcKind = only.m_value ? tensorSourceKindOf(reg, only.resultType.getTypeId()) : TensorSourceKind::Other;
                if (srcKind != TensorSourceKind::Other) {
                    TypeId convElem = INVALID_TYPE_ID;
                    if (dl.arrayElementAnnotation) {
                        convElem = m_actx.types().resolveTypeRef(*dl.arrayElementAnnotation).value_or(INVALID_TYPE_ID);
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
                elem = m_actx.types().resolveTypeRef(*dl.arrayElementAnnotation).value_or(INVALID_TYPE_ID);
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
                if (el && el->kind() == ParserToken::Kind::ArgNode) {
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
            if (!el || el->kind() != ParserToken::Kind::ArgNode) {
                continue;
            }
            const auto& a = static_cast<const ArgNode&>(*el);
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
    // Вид задаёт trust-тип-цель, НЕ константность (R1): константность — только QualType-квалификатор.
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
            if (auto ann = m_actx.types().resolveTypeRef(*dl.arrayElementAnnotation); ann) {
                elemType = *ann;
            }
        }
        if (elemType == INVALID_TYPE_ID) {
            std::vector<TypeId> raw;
            for (const auto& el : dl.m_body) {
                if (!el || el->kind() != ParserToken::Kind::ArgNode) {
                    continue;
                }
                const auto& a = static_cast<const ArgNode&>(*el);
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
        const TypeId src = treg.store().desugaredTypeId(dl.castSourceType.getTypeId());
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
    if (dl.prefix && target != INVALID_TYPE_ID && dl.m_body.size() == 1 && dl.m_body.front() && dl.m_body.front()->kind() == ParserToken::Kind::ArgNode) {
        const auto& only = static_cast<const ArgNode&>(*dl.m_body.front());
        if (only.m_value && is_string_literal_kind(only.m_value->kind())) {
            const TypeReadModel& treg = reg.read();
            const TypeId dst = treg.store().desugaredTypeId(target);
            if (treg.groupOf(dst) == Group::kChars && typeRefOf(getTypeKind(dst)) == RefType::kValue) {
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
// Элементы - ArgNode (имя пустое, значение в m_value, явный тип в m_type). Тип элемента: явная
// аннотация `]:Type` (приоритет), затем явная аннотация элемента (`2:Int8`), затем общий тип
// (если все элементы одного канонического типа - напр. вложенные Array<Elem> для многомерных),
// затем join'элементных типов. Результат - интернированный структурный массив `Array<Elem>`
// (инстанс `:Array`); тип сохраняется на узле (DictLiteralNode::arrayType) и в кеше выражений.
// Вложенные массивы-литералы строят многомерный `Array<Array<...>>` (анализ работает;
// «не реализовано» - только на кодогенерации тензора).
void ContainerTyper::analyzeArrayInit(DictLiteralNode& node) {
    {
        TypeSystem& reg0 = m_actx.registry();
        if (node.m_type) {
            const auto ann = m_actx.types().resolveTypeRef(*node.m_type);
            if (ann.has_value() && reg0.store().isTensorLike(*ann)) {
                analyzeTensorInit(node, *ann);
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
        if (!el || el->kind() != ParserToken::Kind::ArgNode) {
            continue;
        }
        auto& a = static_cast<ArgNode&>(*el);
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
            if (auto ann = m_actx.types().resolveTypeRef(*a.m_type); ann) {
                et = *ann;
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
    if (node.m_type) {
        if (auto ann = m_actx.types().resolveTypeRef(*node.m_type); ann) {
            elemType = *ann;
        }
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
    if (node.m_body.size() == 1 && node.m_body.front() && node.m_body.front()->kind() == ParserToken::Kind::ArgNode) {
        auto& onlyNode = static_cast<ArgNode&>(*node.m_body.front());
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
        if (!el || el->kind() != ParserToken::Kind::ArgNode) {
            continue;
        }
        auto& a = static_cast<ArgNode&>(*el);
        if (a.m_value) {
            m_core.analyzeNode(a.m_value);
            a.resultType = m_actx.facts().exprState(*a.m_value);
        }
        if (a.m_type) {
            if (auto ann = m_actx.types().resolveTypeRef(*a.m_type); ann.has_value()) {
                a.resultType = QualType::fromTypeId(*ann);
            }
        }
    }

    // Элементный тип: цель → хвостовая аннотация `:Tensor(...):Elem` → join листьев.
    TypeId elem = reg.read().store().tensorElementType(target);
    if (elem == reg.read().getType(type_generic::Auto)) {
        elem = INVALID_TYPE_ID; // dtype выводится из инициализатора
    }
    if (elem == INVALID_TYPE_ID && node.arrayElementAnnotation) {
        elem = m_actx.types().resolveTypeRef(*node.arrayElementAnnotation).value_or(INVALID_TYPE_ID);
    }
    // Литерал `[...]:Elem` в тензорной цели: `Elem` лежит в m_type (не arrayElementAnnotation),
    // если это не тензорная аннотация.
    if (elem == INVALID_TYPE_ID && node.m_type) {
        const auto ann = m_actx.types().resolveTypeRef(*node.m_type);
        if (ann.has_value() && !reg.store().isTensorLike(*ann)) {
            elem = *ann;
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

// Литерал без явной аннотации выводит узкую разрядность элемента (int8) - присвоение в
// `vector<Int32>` дало бы `std::vector<int8_t>{...}` и несобираемый C++. Переинтернируем литерал
// с типом элемента цели (только расширение/равенство - сужение оставляет checkAssignmentNarrowing).
void ContainerTyper::coerceArrayInitToTarget(DictLiteralNode& node, TypeId targetType) {
    TypeSystem& reg = m_actx.registry();
    if (reg.store().isTensorLike(targetType)) {
        analyzeTensorInit(node, targetType);
        return;
    }
    // Цель — набор-значение (variant): контейнерный литерал относится к КОНТЕЙНЕРНОЙ ветке.
    // Коэрцируем литерал к типу этой ветки (иначе элементы остались бы узкой разрядности —
    // `std::vector<int8_t>` вместо `std::vector<int32_t>` — и C++ не собрался бы).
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
    // Пустой литерал (`[,]` / `[,]:Type`): элементов нет — элементный тип берётся ИЗ ЦЕЛИ
    // (выводить его не из чего, числового сужения/расширения нет). Иначе элемент остался бы Any
    // (`std::vector<trust::Any>`) и присваивание в `Vector<:Int32>` дало бы несобираемый C++.
    bool noElements = true;
    for (const auto& el : node.m_body) {
        if (el && el->kind() == ParserToken::Kind::ArgNode) {
            noElements = false;
            break;
        }
    }
    if (noElements) {
        TypeId emptyArr = INVALID_TYPE_ID;
        if (reg.read().store().isVectorType(targetType)) {
            emptyArr = reg.interner().getOrCreateVectorType(targetElem);
        } else {
            std::vector<uint64_t> dims = reg.read().store().arrayDimensions(targetType);
            if (dims.empty()) {
                dims.push_back(0);
            }
            emptyArr = reg.interner().getOrCreateArrayType(targetElem, dims);
        }
        if (emptyArr != INVALID_TYPE_ID) {
            node.arrayType = QualType::fromTypeId(emptyArr);
            m_actx.facts().setExprType(&node, emptyArr);
        }
        return;
    }
    // Многоточие (`... expr ...` / `...`): число позиций задаёт тип-цель (dims) - здесь оно известно,
    // поэтому именно здесь список МАТЕРИАЛИЗУЕТСЯ (разворот в конкретные элементы; кодоген
    // многоточия не видит).
    const EllipsisInfo ell = scanArrayEllipsis(node);
    std::vector<uint64_t> dims;
    if (ell.form != EllipsisForm::None) {
        const auto& targetDims = reg.read().store().arrayDimensions(targetType);
        if (targetDims.empty()) {
            return; // размер неизвестен (диагностику выдаст пост-проход семантики)
        }
        if (!validateEllipsis(ell, node, m_actx, "array elements")) {
            discardEllipsisElements(node.m_body, true);
            return;
        }
        if (!expandArrayEllipsis(node, m_actx, ell, targetDims.front(), targetElem)) {
            return; // диагностика выдана (многоточие уже нейтрализовано)
        }
        dims = targetDims;
    } else {
        dims = {static_cast<uint64_t>(node.m_body.size())};
    }
    const TypeId srcElem = (node.arrayType.getTypeId() != INVALID_TYPE_ID) ? reg.read().store().arrayElementType(node.arrayType.getTypeId()) : INVALID_TYPE_ID;
    // Коэрция только при расширении/равенстве элемента; сужение - на совести checkAssignmentNarrowing.
    if (srcElem != INVALID_TYPE_ID && reg.read().store().desugaredTypeId(srcElem) != reg.read().store().desugaredTypeId(targetElem)) {
        const Group sg = typeGroupOf(srcElem);
        const Group dg = typeGroupOf(targetElem);
        const bool sNum = (sg == Group::kIntegers || sg == Group::kUnsigned);
        const bool dNum = (dg == Group::kIntegers || dg == Group::kUnsigned);
        if (!sNum || !dNum || sg != dg || typeDataOf(srcElem) > typeDataOf(targetElem)) {
            return; // не-числовое или сужение - не коэрцируем
        }
    }
    // Вид результата = вид ЦЕЛИ (R1): литерал коэрцируется в Vector или фиксированный Array
    // ровно тем C++-классом, что записан в targetType. Для Array размер берётся из цели (N),
    // а не из числа элементов источника.
    TypeId arr = INVALID_TYPE_ID;
    if (reg.read().store().isVectorType(targetType)) {
        arr = reg.interner().getOrCreateVectorType(targetElem);
    } else {
        const auto& targetDims = reg.read().store().arrayDimensions(targetType);
        arr = reg.interner().getOrCreateArrayType(targetElem, targetDims.empty() ? dims : targetDims);
    }
    if (arr != INVALID_TYPE_ID) {
        node.arrayType = QualType::fromTypeId(arr);
        m_actx.facts().setExprType(&node, arr);
    }
}

// ЕДИНСТВЕННЫЙ владелец сведения множества элементов к общему типу (R2). Политика `policy`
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
