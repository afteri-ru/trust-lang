#include "semantic/diag.hpp"

#pragma once

// Единая точка применения/проверки ЗАЯВЛЕННОГО вида ссылки (атрибут `@[reftype@]` или маркер) к
// базовому (pointee) типу. Диагностические тексты параметризованы (subjectName/actualLabel/
// RefNameStyle); общий обход квалификаторов объявления/аннотации — semantic/ref/ref_qualifiers.hpp.

#include "types/type_read.hpp"
#include "types/type/ref_modifiers.hpp"
#include "attrs/attr_builtin.hpp"
#include "location/location.hpp"
#include "session/context.hpp"
#include "types/type_system.hpp"
#include "types/typekind.hpp"

#include <string>
#include <string_view>
#include <vector>

namespace trust {

/// Формат отображения ФАКТИЧЕСКОГО вида в сообщении о несовпадении.
enum class RefNameStyle {
    Mnemonic, ///< только мнемоника вида: `unique`, `shared`
    Full,     ///< полное имя типа: `unique<Int32>`, `shared<MyInt>`
};

/// Резолв и валидация политики доступа из аргументов `@[reftype(...)@]` (2-й аргумент).
/// Политика - РЕАЛЬНЫЙ тип реестра (Group::kAccessPolicy): `findType` + `isAccessPolicyTypeFor`.
/// Допустимые политики зависят от вида: shared/weak - AccessMutex/AccessRwMutex/AccessSingleThread;
/// `unique` - монопольное владение, политик НЕ имеет.
/// Возвращает TypeId политики либо INVALID_TYPE_ID (нет аргумента / ошибка диагностирована).
[[nodiscard]] inline TypeId resolveAccessPolicy(Context& ctx, const std::vector<std::string>* args, RefType kind, MapperRange range) {
    if (args == nullptr || args->size() < 2 || args->at(1).empty()) {
        return INVALID_TYPE_ID;
    }
    // `unique` МОНОПОЛЕН: политик доступа НЕ имеет (REFType.md §13) — политика только у shared/weak.
    if (!refModifierApplicable(kind, RefModifierAxis::kAccessPolicy)) {
        ctx.diag().reportError(trust::semantic::ErrorId::SemanticAccess, range, refTypeName(kind));
        return INVALID_TYPE_ID;
    }
    const TypeReadModel reg = ctx.readTypes();
    const auto pid = reg.findType(args->at(1));
    if (!pid.has_value() || !reg.store().isAccessPolicyTypeFor(kind, *pid)) {
        ctx.diag().reportError(trust::semantic::ErrorId::SemanticUnknownAccess, range, args->at(1), refTypeName(kind));
        return INVALID_TYPE_ID;
    }
    return *pid;
}

/// Резолв и валидация ОПЦИОНАЛЬНОГО класса реализации механизма доступа (3-й аргумент
/// `@[reftype("<kind>", <policy>, <impl>)@]`). Реализация - РЕАЛЬНЫЙ тип реестра (напр. нативный
/// класс-примитив): она ПОВЕРХ политики (политика - семантика, impl - механизм), поэтому impl
/// допустим только при явной политике. Применяется только к видам с синхронизацией
/// (shared/weak); для unique локер/политику реализация не заменяет.
/// Возвращает TypeId реализации либо INVALID_TYPE_ID (нет аргумента / ошибка диагностирована).
[[nodiscard]] inline TypeId resolveImpl(Context& ctx, const std::vector<std::string>* args, RefType kind, TypeId policy, MapperRange range) {
    if (args == nullptr || args->size() < 3 || args->at(2).empty()) {
        return INVALID_TYPE_ID;
    }
    if (policy == INVALID_TYPE_ID) {
        ctx.diag().reportError(trust::semantic::ErrorId::SemanticImplementationClassRequires, range, refTypeName(kind));
        return INVALID_TYPE_ID;
    }
    if (!refModifierApplicable(kind, RefModifierAxis::kImpl)) {
        ctx.diag().reportError(trust::semantic::ErrorId::SemanticImplementationClass, range, refTypeName(kind));
        return INVALID_TYPE_ID;
    }
    const TypeReadModel reg = ctx.readTypes();
    const auto iid = reg.findType(args->at(2));
    if (!iid.has_value()) {
        ctx.diag().reportError(trust::semantic::ErrorId::SemanticUnknownImplementation, range, args->at(2));
        return INVALID_TYPE_ID;
    }
    return *iid;
}

/// Применяет заявленный вид ссылки к базовому типу.
///  - базовый тип без вида (`nullopt`) -> оборачивает его заявленным видом;
///  - базовый тип несёт тот же вид     -> без изменений (кроме заданного accessPolicy - пересобирает);
///  - виды разные                      -> Error «reference kind mismatch» + возврат base без изменений.
/// @param subjectName имя переменной для сообщения (пусто - без имени);
/// @param actualLabel как назвать фактический тип в сообщении («type» / «deduced type»);
/// @param style       формат отображения фактического вида.
/// @param accessPolicy  РЕАЛЬНЫЙ тип политики доступа (shared/weak): входит в тип.
/// @param impl          класс реализации механизма доступа (3-й аргумент reftype): входит в тип.
/// @param nestOnRef     аннотация ТИПА над уже-ссылочным базой строит вложенный узел
///                      (`weak<shared<T>>`); для квалификатора объявления false — конфликт видов.
[[nodiscard]] inline QualType applyDeclaredRefKind(TypeSystem& reg, Context& ctx, QualType base, RefType declared, MapperRange range,
                                                   std::string_view subjectName, std::string_view actualLabel, RefNameStyle style,
                                                   TypeId accessPolicy = INVALID_TYPE_ID, TypeId impl = INVALID_TYPE_ID, bool pointeeConst = false,
                                                   bool nestOnRef = false) {
    const std::optional<RefType> actual = typeRefOf(base.getTypeId());
    if (actual.has_value() && nestOnRef && declared != RefType::kMptr && *actual != RefType::kMptr) {
        // Цепочка ссылочных типов (REFType.md §5): внешний вид оборачивает уже-ссылочный base.
        // mptr (`T C::*`) не комбинируется с ref-видами и живёт в MemberPointerTypeData.
        return reg.interner().applyRefType(base, declared, INVALID_TYPE_ID, accessPolicy, impl, pointeeConst);
    }
    if (refKindCompatible(declared, actual)) {
        if (!actual.has_value()) {
            return reg.interner().applyRefType(base, declared, INVALID_TYPE_ID, accessPolicy, impl, pointeeConst);
        }
        // Базовый тип уже несёт вид: при заданной политике/реализации/pointee-const пересобираем узел
        // (fast-path бит политику/impl/pointee-const не хранит) — `shared<T>` + policy -> `shared<T, policy>`,
        // `ptr<T>` + `^` -> `ptr<const T>` (bit 26 identity).
        if (accessPolicy != INVALID_TYPE_ID || impl != INVALID_TYPE_ID || pointeeConst) {
            const QualType pointee = reg.read().store().getPointeeType(base);
            if (pointee.isValid()) {
                return reg.interner().applyRefType(pointee, *actual, INVALID_TYPE_ID, accessPolicy, impl, pointeeConst);
            }
        }
        return base;
    }
    EXPECT(actual.has_value() && "applyDeclaredRefKind: incompatible actual kind must be a reference kind");
    const std::string namePart = subjectName.empty() ? std::string{} : " '" + std::string(subjectName) + "'";
    const std::string actualName = (style == RefNameStyle::Full) ? ctx.readTypes().printer().typeNameOf(base.getTypeId()) : std::string(refTypeName(*actual));
    ctx.diag().reportError(trust::semantic::ErrorId::SemanticReferenceKindMismatch, range, namePart, refTypeName(declared), actualLabel, actualName);
    return base;
}

/// Единая точка матрицы совместимости ортогональных квалификаторов с видом ссылки
/// (types/type/REFType.md §14). Проверяет ПРИМЕНИМОСТЬ квалификатора (аргументы - в профильных хелперах):
///   deleter  -> владеющие виды (unique/shared);
///   lifetime -> невладеющий view (Native-ось: ptr/ref/rref);
///   pin      -> применим к объявлениям (analysis-only; enforcement — в типере).
/// return true, если квалификатор применим (иначе - диагностика и false).
inline bool checkQualifierApplicable(Context& ctx, std::string_view qualifier, std::optional<RefType> kind, MapperRange range) {
    if (qualifier == attr::Deleter) {
        if (!kind.has_value() || !refModifierApplicable(*kind, RefModifierAxis::kDeleter)) {
            ctx.diag().reportError(trust::semantic::ErrorId::SemanticAttributeIsOnlyValid, range, attr::Deleter, refKindLabel(kind));
            return false;
        }
        return true;
    }
    if (qualifier == attr::Lifetime) {
        if (!kind.has_value() || !isViewRefKind(*kind)) {
            ctx.diag().reportError(trust::semantic::ErrorId::SemanticAttributeIsOnly, range, attr::Lifetime, refKindLabel(kind));
            return false;
        }
        return true;
    }
    if (qualifier == attr::Pin) {
        // `pin` (стабильность адреса) — analysis-only контракт: применим к объявлениям
        // переменных/полей/параметров; его enforcement — в типере (запрет записи/move/swap),
        // в identity типа и в манgлинг C++ он НЕ входит.
        return true;
    }
    return true;
}

/// Валидация контракта `@[lifetime(<area>[, <name>])@]` (types/type/REFType.md).
///   area (обязателен): self | param | var | named | program | thread | scope | _
///   name (опционален):  обязателен только для param/var/named, иначе запрещён
/// `_` = «выведи здесь» (элизия позиции) - принимается без диагностики; отсутствие атрибута =
/// вывод по умолчанию. Применимость (только Native-ось) проверяет общая матрица
/// checkQualifierApplicable(attr::Lifetime, ...). Сверка area (`scope|thread|program`) с регионом
/// места выполняется flow-анализом (`semantic/ref/dependent_flow.hpp`).
/// return true, если контракт валиден (иначе - диагностика и false).
inline bool validateLifetimeArgs(Context& ctx, const std::vector<std::string>* args, std::optional<RefType> kind, MapperRange range) {
    if (!checkQualifierApplicable(ctx, attr::Lifetime, kind, range)) {
        return false;
    }
    if (args == nullptr || args->empty()) {
        ctx.diag().reportError(trust::semantic::ErrorId::SemanticAttributeLifetimeRequires, range);
        return false;
    }
    if (args->size() > 2) {
        ctx.diag().reportError(trust::semantic::ErrorId::SemanticAttributeLifetime, range);
        return false;
    }
    static constexpr std::string_view kAreas[] = {"self", "param", "var", "named", "program", "thread", "scope", "_"};
    const std::string& area = args->at(0);
    bool known = false;
    for (std::string_view a : kAreas) {
        if (area == a) {
            known = true;
            break;
        }
    }
    if (!known) {
        ctx.diag().reportError(trust::semantic::ErrorId::SemanticUnknownLifetime, range, area);
        return false;
    }
    const bool needsName = (area == "param" || area == "var" || area == "named");
    const bool hasName = args->size() == 2 && !args->at(1).empty();
    if (needsName && !hasName) {
        ctx.diag().reportError(trust::semantic::ErrorId::SemanticAttributeLifetimeAreaRequires, range, area);
        return false;
    }
    if (!needsName && hasName) {
        ctx.diag().reportError(trust::semantic::ErrorId::SemanticAttributeLifetimeArea, range, area);
        return false;
    }
    return true;
}

} // namespace trust
