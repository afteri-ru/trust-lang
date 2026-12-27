// Единый источник C++-имени ВИДА ССЫЛКИ (RefType) - см. include/types/type/ref_type.hpp.
#include "types/type/ref_type.hpp"

#include "types/typekind.hpp"
#include "utils/error.hpp"

namespace trust {

std::string refTypeDisplayName(RefType kind, std::string_view pointeeName, std::string_view deleterName, std::string_view classPart) {
    if (kind == RefType::kMptr) {
        // Указатель на член: без класса имя невыразимо (`MemberType Class::*`). Владелец класса -
        // MemberPointerTypeData; вызывающая сторона обязана передать его часть имени.
        EXPECT(!classPart.empty() && "refTypeDisplayName: mptr requires the class type name");
        return std::string(pointeeName) + " " + std::string(classPart) + "::*";
    }
    std::string args(pointeeName);
    if (kind == RefType::kUnique && !deleterName.empty()) {
        args += ", " + std::string(deleterName);
    }
    return std::string(refTypeName(kind)) + "<" + args + ">";
}

std::string refTypeCppName(RefType kind, std::string_view pointeeCpp, std::string_view templateCpp, std::string_view deleterCpp) {
    const std::string base(pointeeCpp);
    switch (kind) {
    case RefType::kPtr:
        return base + "*";
    case RefType::kRef:
        // native reference (`T&`).
        return base + "&";
    case RefType::kRref:
        return base + "&&";
    case RefType::kShared:
    case RefType::kWeak:
        // Слабая ссылка — тот же шаблон-обёртка из целевых фактов; guarded-вариант
        // (`Weak<AccessShared<T,Policy>>`) композируется в CppTypeRenderer до вызова этой функции.
        EXPECT(!templateCpp.empty() && "refTypeCppName: shared/weak template name is missing (target ref facts not seeded)");
        return std::string(templateCpp) + "<" + base + ">";
    case RefType::kUnique:
        // Эксклюзивное владение; D (`@[deleter(D)@]`) - ЧАСТЬ типа: unique_ptr<T[, D]>.
        EXPECT(!templateCpp.empty() && "refTypeCppName: unique template name is missing (target ref facts not seeded)");
        if (!deleterCpp.empty()) {
            return std::string(templateCpp) + "<" + base + ", " + std::string(deleterCpp) + ">";
        }
        return std::string(templateCpp) + "<" + base + ">";
    case RefType::kMptr:
        break; // указатель на член не комбинируется с ref-видами
    }
    return base;
}

} // namespace trust
