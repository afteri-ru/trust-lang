#include "transpiler/emit/expr_emit.hpp"
#include "transpiler/transpiler.hpp"
#include "transpiler/emit/emit_common.hpp"
#include "ast/ast_nodes.hpp"
#include "attrs/attr_builtin.hpp"
#include "ast/ident_name.hpp"
#include "ast/kind_dispatch.hpp"
#include "ast/token_type.hpp"
#include "target/target.hpp"
#include "diag/registry.hpp"
#include "diag/base_diags.hpp"
#include "types/type_system.hpp"
#include "types/call.hpp"
#include "target/runtime_symbols.hpp"
#include "types/intrinsics.hpp"
#include "types/group.hpp"
#include "types/type_id.hpp"
#include "types/typekind.hpp"
#include "types/type_data.hpp"
#include "types/names.hpp"
#include "transpiler/emit/diag.hpp"
#include "utils/strings.hpp"
#include <format>
#include <memory>
#include <optional>

namespace trust {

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
void ExprEmitter::visit_MemberAccess(const Binary& n) {
    // Тип, обозначенный левым операндом-именем (enum/variant/native class), материализован
    // семантикой в `IdentName::resolvedTypeId`; кодоген НЕ резолвит имя типа в реестре.
    const auto* leftIdent = (n.m_left && n.m_left->kind() == ParserToken::Kind::Ident) ? n.m_left->as<IdentName>() : nullptr;
    const TypeId typeNameId = (leftIdent != nullptr && leftIdent->isTypeName()) ? leftIdent->resolvedTypeId : INVALID_TYPE_ID;
    // Доступ к enum через имя типа: Color.RED → c_Color::RED; Color.count()/fromName(...) →
    // c_Color::count()/... (тип-уровневые методы; члены и методы - статические члены структуры).
    if (n.m_left && n.m_left->kind() == ParserToken::Kind::Ident) {
        if (typeNameId != INVALID_TYPE_ID) {
            if (isEnumType(typeNameId, m_ectx.m_services.readTypes())) {
                auto enumCpp = m_driver.m_names.emitTypeName(typeNameId);
                if (!enumCpp) {
                    return; // диагностика уже выдана единым принтером типа
                }
                if (n.m_right && n.m_right->kind() == ParserToken::Kind::CallExpr) {
                    const auto& call = static_cast<const CallExpr&>(*n.m_right);
                    std::string mname = call.m_callee ? std::string(requiredText(*call.m_callee)) : std::string();
                    emitTypeQualifiedMember(*enumCpp, std::move(mname), &call);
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
                        m_ectx.append(*varCpp + "::make<" + std::to_string(*idx) + ">(");
                        emitCallArgsWithCasts(call, *varCpp);
                        return;
                    }
                    // Тип-уровневый метод (`Shape.count()`) → `<V>::count()`.
                    emitTypeQualifiedMember(*varCpp, std::move(mname), &call);
                    return;
                }
                // Bare-альтернатива как значение: `Shape.Empty` → `<V>::make<I>()` (без payload).
                {
                    const std::optional<int64_t> idx = (n.m_right && vd) ? vd->alternativeIndexOf(requiredText(*n.m_right)) : std::nullopt;
                    if (idx) {
                        m_driver.m_includes.recordRequiredInclude("@trust/variant.hpp");
                        m_ectx.append(*varCpp + "::make<" + std::to_string(*idx) + ">()");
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
            if (!mname.empty() && !m_ectx.m_services.readTypes().methods().findStaticMethod(typeNameId, mname).empty()) {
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
        if (typeNameId != INVALID_TYPE_ID && m_ectx.m_services.readTypes().store().isNativeClassType(typeNameId)) {
            const CallExpr* call = nullptr;
            std::string mname;
            if (n.m_right && n.m_right->kind() == ParserToken::Kind::CallExpr) {
                call = static_cast<const CallExpr*>(n.m_right.get());
                mname = call->m_callee ? std::string(requiredText(*call->m_callee)) : std::string();
            } else if (n.m_right) {
                mname = std::string(requiredText(*n.m_right));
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
                m_driver.emitExpr(n.m_left.get());
                m_ectx.append(").value)");
                return;
            }
        }
    }

    if (n.m_right && n.m_right->kind() == ParserToken::Kind::CallExpr) {
        const auto& call = static_cast<const CallExpr&>(*n.m_right);
        if (call.m_callee) {
            // Метод на объекте: (объект).<нативный_член>(args). Нативность/константность метода -
            // из полного ключа (findMethodInfo: '%' нативный, '^' константный); нативное имя - из
            // ключа (срез '%'/'^'). const-вызов `obj.method^()` - attr::ReadOnly на ВЫЗОВЕ
            // (convertAttrsToNode/CallExpr) → const_cast<const T&>(obj) (гарантированно const-перегрузка).
            // const_cast-тип T - из TypeId объекта (n.lhsType.getTypeId(), сохранён семантикой; кодген не может
            // восстановить его для локальной переменной - скоуп-стек сброшен).
            // Became-const (flow-факт DA) здесь не участвует: const_cast выбирает const-перегрузку
            // явного `obj.method^()`, а не эмулирует константность переменной.
            TypeId objType =
                (n.lhsType.getTypeId() != INVALID_TYPE_ID) ? m_ectx.m_services.readTypes().store().desugaredTypeId(n.lhsType.getTypeId()) : INVALID_TYPE_ID;
            // Нативное имя: делегат реализации builtin ищется по КАНОНИЧЕСКОМУ ключу метода
            // (`mi->key.name`): алиасы пользовательских типов наследуют реализацию цели; второе имя
            // builtin (`length`) — отдельная запись с собственной привязкой `.src`.
            std::string mname(requiredText(*call.m_callee));
            std::string native;
            if (objType != INVALID_TYPE_ID) {
                const auto mi = m_ectx.m_services.readTypes().methods().findMethodInfo(objType, mname);
                // Делегат реализации builtin: сам тип, иначе — абстрактный builtin структурного
                // контейнера (`Array<T>`→`:Array` и т.п.). Целевые привязки живут в `target` (R37).
                const std::string* del = nullptr;
                if (mi) {
                    const MethodDelegates& delegates = m_ectx.m_services.target().methodDelegates();
                    del = delegates.findByOwner(objType, mi->key.name);
                    if (del == nullptr) {
                        const TypeId abstractId = m_ectx.m_services.readTypes().builtins().abstractBuiltinOf(objType);
                        if (abstractId != INVALID_TYPE_ID) {
                            del = delegates.findByOwner(abstractId, mi->key.name);
                        }
                    }
                }
                if (del != nullptr) {
                    native = *del;
                } else if (mi) {
                    native = mi->key.name; // структурный ключ → C++-имя члена (size/front/...)
                }
            }
            if (native.empty()) {
                native = mname;
            }
            // Пользовательский Record-тип (Struct/Class): метод эмитится как обычный член struct
            // с единым C++-кодеком имени (как при эмиссии метода в emitRecordDecl). Системные
            // имена операторов (`_eq_`, `_getitem_`, ...) эмитятся как `operator<sym>` и
            // НИКОГДА не манглируются (C++-идентификаторы с `__` зарезервированы).
            if (op::isOperatorFunctionName(native)) {
                native = m_ectx.cppName(native, CppEntityKind::kOperator);
            } else if (objType != INVALID_TYPE_ID && m_ectx.m_services.readTypes().store().isRecordType(objType) && !native.empty()) {
                native = utils::nameToCpp(native);
            }
            // const-вызов `obj.method^()` - attr::ReadOnly на вызове.
            const bool constCall = call.as_attr() && call.as_attr()->has_attr(m_ectx.m_services.attrs(), attr::ReadOnly);
            if (constCall) {
                m_ectx.append("const_cast<const ");
                if (auto ct = m_driver.m_names.resolveCppTypeId(objType)) {
                    m_ectx.append(ct->first);
                } else {
                    m_ectx.append(m_driver.m_names.anyTypeName());
                }
                m_ectx.append("&>(");
                m_driver.emitExpr(n.m_left.get());
                m_ectx.append(")");
            } else {
                m_ectx.append("(");
                m_driver.emitExpr(n.m_left.get());
                m_ectx.append(")");
            }
            m_ectx.append(".");
            m_ectx.append(native);
            m_ectx.append("(");
            std::string defaultScope;
            if (objType != INVALID_TYPE_ID) {
                if (auto cpp = m_driver.m_names.emitTypeName(objType)) {
                    defaultScope = std::move(*cpp);
                }
            }
            emitCallArgsWithCasts(call, defaultScope);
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
        if (objType != INVALID_TYPE_ID && m_ectx.m_services.readTypes().store().isNativeClassType(objType)) {
            std::string fname(requiredText(*n.m_right));
            m_ectx.append("(");
            m_driver.emitExpr(n.m_left.get());
            m_ectx.append(").");
            m_ectx.append(fname);
            return;
        }
        // Поле record-типа ЛИБО требование структурной границы-образца (`<T ~~ ( n: Int32, )>`):
        // прямой доступ `(obj).field` (для границы поле предоставляет тип-аргумент).
        const bool fieldView = objType != INVALID_TYPE_ID && (m_ectx.m_services.readTypes().store().isRecordType(objType) ||
                                                              m_ectx.m_services.readTypes().store().getTypeDataAs<RequirementTypeData>(objType) != nullptr);
        if (fieldView) {
            std::string fname = cppName(requiredText(*n.m_right), CppEntityKind::kField);
            m_ectx.append("(");
            m_driver.emitExpr(n.m_left.get());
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
        m_ectx.m_services.report(n.range(), trust::transpiler::DiagId::Codegen, "unable to generate C++ type for '?.' field access");
        return;
    }
    m_driver.m_includes.recordRequiredInclude("#include <optional>");
    const std::string fname = cppName(requiredText(*n.m_right), CppEntityKind::kField);
    emitSingleEval(n.m_left.get(), "__sf", *optCpp,
                   [&] { m_ectx.append("if (!__sf.has_value()) return " + *optCpp + "(); return " + *optCpp + "((*__sf)." + fname + ");"); });
}

} // namespace trust
