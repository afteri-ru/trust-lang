// C++-рендеринг имени типа (перенесён из types/registry, [target.facts-owner]). См. заголовок.
#include "transpiler/type/cpp_type_renderer.hpp"
#include "transpiler/type/type_cpp_facts_view.hpp"
#include "target/cpp_name_codec.hpp"

#include "types/names.hpp"
#include "types/type/ref_modifiers.hpp"
#include "types/types.hpp"
#include "utils/strings.hpp"

#include <format>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>

namespace trust {

namespace {

/// Безопасная метка типа для текста ошибки: рендерер НЕ должен зависеть от другого принтера
/// (`typeNameOf` может сам отказать), поэтому имя берётся из дескриптора напрямую.
std::string cppTypeLabel(const TypeReadModel& types, TypeId id) {
    const std::string_view name = types.store().nameOf(id);
    return !name.empty() ? std::string(name) : std::format("type#{}", id.raw());
}

/// C++-имя номинального пользовательского типа: namespace-путь из ключа регистрации + display-имя.
/// Модуль в имя НЕ входит (изоляция — через области имён программиста); имя всегда qualified.
/// Файл-приватный (`__::`) тип получает модуль-уникальный суффикс (`internalTypeSuffix`) — та же
/// формула, что у объявления (`type_decl_emit`); без него одноимённые приватные типы двух модулей
/// столкнулись бы при их агрегации в один TU.
std::string nominalCppName(const TypeReadModel& types, const TypeCppFactsView& facts, TypeId id, std::optional<std::string_view> leafName = std::nullopt) {
    const std::string_view namespacePath = types.store().namespacePath(id);
    const std::string_view name = types.store().nameOf(id);
    std::string base;
    if (namespacePath.empty()) {
        base = leafName.has_value() ? std::string(*leafName) : utils::cppIdent(name);
    } else {
        // Единые точки домена имён: сборка qualified trust-имени + C++-маппинг сегментов. Каждый
        // сегмент namespace-пути, являющийся файл-приватным (`__::`) ТИПОМ того же модуля, получает
        // модуль-уникальный суффикс — та же формула, что у объявления (`struct A__<enc>`): иначе
        // ссылка `A::Type` разошлась бы с объявлением `struct A__<enc> { struct Type … };`.
        const ModuleIndex leafModule = types.store().moduleOf(types.store().desugaredTypeId(id));
        const std::vector<TypeScopeRole>& roles = types.store().scopeRoles(id);
        std::string prefix;
        std::size_t pos = 0;
        std::size_t index = 0;
        while (pos <= namespacePath.size()) {
            const std::size_t sep = namespacePath.find("::", pos);
            const std::string_view segment = (sep == std::string_view::npos) ? namespacePath.substr(pos) : namespacePath.substr(pos, sep - pos);
            if (!segment.empty()) {
                if (!base.empty()) {
                    base += "::";
                }
                const TypeScopeRole role = index < roles.size() ? roles[index] : TypeScopeRole::kNamespace;
                const bool typeScope = role == TypeScopeRole::kTypeScope;
                // Extension-namespace (namespace повторяет имя типа в той же области) кодируется
                // целевым кодеком (`Class$`); class-scope (вложенный тип) — без манглинга.
                const bool extension = !typeScope && types.hasCppTypeInScope(prefix, segment);
                base += cppScopeSegment(CppScopeSegment{segment, typeScope ? CppScopeSegmentRole::kTypeScope : CppScopeSegmentRole::kNamespace, extension});
                if (leafModule.isValid()) {
                    std::optional<TypeId> owner = types.findType(StorageKey{VisibilityClass::FilePrivate, leafModule, prefix, segment});
                    if (!owner.has_value()) {
                        // Protected (`_::`) тип хранится под module-export ключом (Public не различается
                        // ключом): признак protected несёт дескриптор.
                        const std::optional<TypeId> candidate = types.findType(StorageKey{VisibilityClass::ModuleExport, leafModule, prefix, segment});
                        if (candidate.has_value() && types.store().isProtected(*candidate)) {
                            owner = candidate;
                        }
                    }
                    if (owner.has_value()) {
                        base += facts.internalTypeSuffix(*owner);
                    }
                }
                if (!prefix.empty()) {
                    prefix += "::";
                }
                prefix += segment;
                ++index;
            }
            if (sep == std::string_view::npos) {
                break;
            }
            pos = sep + 2;
        }
        if (!base.empty()) {
            base += "::";
        }
        base += leafName.has_value() ? std::string(*leafName) : utils::cppIdent(name);
    }
    return base + facts.internalTypeSuffix(id);
}

std::expected<std::string, std::string> printCppName(const TypeReadModel& types, const TypeCppFactsView& facts, TypeId id, bool isConst);

std::expected<std::string, std::string> printCppRefWrapper(const TypeReadModel& types, const TypeCppFactsView& facts, TypeId id, std::string base) {
    const std::optional<RefType> rt = typeRefOf(id);
    if (!rt.has_value()) {
        return base; // значение: вида ссылки нет (ни обёртки, ни суффикса)
    }
    // Низкоуровневый const pointee (bit 26 TypeKind) — свойство УЗЛА ссылки: квалификатор ЦЕЛИ
    // кладётся на базу pointee ДО обёртки вида. Единственный владелец правила — этот вход ([fact.owner]):
    // оба потребителя (CppTypeRenderer и TypeNameResolver::wrapRefKind) передают base БЕЗ него.
    if (hasPointeeConstFlag(getTypeKind(id))) {
        base = "const " + base;
    }
    // Deleter внешнего ресурса (`@[deleter(D)@]`) — ЧАСТЬ типа `std::unique_ptr<T, D>`.
    std::string deleterCpp;
    if (*rt == RefType::kUnique) {
        const TypeId deleter = refDeleterOf(types.store(), id);
        if (deleter != INVALID_TYPE_ID) {
            auto del = printCppName(types, facts, deleter, false);
            if (!del) {
                return std::unexpected(std::move(del.error()));
            }
            deleterCpp = std::move(*del);
        }
    }
    // Guarded: shared/weak с политикой -> trust::AccessShared<T, Policy> (weak оборачивает его).
    if (rt == RefType::kShared || rt == RefType::kWeak) {
        const TypeId policyId = refAccessPolicyOf(types.store(), id);
        if (policyId != INVALID_TYPE_ID) {
            const auto syncId = types.store().builtinIdByName(type::AccessShared);
            if (syncId == INVALID_TYPE_ID) {
                return std::unexpected(std::format("printType: sync wrapper type '{}' not found in the registry", type::AccessShared));
            }
            auto wrapper = printCppName(types, facts, syncId, false);
            auto policy = printCppName(types, facts, policyId, false);
            if (!wrapper) {
                return std::unexpected(std::move(wrapper.error()));
            }
            if (!policy) {
                return std::unexpected(std::move(policy.error()));
            }
            std::string implArg;
            const TypeId implId = refImplOf(types.store(), id);
            if (implId != INVALID_TYPE_ID) {
                auto impl = printCppName(types, facts, implId, false);
                if (!impl) {
                    return std::unexpected(std::move(impl.error()));
                }
                implArg = std::move(*impl);
            }
            const std::string strong = *wrapper + "<" + base + ", " + *policy + (implArg.empty() ? "" : (", " + implArg)) + ">";
            if (rt == RefType::kWeak) {
                return "trust::Weak<" + strong + ">";
            }
            return strong;
        }
    }
    return refTypeCppName(*rt, base, facts.refCppTemplateOf(*rt), deleterCpp);
}

std::expected<std::string, std::string> printCppName(const TypeReadModel& types, const TypeCppFactsView& facts, TypeId id, bool isConst) {
    // Низкоуровневый const ЗНАЧЕНИЯ (`const T` в типовом аргументе `std::pair<const K,V>`,
    // `std::span<const T>`) — лидирующий `const `; рендер внутреннего типа без const-бита:
    // факты C++-имени адресуются исходной identity (бит 26 — часть identity аргумента, не типа-имени).
    if (isLowConstValueType(id)) {
        auto inner = printCppName(types, facts, withoutLowConst(id), isConst);
        if (!inner) {
            return inner;
        }
        return "const " + *inner;
    }
    // Константность — ортогональный квалификатор: лидирующий `const `.
    const std::optional<RefType> rt = typeRefOf(id);

    // Функциональный тип: значение-функция (`std::function<Ret(Args...)>`) либо, при нативном
    // виде ссылки (`& f` → kPtr), указатель/ссылка на функцию (`Ret(*)(Args...)`).
    if (const auto* ft = types.store().getTypeDataAs<FunctionTypeData>(id)) {
        std::string ret;
        if (ft->returnType == INVALID_TYPE_ID || typeGroupOf(ft->returnType) == Group::kVoid) {
            ret = "void";
        } else {
            auto r = printCppName(types, facts, ft->returnType, false);
            if (!r) {
                return std::unexpected(std::move(r.error()));
            }
            ret = *r;
        }
        std::string params;
        for (size_t i = 0; i < ft->paramTypes.size(); ++i) {
            if (i) {
                params += ", ";
            }
            if (ft->paramTypes[i] == INVALID_TYPE_ID) {
                params.append(facts.anyCppName());
                continue;
            }
            auto p = printCppName(types, facts, ft->paramTypes[i], false);
            if (!p) {
                return std::unexpected(std::move(p.error()));
            }
            params += *p;
        }
        if (ft->variadicType != INVALID_TYPE_ID) {
            // C++-форма вариативной сигнатуры: `...` (тип довода C++ не выражает).
            if (!params.empty()) {
                params += ", ";
            }
            params.append("...");
        }
        if (rt == RefType::kPtr || rt == RefType::kRef || rt == RefType::kRref) {
            // Указатель/ссылка на функцию: `Ret(*)(Args...)` / `Ret(&)(Args...)` / `Ret(&&)(Args...)`.
            // Квалификатор `const` к функции неприменим — не переносим.
            const std::string_view ptrOp = rt == RefType::kPtr ? "*" : (rt == RefType::kRref ? "&&" : "&");
            return ret + "(" + std::string(ptrOp) + ")(" + params + ")";
        }
        std::string name = "std::function<" + ret + "(" + params + ")>";
        if (isConst) {
            name = "const " + name;
        }
        return name;
    }

    // Указатель на член (`T C::*`): данные несёт MemberPointerTypeData (НЕ RefTypeData), поэтому
    // обрабатывается ДО общего вычисления базового C++-имени (иначе — «type has no C++ name»).
    if (rt == RefType::kMptr) {
        const auto* mp = types.store().getTypeDataAs<MemberPointerTypeData>(id);
        if (mp == nullptr) {
            return std::unexpected(std::format("printType: mptr requires MemberPointerTypeData, type '{}'", cppTypeLabel(types, id)));
        }
        auto cls = printCppName(types, facts, mp->classType, false);
        if (!cls) {
            return cls;
        }
        auto mem = printCppName(types, facts, mp->memberType, false);
        if (!mem) {
            return mem;
        }
        return *mem + " " + *cls + "::*";
    }

    // Базовое C++-имя pointee/значения.
    std::string base;
    if (types.store().isNativeTemplateType(id) && !types.store().nativeTemplateArgs(id).empty()) {
        // Обычный инстанс нативного шаблона (`std::allocator<Elem>`, `Optional<T>`, …): C++-имя —
        // целевой `cppTemplate` владельца-маркера + типовые аргументы (общий механизм, без кодека).
        const std::string_view tpl = facts.templateCppNameOf(id);
        if (tpl.empty()) {
            return std::unexpected(std::format("printType: native template '{}' has no C++ template name", cppTypeLabel(types, id)));
        }
        base.assign(tpl);
        base += "<";
        const auto nativeArgs = types.store().nativeTemplateArgs(id);
        for (std::size_t i = 0; i < nativeArgs.size(); ++i) {
            if (i != 0) {
                base += ", ";
            }
            auto arg = printCppName(types, facts, nativeArgs[i], false);
            if (!arg) {
                return arg;
            }
            base += *arg;
        }
        base += ">";
    } else if (const auto* data = types.store().getTypeDataAs<RefTypeData>(id)) {
        if (typeGroupOf(data->pointeeType) == Group::kVoid) {
            // `@[reftype("ptr")@] Void` → `void*`: база pointee — `void`. Значение типа `Void`
            // (не pointee ссылки) C++-имени не имеет (ошибка «no fallback» ниже).
            base = "void";
        } else {
            auto inner = printCppName(types, facts, data->pointeeType, false);
            if (!inner) {
                return std::unexpected(std::move(inner.error()));
            }
            base = std::move(*inner);
        }
    } else if (const auto* enumData = types.store().getTypeDataAs<EnumTypeData>(types.store().desugaredTypeId(id));
               enumData != nullptr && isCRepresentationEnum(types.store().desugaredTypeId(id), types) && !enumData->cppName.empty()) {
        // C-представление перечисления: имя типа = C-тег в области объявления
        // ([fact.owner]-владелец — EnumTypeData::cppName).
        base = nominalCppName(types, facts, id, enumData->cppName);
    } else if (const std::string_view declared = facts.declaredCppName(id); !declared.empty()) {
        base = std::string(declared);
    } else if (const auto* tp = types.store().getTypeDataAs<TemplateParamTypeData>(types.store().desugaredTypeId(id)); tp != nullptr) {
        base = tp->name;
    } else if (const auto* val = types.store().getTypeDataAs<TemplateValueTypeData>(types.store().desugaredTypeId(id)); val != nullptr) {
        // VALUE-аргумент шаблона (`Box<5>`, `Arr<Int32,4>`): C++-написание — сам литерал (значение, не тип).
        base = val->literal;
    } else if (types.store().desugaredTypeId(id) == types.getType(type::Void)) {
        // `Void` в позиции типового аргумента (`AsyncTask<Void>` → `trust::Task<void>`); как значение
        // типа Void семантика отвергает ([codegen.not-validator]).
        base = "void";
    } else {
        if (!types.store().hasDescriptor(id)) {
            return std::unexpected(std::format("printType: no descriptor for type id {}", id.raw()));
        }
        if (types.store().baseTypeOf(id) != INVALID_TYPE_ID) {
            if (types.store().isUserDefinedType(id)) {
                base = nominalCppName(types, facts, id);
            } else {
                auto canon = printCppName(types, facts, types.store().desugaredTypeId(id), false);
                if (!canon) {
                    return canon;
                }
                base = std::move(*canon);
            }
        } else if (types.store().isRecordType(id) || types.store().getTypeDataAs<EnumTypeData>(types.store().desugaredTypeId(id)) != nullptr ||
                   types.store().getTypeDataAs<VariantTypeData>(types.store().desugaredTypeId(id)) != nullptr) {
            const auto instance = types.store().instanceOf(types.store().desugaredTypeId(id));
            if (instance.has_value()) {
                const TypeId instanceOfTemplate = instance->templateOf;
                base = (types.store().hasDescriptor(instanceOfTemplate) ? nominalCppName(types, facts, instanceOfTemplate)
                                                                        : utils::cppIdent(types.printer().typeNameOf(instanceOfTemplate))) +
                       "<";
                for (size_t i = 0; i < instance->templateArgs.size(); ++i) {
                    if (i) {
                        base += ", ";
                    }
                    auto arg = printCppName(types, facts, instance->templateArgs[i], false);
                    if (!arg) {
                        return arg;
                    }
                    base += *arg;
                }
                base += ">";
            } else {
                base = nominalCppName(types, facts, id);
            }
        } else {
            return std::unexpected(types.store().isBuiltinType(id)
                                       ? std::format("printType: implementation of built-in type '{}' is not defined", cppTypeLabel(types, id))
                                       : std::format("printType: type '{}' has no C++ name", cppTypeLabel(types, id)));
        }
    }

    // top-level const — лидирующий `const ` (низкоуровневый const значения обработан в начале
    // функции выше; pointee-константность ссылки применяет `printCppRefWrapper`).
    if (isConst && !hasPointeeConstFlag(getTypeKind(id))) {
        base = "const " + base;
    }

    return printCppRefWrapper(types, facts, id, std::move(base));
}

} // namespace

std::expected<std::string, std::string> renderCppRefWrapper(const TypeReadModel& types, const TypeCppFactsView& facts, TypeId refTypeId, std::string base) {
    return printCppRefWrapper(types, facts, refTypeId, std::move(base));
}

std::expected<std::string, std::string> CppTypeRenderer::render(TypeId id) const {
    return printCppName(m_types, m_facts, id, false);
}

std::expected<std::string, std::string> CppTypeRenderer::render(QualType state) const {
    return printCppName(m_types, m_facts, state.getTypeId(), state.isConst());
}

} // namespace trust
