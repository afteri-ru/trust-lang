#include "transpiler/type/type_include_collector.hpp"
#include "transpiler/type/cpp_type_renderer.hpp"
#include "transpiler/type/type_cpp_facts_view.hpp"
#include "transpiler/emit/emit_common.hpp"
#include "ast/ast_nodes.hpp"
#include "attrs/attr_args.hpp"
#include "attrs/attr_builtin.hpp"
#include "ast/ref_syntax.hpp"
#include "ast/ident_name.hpp"
#include "ast/kind_dispatch.hpp"
#include "ast/token_type.hpp"
#include "diag/registry.hpp"
#include "diag/base_diags.hpp"
#include "types/type_system.hpp"
#include "types/type/ref_modifiers.hpp"
#include "types/types.hpp"
#include "target/runtime_symbols.hpp"
#include "target/cpp_include.hpp"
#include "types/intrinsics.hpp"
#include "types/call.hpp"
#include "types/type_id.hpp"
#include "types/names.hpp"
#include "transpiler/emit/diag.hpp"
#include "utils/strings.hpp"
#include <format>
#include <memory>
#include <set>
#include <vector>

namespace trust {

void TypeIncludeCollector::collectLinkLib(const AstNodeAttr& node) {
    // Активные `@[link@]` namespace-области — для объявлений внутри неё (on-use области).
    for (const std::string& lib : m_ectx.m_accumulators.scopeLinkLibs) {
        if (!lib.empty()) {
            m_ectx.m_accumulators.linkLibs.insert("-l" + lib);
        }
    }
    // @[link("имя")@] - ТРЕБУЕТСЯ ровно один аргумент (имя библиотеки); иначе атрибут не применяется.
    const auto link_id = m_ectx.m_services.attrs().lookup(attr::Link);
    if (!link_id.has_value() || !node.has_attr(*link_id)) {
        return;
    }
    const std::vector<std::string>* args = node.attr_args(*link_id);
    if (args == nullptr || args->size() != 1 || args->at(0).empty()) {
        return;
    }
    m_ectx.m_accumulators.linkLibs.insert("-l" + args->at(0));
}

// Сбор зависимых C++-заголовков из @[include("header")@] на нативной декларации/типе (все
// аргументы). Форма директивы - единая (attrs::includeDirective, контракт attr::Include);
// пакетный '@'-заголовок доходит до recordRequiredInclude в исходной форме (он сам срезает '@').
void TypeIncludeCollector::collectInclude(const AstNodeAttr& node) {
    // Собственные аргументы `@[include@]` объявления (если атрибут есть). Запись с окном стандарта,
    // не покрывающим ЦЕЛЕВОЙ стандарт, не эмитится ([target.facts-owner]: заголовок, недоступный под --cpp-standard).
    const auto inc_id = m_ectx.m_services.attrs().lookup(attr::Include);
    if (inc_id.has_value() && node.has_attr(*inc_id)) {
        const std::vector<std::string>* args = node.attr_args(*inc_id);
        if (args != nullptr) {
            const std::optional<CppStandard> target = m_ectx.m_services.target().cppStandardLevel();
            for (const CppIncludeEntry& entry : parseIncludeEntries(*args)) {
                if (cppIncludeActiveAt(entry, target)) {
                    recordRequiredInclude(includeDirective(entry.header), /*userInclude=*/true);
                }
            }
        }
    }
    // Активные include-директивы namespace-области — для объявлений внутри неё (on-use области).
    // Окно стандарта уже применено при накоплении (ScopeIntegrationGuard).
    for (const std::string& include : m_ectx.m_accumulators.scopeIncludes) {
        recordRequiredInclude(include, /*userInclude=*/true);
    }
}

// Вставка preprocessor-инклуда (если требуется типом) в начало выходного файла.
// Инклуд рантайм-типа помечается ведущим '@' (см. TypeSystem::preprocInclude):
// '@' срезается, путь заголовка запоминается в m_accumulators.packageHeaders (ТОЛЬКО реально
// использованные), а в файл пишется настоящая директива #include "<path>".

void TypeIncludeCollector::recordRequiredInclude(std::string_view include, bool userInclude) {
    if (include.empty()) {
        return;
    }
    // Собственный заголовок модуля: при генерации его же интерфейса include типа «из себя»
    // не эмитится (одна единица трансляции/заголовок; `#pragma once` не нужен).
    if (!m_ectx.m_output.ownHeaderInclude.empty() && include == m_ectx.m_output.ownHeaderInclude) {
        return;
    }
    if (include.front() == '@') {
        include.remove_prefix(1);
        const std::string bare(include);
        if (m_ectx.m_accumulators.packageHeaders.count(bare)) {
            return; // уже записан
        }
        m_ectx.m_accumulators.packageHeaders.insert(bare);
        m_ectx.m_accumulators.requiredIncludes.insert("#include \"" + bare + "\"");
        return;
    }
    const std::string directive(include);
    if (userInclude) {
        m_ectx.m_accumulators.requiredIncludes.erase(directive);
        m_ectx.m_accumulators.userIncludes.insert(directive);
    } else if (m_ectx.m_accumulators.userIncludes.count(directive) == 0) {
        m_ectx.m_accumulators.requiredIncludes.insert(directive);
    }
}

// Во время эмиссии resolveCppTypeId/recordUsedType только отмечают использованные типы
// (канонические TypeId) в m_accumulators.usedTypes. Сами директивы инклудов из типов формируются
// ПОСЛЕ полного обхода AST (collectTypeIncludes → emitCollectedIncludes).

void TypeIncludeCollector::recordUsedType(TypeId type_id) {
    const TypeId canonical = m_ectx.m_services.readTypes().store().desugaredTypeId(type_id);
    // Порядок первого использования — порядок обхода HIR (порядок объявлений), поэтому
    // производные POD-проверки байт-стабильны и не зависят от индексной identity `TypeId` ([determinism.reproducibility]).
    if (m_ectx.m_accumulators.usedTypes.insert(canonical).second) {
        recordStructPodAssert(canonical);
        recordNativeInterfaceAsserts(canonical);
    }
    // Нативный класс/шаблон может нести @[link(...)@] на объявлении, реализация builtin —
    // `@[link@]` в `.src`. Применяется ON-USE: импорт модуля сам по себе не добавляет link-опции.
    // `linkLibsOf` — единый аккумулятор целевых библиотек ([fact.owner]).
    for (const std::string& lib : m_ectx.cppFactsView().linkLibsOf(canonical)) {
        if (!lib.empty()) {
            m_ectx.m_accumulators.linkLibs.insert("-l" + lib);
        }
    }
}

void TypeIncludeCollector::collectTypeIncludes() {
    // Обход с рекурсией в структурные ссылочные узлы (RefTypeData): у узла пустые
    // preprocIncludes, а инклуды его детей (pointee/deleter) должны попасть в вывод
    // (напр. unique<T,D>: T и D - нативные классы с @[include@]/@stdlib/resource.hpp).
    std::vector<TypeId> work(m_ectx.m_accumulators.usedTypes.begin(), m_ectx.m_accumulators.usedTypes.end());
    std::set<TypeId> seen;
    while (!work.empty()) {
        const TypeId id = work.back();
        work.pop_back();
        if (!seen.insert(id).second) {
            continue;
        }
        for (const auto& inc : m_ectx.cppFactsView().preprocIncludesOf(id)) {
            recordRequiredInclude(inc);
        }
        // Рантайм-заголовки вида ссылки - целевые факты (`TypeCppFacts::refIncludesOf`); sync-обёртка
        // определяется наличием РЕАЛЬНОГО типа политики в узле (`refAccessPolicyOf`).
        const auto* rd = m_ectx.m_services.readTypes().store().getTypeDataAs<RefTypeData>(id);
        const bool hasSync = refAccessPolicyOf(m_ectx.m_services.readTypes().store(), id) != INVALID_TYPE_ID;
        const std::optional<RefType> rt = typeRefOf(id);
        if (rt.has_value()) {
            for (const std::string& inc : m_ectx.cppFactsView().refIncludesOf(*rt, hasSync)) {
                recordRequiredInclude(inc);
            }
        }
        // Структурный ссылочный узел: инклуды pointee и всех осей-модификаторов (единый перечень).
        if (rd != nullptr) {
            if (rd->pointeeType != INVALID_TYPE_ID) {
                work.push_back(rd->pointeeType);
            }
            forEachRefModifier(*rd, [&](RefModifierAxis, TypeId modifier) { work.push_back(modifier); });
        }
    }
}

// POD-проверка для КОНКРЕТНОЙ инстанциации Struct-шаблона (сам шаблон assert НЕ получает:
// static_assert над шаблоном зависит от T). Регистрируется при ПЕРВОМ использовании типа, поэтому
// порядок проверок = порядок объявлений ([determinism.reproducibility]).

void TypeIncludeCollector::recordStructPodAssert(TypeId id) {
    if (!m_ectx.m_services.readTypes().store().isStructType(id)) {
        return;
    }
    const auto instance = m_ectx.m_services.readTypes().store().instanceOf(id);
    if (!instance) {
        return; // обычный Struct - assert уже эмитирован при объявлении
    }
    auto cpp = CppTypeRenderer(m_ectx.m_services.readTypes(), m_ectx.cppFactsView()).render(id);
    const std::string tmplName(m_ectx.m_services.readTypes().printer().typeNameOf(instance->templateOf));
    if (!cpp) {
        // POD-гарантия инстанциации — часть контракта артефакта ([target.executability]): её молчаливый пропуск
        // оставил бы Struct-шаблон без проверки тривиальности.
        FAULT("unable to emit the POD guarantee of Struct instantiation '{}': {}", tmplName, cpp.error());
        return;
    }
    recordRequiredInclude("#include <type_traits>");
    // `std::is_trivial_v`/`std::is_standard_layout_v` (variable templates) — C++17; гейт стандарта.
    m_ectx.m_accumulators.structPodAsserts.push_back(podAssertText(*cpp, tmplName));
}

void TypeIncludeCollector::emitStructPodAsserts(MapperFile output_idx) const {
    for (const std::string& a : m_ectx.m_accumulators.structPodAsserts) {
        m_ectx.appendTo(output_idx, a + "\n");
    }
}

// static_assert ИНТЕРФЕЙСНОЙ ГРАНИЦЫ native-шаблона на КОНКРЕТНОМ инстанцировании (`<K <~ :IComparable>`):
// делегированная C++-проверка контракта ([fact.delegated]), чтобы источник проблемы (тип-аргумент) был виден на
// месте инстанцирования, а не внутри `<map>`. Регистрируется при ПЕРВОМ использовании (порядок = [determinism.reproducibility]).

void TypeIncludeCollector::recordNativeInterfaceAsserts(TypeId id) {
    const TypeReadModel& reg = m_ectx.m_services.readTypes();
    const TypeId canonical = reg.store().desugaredTypeId(id);
    const auto* nt = reg.store().getTypeDataAs<NativeTemplateTypeData>(canonical);
    if (nt == nullptr || nt->templateOf == INVALID_TYPE_ID) {
        return;
    }
    // C++-трейт ТРЕБУЕМОГО capability-члена образца-интерфейса — ЕДИНЫЙ владелец правила
    // (работает и для системных интерфейсов-core `:IComparable`/`:IEquatable`, и для `.src`-интерфейсов
    // вроде `:IHashable`): требование члена → делегированная C++-проверка ([fact.delegated]).
    const auto traitForCapabilityMember = [](std::string_view name) -> const char* {
        if (name == "_lt_" || name == "_le_" || name == "_gt_" || name == "_ge_") {
            return "is_less_comparable";
        }
        if (name == "_eq_" || name == "_ne_") {
            return "is_equality_comparable";
        }
        if (name == "hash") {
            return "is_hashable";
        }
        return nullptr;
    };
    const TypeId tpl = reg.store().desugaredTypeId(nt->templateOf);
    const std::vector<TypeId>& params = reg.store().nativeTemplateParamsOf(tpl);
    for (std::size_t i = 0; i < params.size() && i < nt->args.size(); ++i) {
        const auto* tp = reg.store().getTypeDataAs<TemplateParamTypeData>(reg.store().desugaredTypeId(params[i]));
        if (tp == nullptr || tp->bound == INVALID_TYPE_ID) {
            continue;
        }
        const auto* set = reg.store().getTypeDataAs<TypeSetTypeData>(reg.store().desugaredTypeId(tp->bound));
        if (set == nullptr) {
            continue;
        }
        std::vector<std::string> capabilityMembers;
        const auto collectBranchCapabilities = [&](TypeId root, BoundRelation relation) {
            if (isSystemInterfaceType(root, reg)) {
                const TypeId icmp = reg.store().builtinIdByName(type_category::IComparable);
                const TypeId rd = reg.store().desugaredTypeId(root);
                if (icmp != INVALID_TYPE_ID && rd == reg.store().desugaredTypeId(icmp)) {
                    capabilityMembers.emplace_back("_lt_");
                } else {
                    capabilityMembers.emplace_back("_eq_");
                }
                return;
            }
            for (const MemberRequirementTag& m : memberRequirementsOfPattern(reg, root, relation)) {
                if (m.kind == MemberRequirementKind::kMethod && traitForCapabilityMember(m.name) != nullptr) {
                    capabilityMembers.push_back(m.name);
                }
            }
        };
        for (const TypeSetBranchData& branch : set->branches) {
            if (!isStructuralRelation(branch.relation)) {
                continue;
            }
            collectBranchCapabilities(branch.root, branch.relation);
            for (const TypeId conjunct : branch.conjuncts) {
                collectBranchCapabilities(conjunct, branch.relation);
            }
        }
        const auto argCpp = CppTypeRenderer(reg, m_ectx.cppFactsView()).render(nt->args[i]);
        if (!argCpp) {
            continue;
        }
        std::set<std::string> emitted;
        for (const std::string& name : capabilityMembers) {
            const char* trait = traitForCapabilityMember(name);
            if (!emitted.insert(trait).second) {
                continue;
            }
            const std::string tplName(reg.printer().typeNameOf(tpl));
            recordRequiredInclude("@trust/type_capabilities.hpp");
            auto functorOf = [&](std::string_view paramName) -> std::optional<std::string> {
                for (std::size_t j = 0; j < params.size() && j < nt->args.size(); ++j) {
                    if (reg.store().templateParamName(reg.store().desugaredTypeId(params[j])) == paramName) {
                        auto rendered = CppTypeRenderer(reg, m_ectx.cppFactsView()).render(nt->args[j]);
                        if (rendered) {
                            return *rendered;
                        }
                        return std::nullopt;
                    }
                }
                return std::nullopt;
            };
            const std::optional<std::string> functor = (name == "hash")   ? functorOf("Hash")
                                                       : (name == "_lt_") ? functorOf("Compare")
                                                       : (name == "_eq_") ? functorOf("KeyEq")
                                                                          : std::nullopt;
            const char* functorTrait = (name == "hash") ? "is_hash_invocable" : (name == "_lt_") ? "is_less_invocable" : "is_eq_invocable";
            if (functor.has_value()) {
                m_ectx.m_accumulators.nativeInterfaceAsserts.push_back("static_assert(trust::" + std::string(functorTrait) + "<" + *functor + ", " + *argCpp +
                                                                       ">::value, \"trust: argument of template '" + tplName +
                                                                       "' does not satisfy its interface bound\");");
                continue;
            }
            m_ectx.m_accumulators.nativeInterfaceAsserts.push_back("static_assert(trust::" + std::string(trait) + "<" + *argCpp +
                                                                   ">::value, \"trust: argument of template '" + tplName +
                                                                   "' does not satisfy its interface bound\");");
        }
    }
}

void TypeIncludeCollector::emitNativeInterfaceAsserts(MapperFile output_idx) const {
    for (const std::string& a : m_ectx.m_accumulators.nativeInterfaceAsserts) {
        m_ectx.appendTo(output_idx, a + "\n");
    }
}

void TypeIncludeCollector::recordRuntimeSymbolHeaders(RuntimeSymbolId id) {
    for (const auto& h : runtimeSymbolHeaders(id)) {
        recordRequiredInclude(h);
    }
}

// Скан текста EMBED-вставки ({% %}) на имена рантайм-символов (substring) и запись их
// заголовков через recordRuntimeSymbolHeaders(id). Для EMBED типа нет - это единственный
// способ определить нужные заголовки. Отдельный хелпер, не перегрузка записи.

void TypeIncludeCollector::recordRuntimeSymbolsInText(std::string_view text) {
    for (size_t i = 0; i < static_cast<size_t>(RuntimeSymbolId::kCount); ++i) {
        const auto id = static_cast<RuntimeSymbolId>(i);
        const std::string_view sym = runtimeSymbolName(id);
        if (text.find(sym) != std::string_view::npos) {
            recordRuntimeSymbolHeaders(id);
        }
    }
}

void TypeIncludeCollector::emitCollectedIncludes(MapperFile output_idx) {
    // Порядок: compiler/system/package-инклюды, затем внешние заголовки пользователя (их макросы
    // не должны ломать заголовки stdlib/стандартной библиотеки), затем тело с macro-guard.
    std::string block;
    const std::string cppSelfInclude = (m_ectx.m_output.prependSelfInclude && !m_ectx.m_output.selfHeaderInclude.empty())
                                           ? "#include \"" + m_ectx.m_output.selfHeaderInclude + "\"\n"
                                           : std::string();
    for (const auto& inc : m_ectx.m_accumulators.requiredIncludes) {
        block += inc + "\n";
    }
    // Свой пакетный заголовок — между системными/пакетными и внешними (пользовательскими)
    // заголовками: заголовок сам изолирует свои объявления macro-guard'ом и восстанавливает
    // макросы к концу, поэтому внешние макросы не попадают в системные include'ы.
    block += cppSelfInclude;
    for (const auto& inc : m_ectx.m_accumulators.userIncludes) {
        block += inc + "\n";
    }
    if (!block.empty()) {
        m_ectx.m_services.source().outputPrepend(output_idx, block);
    }
}

} // namespace trust
