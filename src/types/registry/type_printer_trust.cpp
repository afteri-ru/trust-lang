// Зона печати: номинальное Trust-имя (kTrust/kDiagnostic).
#include "types/registry/type_printer.hpp"

#include "types/group.hpp"
#include "types/names/storage_key.hpp"
#include "types/names/type_names.hpp"
#include "types/registry/builtin_registry.hpp"
#include "types/registry/type_printer_detail.hpp"
#include "types/registry/type_store.hpp"
#include "types/type/data_payload.hpp"
#include "types/type/ref_modifiers.hpp"
#include "types/type/ref_type.hpp"
#include "types/typekind.hpp"
#include "utils/strings.hpp"

#include <format>
#include <string>
#include <string_view>
#include <utility>

namespace trust {

namespace {

/// ЕДИНЫЙ синтез имени инстанса шаблона: `Owner<arg0, arg1, …>` из владельца и типовых
/// аргументов. Используется и для строк (`std::basic_string<Elem, Traits, Alloc>`), и для нативных шаблонов
/// (`std::map<…>`): второго механизма построения имени инстанса нет ([fact.owner]/[fact.single-derivation]).
std::expected<std::string, std::string> printTemplateInstanceName(const TypePrinter& reg, TypeId ownerId, const std::vector<TypeId>& args,
                                                                  TypePrintScope scope) {
    auto owner = printTrustName(reg, ownerId, scope);
    if (!owner) {
        return owner;
    }
    std::string result = *owner;
    result += "<";
    bool first = true;
    for (const TypeId arg : args) {
        if (!first) {
            result += ", ";
        }
        first = false;
        auto rendered = printTrustName(reg, arg, scope);
        if (!rendered) {
            return rendered;
        }
        result += *rendered;
    }
    result += ">";
    return result;
}

} // namespace

/// Номинальное имя в терминах Trust (`shared<Int32>`, `unique<Int32, FreeDeleter>`, `Range<Elem>`,
/// `Array<Elem>`): ВИД ссылки показывается, а не только базовый тип. Структурные типы без
/// собственного имени (сигнатуры) дают пустую строку - это их номинальное имя.
std::expected<std::string, std::string> printTrustName(const TypePrinter& reg, TypeId id, TypePrintScope scope) {
    const std::optional<RefType> rt = typeRefOf(id);
    if (rt.has_value()) {
        if (*rt == RefType::kMptr) {
            const auto* mp = reg.store().getTypeDataAs<MemberPointerTypeData>(id);
            if (mp == nullptr) {
                return std::unexpected(std::format("printType: member pointer id {} has no MemberPointerTypeData", id.raw()));
            }
            auto mem = printTrustName(reg, mp->memberType, scope);
            if (!mem) {
                return mem;
            }
            auto cls = printTrustName(reg, mp->classType, scope);
            if (!cls) {
                return cls;
            }
            // Единый формат отображения mptr (не дублировать `MemberType Class::*`).
            return refTypeDisplayName(RefType::kMptr, *mem, {}, *cls);
        }
        auto pointee = printTrustName(reg, reg.store().getPointeeType(id), scope);
        if (!pointee) {
            return pointee;
        }
        // Низкоуровневый const-pointee (`const T*`/`shared<const T>`) — ЧАСТЬ identity типа (bit 26).
        // Без него `ptr<const Char>` и `ptr<Char>` печатались бы одинаково, и диагностика
        // «discards const» выглядела бы как «cannot pass 'ptr<Char>' as 'ptr<Char>'».
        if (hasPointeeConstFlag(getTypeKind(id))) {
            *pointee += " const";
        }
        // Оси-модификаторы (`RefTypeData`) — единый перечень/порядок (`ref_modifiers.hpp`);
        // отображение имени — вид<pointee[, modifier]…>.
        bool hasModifiers = false;
        if (const auto* rd = reg.store().getTypeDataAs<RefTypeData>(id); rd != nullptr) {
            for (std::size_t i = 0; i < kRefModifierAxisCount; ++i) {
                const auto axis = static_cast<RefModifierAxis>(i);
                const TypeId modifier = refModifierOf(*rd, axis);
                if (modifier == INVALID_TYPE_ID) {
                    continue;
                }
                auto printed = printTrustName(reg, modifier, scope);
                if (!printed) {
                    return printed;
                }
                *pointee += ", " + *printed;
                hasModifiers = true;
            }
        }
        if (hasModifiers) {
            return std::string(refTypeName(*rt)) + "<" + *pointee + ">";
        }
        return refTypeDisplayName(*rt, *pointee);
    }
    if (!reg.store().hasDescriptor(id)) {
        return std::unexpected(std::format("printType: no descriptor for type id {}", id.raw()));
    }
    // Низкоуровневый const значения (`const T` как типовой аргумент): identity несёт бит 26;
    // без префикса `const` диагностика `std::span<const T>` выглядела бы как `std::span<T>`.
    if (isLowConstValueType(id)) {
        auto inner = printTrustName(reg, withoutLowConst(id), scope);
        if (!inner) {
            return inner;
        }
        return "const " + *inner;
    }
    // Параметризованные контейнеры: имя строится из TYPEID-владельца (абстрактного
    // native-шаблона в реестре), а не из строковых литералов `Vector`/`Array`/`Range`.
    if (reg.store().isRangeType(id)) {
        return printTemplateInstanceName(reg, reg.store().nativeTemplateOwner(id), reg.store().nativeTemplateArgs(id), scope);
    }
    if (reg.store().isArrayType(id)) {
        const TypeId ownerId = reg.store().nativeTemplateOwner(id);
        if (reg.store().isVectorType(id)) {
            return printTemplateInstanceName(reg, ownerId, {reg.store().arrayElementType(id)}, scope);
        }
        return printTemplateInstanceName(reg, ownerId, reg.store().nativeTemplateArgs(id), scope);
    }
    const std::string_view name = reg.store().nameOf(id);
    if (name.empty()) {
        // Инстанс нативного шаблона (`std::map<std::string, Int32>`): номинального имени у инстанса нет
        // (оно на абстрактном шаблоне-владельце), поэтому имя строится из владельца и типовых аргументов
        // — вместо метки `<unnamed type #…>`. Абстрактный шаблон (пустые args) — ниже, по имени владельца.
        if (reg.store().isNativeTemplateType(id)) {
            const auto& args = reg.store().nativeTemplateArgs(id);
            if (!args.empty()) {
                return printTemplateInstanceName(reg, reg.store().nativeTemplateOwner(id), args, scope);
            }
        }
        // Тип замыкания — НОМИНАЛЬНЫЙ, но безымянный (анонимный class в C++): печатаем явную метку.
        if (const auto* closure = reg.store().getTypeDataAs<ClosureTypeData>(id); closure != nullptr) {
            return std::format("lambda#{}", closure->nominal);
        }
        // Узел-значение аргумента шаблона (`array<Int32, 4>`): номинальное имя — сам литерал.
        if (reg.store().isTemplateValueType(id)) {
            return std::string(reg.store().templateValueLiteral(id));
        }
        // Типовой параметр (`<T,D>`): номинального имени нет, но есть имя параметра (`templateParamName`),
        // которое и несёт идентичность — печатаем его вместо метки `<unnamed type #…>`.
        if (const auto* tp = reg.store().getTypeDataAs<TemplateParamTypeData>(id); tp != nullptr) {
            return tp->name;
        }
        // Структурные типы (кортеж, сигнатура функции) НОМИНАЛЬНОГО имени не имеют: в
        // диагностике такое имя было бы пустой строкой. Печатаем явную метку отсутствия
        // имени (отличается от «нет типа» и от «неизвестный тип id»).
        return std::format("<unnamed type #{}>", id.raw());
    }
    const std::string_view namespacePath = reg.store().namespacePath(id);
    if (scope == TypePrintScope::kQualified && !reg.store().isFilePrivate(id) && !namespacePath.empty()) {
        return utils::qualifyTrustName(namespacePath, name);
    }
    return std::string(name);
}

} // namespace trust
