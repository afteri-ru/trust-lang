// test/unit/transpiler/type_name_render_test.cpp
// Контракт «кто рендерит C++-имя типа» для каждого TypeDataKind.
//
// Два слоя (оба в codegen — [target.facts-owner] вынес C++-рендеринг из `types`):
//   * transpiler/type/cpp_type_renderer.cpp::CppTypeRenderer::render - номинальное C++-имя из данных реестра;
//   * transpiler/type/type_name_resolver.cpp::resolveCppTypeId - кодоген-политика (include on-use,
//     used-type, диагностика, явный отказ для абстрактных контейнеров).
//
// Таблица индексируется TypeDataKind и покрывает КАЖДЫЙ вариант TypeData: размер массива
// берётся из variant, а новый TypeDataKind без обработки в switch ловится компилятором (-Wswitch).

#include "support/codegen_services_test_util.hpp"
#include "support/cpp_facts_test_util.hpp"
#include "transpiler/emit/emit_ctx.hpp"
#include "transpiler/type/cpp_type_renderer.hpp"
#include "transpiler/type/type_include_collector.hpp"
#include "transpiler/type/type_name_resolver.hpp"
#include "session/context.hpp"
#include "types/registry/type_printer.hpp"
#include "types/group.hpp"
#include "types/type_system.hpp"
#include "types/type_data.hpp"
#include "types/type_id.hpp"
#include "types/names.hpp"
#include "types/typekind.hpp"
#include "utils/utils.hpp"
#include "utils/error.hpp"

#include "gtest/gtest.h"

#include <array>
#include <cstddef>
#include <memory>
#include <optional>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace trust {
namespace {

TypeId makeSimple(TypeSystem& reg, TargetContract& target) {
    (void)target;
    return reg.read().getType(type::Int32);
}

TypeId makeFunction(TypeSystem& reg, TargetContract& target) {
    (void)target;
    return reg.interner().getOrCreateFunctionType(reg.read().getType(type::Int32), {reg.read().getType(type::Float64)});
}

TypeId makeTensor(TypeSystem& reg, TargetContract& target) {
    (void)target;
    return reg.interner().getOrCreateTensorType(reg.read().getType(type::Int32), {2, 2});
}

TypeId makeClosure(TypeSystem& reg, TargetContract& target) {
    (void)target;
    const TypeId i32 = reg.read().getType(type::Int32);
    const TypeId sig = reg.interner().getOrCreateFunctionType(i32, {i32});
    return reg.interner().getOrCreateClosureType(sig, 0x1234u);
}

TypeId makeMemberPointer(TypeSystem& reg, TargetContract& target) {
    (void)target;
    const TypeId cls =
        reg.registrar().defineRecord("RenderPoint", Group::kStructs, {TupleElementData{"x", QualType::fromTypeId(reg.read().getType(type::Int32))}});
    EXPECT_NE(cls, INVALID_TYPE_ID) << "test fixture: member-pointer class must be created";
    const TypeId member = reg.read().getType(type::Int32);
    const TypeKind kind = makeTypeKind(Group::kReftype, 1, TypeClass::kTrivial, RefType::kMptr);
    return reg.interner().getOrCreateStructuralType("", kind, {TypeKeyChild{cls}, TypeKeyChild{member}}, TypeData{MemberPointerTypeData{cls, member}});
}

TypeId makeRefType(TypeSystem& reg, TargetContract& target) {
    (void)target;
    return reg.interner().getOrCreateRefType(RefType::kPtr, reg.read().getType(type::Int32));
}

TypeId makePackExpansion(TypeSystem& reg, TargetContract& target) {
    (void)target;
    return reg.interner().getOrCreatePackExpansionType(reg.interner().getOrCreateTemplateParamType("T"));
}

TypeId makeTuple(TypeSystem& reg, TargetContract& target) {
    (void)target;
    return reg.interner().getOrCreateTupleType(
        {{"a", QualType::fromTypeId(reg.read().getType(type::Int32))}, {"b", QualType::fromTypeId(reg.read().getType(type::Float64))}});
}

TypeId makeEnum(TypeSystem& reg, TargetContract& target) {
    (void)target;
    return reg.registrar().registerEnumType("RenderColor", reg.read().getType(type::Int32), {EnumMemberData{"RED", "0"}});
}

TypeId makeVariant(TypeSystem& reg, TargetContract& target) {
    (void)target;
    return reg.registrar().registerVariantType("RenderValue", {VariantMemberData{"num", reg.read().getType(type::Int32)}});
}

TypeId makeNativeTemplate(TypeSystem& reg, TargetContract& target) {
    (void)target;
    const TypeId pairTpl = test::registerNativeTemplateFacts(reg, target, "RenderPair", "std::pair", {}, "#include <utility>");
    return reg.interner().getOrCreateNativeTemplateType(pairTpl, {reg.read().getType(type::Int32), reg.read().getType(type::Float64)});
}

TypeId makeNativeClass(TypeSystem& reg, TargetContract& target) {
    (void)target;
    return test::registerNativeClassFacts(reg, target, "RenderString", "std::string", MapperRange{}, "#include <string>");
}

TypeId makeRecord(TypeSystem& reg, TargetContract& target) {
    (void)target;
    return reg.registrar().defineRecord("RenderStruct", Group::kStructs, {TupleElementData{"x", QualType::fromTypeId(reg.read().getType(type::Int32))}});
}

TypeId makeTemplateParam(TypeSystem& reg, TargetContract& target) {
    (void)target;
    return reg.interner().getOrCreateTemplateParamType("T");
}

TypeId makeTypeSet(TypeSystem& reg, TargetContract& target) {
    (void)target;
    // Цепочки из разных групп несравнимы (инвариант набора: головные типы не входят друг в друга).
    const TypeId i8 = reg.read().getType(type::Int8);
    const TypeId f64 = reg.read().getType(type::Float64);
    return reg.interner().getOrCreateTypeSetType("RenderSet", {{i8, {}}, {f64, {}}});
}

TypeId makeRequirement(TypeSystem& reg, TargetContract& target) {
    (void)target;
    // Требование к членам: поле с типом + метод с сигнатурой (вид члена входит в identity).
    const TypeId i32 = reg.read().getType(type::Int32);
    const TypeId sig = reg.interner().getOrCreateFunctionType(i32, {});
    return reg.interner().getOrCreateRequirementType(
        {MemberRequirementTag{MemberRequirementKind::kField, "n", i32}, MemberRequirementTag{MemberRequirementKind::kMethod, "f", sig}});
}

TypeId makeTemplateValue(TypeSystem& reg, TargetContract& target) {
    (void)target;
    // Узел-значение аргумента шаблона (`array<Int32, 4>`): compile-time значение.
    return reg.interner().getOrCreateTemplateValueType("4");
}

/// Ожидания для одного TypeDataKind. nullopt в renderer - отсутствие номинального C++-имени
/// (рендерер возвращает ошибку-ожидание); nullopt в resolver - вид не имеет C++-представления
/// (контракт: в семантически валидной программе недостижим, resolver даёт ICE).
struct Expected {
    std::optional<std::string> renderer;
    std::optional<std::string> resolver;
    /// Основной include типа (второй элемент пары resolveCppTypeId).
    std::string resolverInclude;
    /// Обязательные директивы, записанные резолвером через recordRequiredInclude (on-use).
    std::vector<std::string> requiredIncludes;
    /// Отмечен ли тип как использованный (m_usedTypes).
    bool resolverUsed = false;
    /// Пакетные заголовки (`@`-инклюды): recordRequiredInclude срезает ведущий '@' и пишет bare-путь
    /// в packageHeaders (напр. `trust/tuple.hpp`). Проверяются отдельно от requiredIncludes.
    std::vector<std::string> packageIncludes{};
};

struct Row {
    TypeDataKind kind;
    const char* label;
    TypeId (*make)(TypeSystem&, TargetContract&);
    Expected expected;
};

// Порядок строк ОБЯЗАН совпадать с порядком TypeDataKind (проверяется в тесте).
const std::array<Row, std::variant_size_v<TypeData>> kRows{{
    {TypeDataKind::kSimple, "kSimple", makeSimple, {"int32_t", "int32_t", "#include <cstdint>", {}, true}},
    {TypeDataKind::kFunction,
     "kFunction",
     makeFunction,
     {"std::function<int32_t(double)>", "std::function<int32_t(double)>", "#include <functional>", {}, true}},
    // Closure-тип (generic-лямбда): C++-имени нет ни в одном слое (именованный closure-класс
    // строит кодоген по DeclId, вне общего рендера типа).
    {TypeDataKind::kClosure, "kClosure", makeClosure, {std::nullopt, std::nullopt, "", {}, false}},
    {TypeDataKind::kTensor, "kTensor", makeTensor, {std::nullopt, "trust::Tensor<int32_t>", "@stdlib/tensor.hpp", {}, true}},
    // Указатель на член (`T C::*`): структурный узел; создаётся единственным конструктором
    // (getOrCreateMemberPointerType), оба слоя рендерят `MemberType Class::*`.
    {TypeDataKind::kMemberPointer, "kMemberPointer", makeMemberPointer, {"int32_t RenderPoint::*", "int32_t RenderPoint::*", "", {}, true}},
    {TypeDataKind::kRefType, "kRefType", makeRefType, {"int32_t*", "int32_t*", "", {}, true}},
    {TypeDataKind::kPackExpansion, "kPackExpansion", makePackExpansion, {std::nullopt, std::nullopt, "", {}, false}},
    {TypeDataKind::kTuple, "kTuple", makeTuple, {std::nullopt, "trust::Tuple<int32_t, double>", "", {}, true, {"trust/tuple.hpp"}}},
    {TypeDataKind::kEnum, "kEnum", makeEnum, {"RenderColor", "RenderColor", "", {}, true}},
    {TypeDataKind::kVariant, "kVariant", makeVariant, {"RenderValue", "RenderValue", "", {}, true}},
    // Инстанс нативного шаблона: с унификацией шаблонного пути C++-имя строит ОБЩИЙ рендерер
    // (`cppTemplate` владельца-маркера + типовые аргументы), как и кодоген-слой ([builtin.contract-not-implementation]).
    {TypeDataKind::kNativeTemplate,
     "kNativeTemplate",
     makeNativeTemplate,
     {"std::pair<int32_t, double>", "std::pair<int32_t, double>", "#include <utility>", {}, true}},
    {TypeDataKind::kNativeClass, "kNativeClass", makeNativeClass, {"std::string", "std::string", "#include <string>", {}, true}},
    {TypeDataKind::kRecord, "kRecord", makeRecord, {"RenderStruct", "RenderStruct", "", {}, true}},
    {TypeDataKind::kTemplateParam, "kTemplateParam", makeTemplateParam, {"T", "T", "", {}, true}},
    // Набор допустимых типов в ПОЗИЦИИ ЗНАЧЕНИЯ — замкнутый `std::variant` (sum, «один из»):
    // головные типы веток = альтернативы. Номинального (registry) C++-имени нет, кодоген-слой
    // рендерит `std::variant<...>` и записывает on-use `#include <variant>`.
    {TypeDataKind::kTypeSet, "kTypeSet", makeTypeSet, {std::nullopt, "std::variant<int8_t, double>", "", {"#include <variant>"}, true}},
    // Требование к членам (литеральный структурный образец): C++-представления нет ни в одном слое
    // (в C++ уходит только `requires(...)`, а не имя типа).
    {TypeDataKind::kRequirement, "kRequirement", makeRequirement, {std::nullopt, std::nullopt, "", {}, false}},
    // Узел-значение аргумента шаблона (`array<Int32, 4>`): НЕ тип-значение, номинального C++-имени нет
    // (рендерится ТОЛЬКО инлайн как аргумент шаблона); кодоген-слой для аргумента даёт сам литерал.
    {TypeDataKind::kTemplateValue, "kTemplateValue", makeTemplateValue, {"4", "4", "", {}, false}},
}};

struct ResolveOutcome {
    std::optional<std::string> cpp;
    std::string include;
    std::set<std::string> requiredIncludes;
    std::set<std::string> packageHeaders;
    bool used = false;
};

ResolveOutcome resolve(TypeSystem& reg, Context& ctx, TypeId id) {
    CppEmitContext ectx(codegenServices(ctx));
    TypeIncludeCollector includes(ectx);
    TypeNameResolver resolver(ectx, includes);
    ResolveOutcome out;
    auto res = resolver.resolveCppTypeId(id);
    out.cpp = std::move(res.first);
    out.include = std::string(res.second);
    out.requiredIncludes = ectx.m_accumulators.requiredIncludes;
    out.packageHeaders = ectx.m_accumulators.packageHeaders;
    out.used = ectx.m_accumulators.usedTypes.contains(reg.read().store().desugaredTypeId(id));
    return out;
}

class TypeNameRenderTest : public ::testing::Test {
  protected:
    void SetUp() override {
        m_prevErr = setErrs(&m_stream);
        m_types = std::make_unique<TypeSystem>(m_ctx.diag(), m_ctx.opts());
        m_ctx.setTypes(m_types.get());
        m_ctx.setTarget(&m_target);
        test::seedIntrinsicCppFacts(m_target, m_ctx.readTypes());
        // Провайдеры встроенных типов, участвующих в таблице (в реальной сборке — stdlib/builtin/*.src).
        (void)test::defineBuiltinImplChecked(m_types->read(), m_target, type::Tensor, "trust::Tensor", {"@stdlib/tensor.hpp"});
        (void)test::defineBuiltinImplChecked(m_types->read(), m_target, "Range", "trust::Range", {"@stdlib/builtin/range.hpp"}, {});
        (void)test::defineBuiltinImplChecked(m_types->read(), m_target, type::Array, "std::array", {"array"}, {});
    }

    void TearDown() override { setErrs(m_prevErr); }

    std::ostream* m_prevErr = nullptr;
    std::ostringstream m_stream;
    Context m_ctx;
    std::unique_ptr<TypeSystem> m_types;
    TargetContract m_target;
};

TEST_F(TypeNameRenderTest, TableOrderMatchesKinds) {
    for (size_t i = 0; i < kRows.size(); ++i) {
        EXPECT_EQ(static_cast<size_t>(kRows[i].kind), i) << kRows[i].label;
    }
}

TEST_F(TypeNameRenderTest, RendererAndResolverContractPerKind) {
    for (const Row& row : kRows) {
        SCOPED_TRACE(row.label);
        const TypeId id = row.make(*m_types, m_target);
        ASSERT_NE(id, INVALID_TYPE_ID);
        EXPECT_TRUE(m_types->read().store().isTypeDataKind(m_types->read().store().desugaredTypeId(id), row.kind)) << "sample type has unexpected TypeDataKind";

        // Номинальный рендер (types).
        const auto rendered = CppTypeRenderer(m_types->read(), test::cppFactsViewOf(m_ctx)).render(id);
        if (row.expected.renderer.has_value()) {
            ASSERT_TRUE(rendered.has_value()) << rendered.error();
            EXPECT_EQ(*rendered, *row.expected.renderer);
        } else {
            EXPECT_FALSE(rendered.has_value()) << "renderer unexpectedly supports this kind: " << (rendered ? *rendered : "");
        }

        // Кодоген-политика (transpiler).
        if (!row.expected.resolver.has_value()) {
            // Вид без C++-имени в позиции типа — нарушение контракта семантики ([diag.layer-matches-check]/[codegen.not-validator]): ICE.
            EXPECT_THROW((void)resolve(*m_types, m_ctx, id), ice::InternalCompilerError) << row.label;
            continue;
        }
        const ResolveOutcome out = resolve(*m_types, m_ctx, id);
        ASSERT_TRUE(out.cpp.has_value()) << "resolver unexpectedly refuses this kind";
        EXPECT_EQ(*out.cpp, *row.expected.resolver);
        EXPECT_EQ(out.include, row.expected.resolverInclude);
        for (const std::string& inc : row.expected.requiredIncludes) {
            EXPECT_TRUE(out.requiredIncludes.contains(inc)) << "missing on-use include: " << inc;
        }
        for (const std::string& inc : row.expected.packageIncludes) {
            EXPECT_TRUE(out.packageHeaders.contains(inc)) << "missing package include: " << inc;
        }
        EXPECT_EQ(out.used, row.expected.resolverUsed);

        // Согласованность: если renderer даёт имя, кодоген-слой делегирует/совпадает.
        if (row.expected.renderer.has_value()) {
            EXPECT_EQ(*row.expected.renderer, *row.expected.resolver);
        }
    }
}

// Абстрактные контейнеры: C++-имя-МАРКЕР приходит из реализации (`array.src`/`range.src`),
// а кодоген-слой всё равно отказывает абстрактному типу (нужна конкретика). `:Tuple` реализации
// не имеет — номинального C++-имени нет.
TEST_F(TypeNameRenderTest, AbstractContainersHaveNoCppName) {
    const TypeId tuple = m_types->read().getType(type_category::Tuple);
    const TypeId range = m_types->read().getType(type_category::Range);
    const TypeId array = m_types->read().getType(type::Array);
    const TypeId tensor = m_types->read().getType(type::Tensor);

    EXPECT_FALSE(CppTypeRenderer(m_types->read(), test::cppFactsViewOf(m_ctx)).render(tuple).has_value());
    // Маркерные имена реализаций (никогда не эмитятся для абстрактного типа: кодоген отказывает).
    EXPECT_EQ(CppTypeRenderer(m_types->read(), test::cppFactsViewOf(m_ctx)).render(range).value_or(""), "trust::Range");
    EXPECT_EQ(CppTypeRenderer(m_types->read(), test::cppFactsViewOf(m_ctx)).render(array).value_or(""), "std::array");
    EXPECT_EQ(CppTypeRenderer(m_types->read(), test::cppFactsViewOf(m_ctx)).render(tensor).value_or(""), "trust::Tensor");

    for (const TypeId id : {tuple, tensor}) {
        EXPECT_THROW((void)resolve(*m_types, m_ctx, id), ice::InternalCompilerError);
    }
    // `:Array`/`:Range` — абстрактные native-ШАБЛОН-маркеры (как `:Optional`/`:Str`): кодоген-слой
    // рендерит их имя без аргументов; для конкретного типа маркер не эмитится (нужна инстанциация).
    EXPECT_TRUE(resolve(*m_types, m_ctx, array).cpp.has_value());
    EXPECT_TRUE(resolve(*m_types, m_ctx, range).cpp.has_value());
}

// Единый принтер: политика kTrust даёт номинальную форму языка, kDiagnostic - её же с опциональным
// раскрытием алиаса (aka). Отсутствие дескриптора - ошибка (никакого fallback-имени).
TEST_F(TypeNameRenderTest, TrustPolicyNames) {
    const TypeId int32 = m_types->read().getType(type::Int32);
    const auto trust = [&](TypeId id) { return printType(m_types->printer(), id, TypePrintPolicy{TypePrintTarget::kTrust}); };
    ASSERT_TRUE(trust(int32).has_value());
    EXPECT_EQ(*trust(int32), "Int32");
    ASSERT_TRUE(trust(m_types->interner().applyRefType(int32, RefType::kShared)).has_value());
    EXPECT_EQ(*trust(m_types->interner().applyRefType(int32, RefType::kShared)), "shared<Int32>");
    ASSERT_TRUE(trust(m_types->interner().getOrCreateArrayType(int32, {3})).has_value());
    EXPECT_EQ(*trust(m_types->interner().getOrCreateArrayType(int32, {3})), "Array<Int32, 3>");
    ASSERT_TRUE(trust(m_types->interner().getOrCreateRangeType(int32)).has_value());
    EXPECT_EQ(*trust(m_types->interner().getOrCreateRangeType(int32)), "Range<Int32>");
}

TEST_F(TypeNameRenderTest, PrinterHasNoFallbackForUnknownId) {
    // Отсутствие типа - легитимное значение: печатается явной меткой, C++-представления нет.
    EXPECT_EQ(printType(m_types->printer(), INVALID_TYPE_ID, TypePrintPolicy{TypePrintTarget::kTrust}).value_or(""), "<no type>");
    EXPECT_EQ(printType(m_types->printer(), INVALID_TYPE_ID, TypePrintPolicy{TypePrintTarget::kDiagnostic}).value_or(""), "<no type>");
    EXPECT_FALSE(CppTypeRenderer(m_types->read(), test::cppFactsViewOf(m_ctx)).render(INVALID_TYPE_ID).has_value());
    EXPECT_EQ(m_types->read().printer().typeNameOf(INVALID_TYPE_ID), "<no type>");

    // Настоящая неизвестность (kind есть, дескриптора нет) - явная ошибка, не строка-заглушка.
    // Data=2 у kCallable не используется ни одним зарегистрированным типом.
    const TypeId unknown = TypeId::fromRaw(static_cast<uint64_t>(makeTypeKind(Group::kCallable, 2)) << 32);
    EXPECT_FALSE(printType(m_types->printer(), unknown, TypePrintPolicy{TypePrintTarget::kTrust}).has_value());
    EXPECT_THROW(m_types->read().printer().typeNameOf(unknown), std::runtime_error);
}

TEST_F(TypeNameRenderTest, DiagnosticShowsDesugaredAlias) {
    const TypeId int32 = m_types->read().getType(type::Int32);
    const TypeId alias = m_types->registrar().registerType("PrintAliasInt", int32);
    ASSERT_NE(alias, INVALID_TYPE_ID);

    TypePrintPolicy plain{TypePrintTarget::kDiagnostic};
    TypePrintPolicy desugared{TypePrintTarget::kDiagnostic, true};
    ASSERT_TRUE(printType(m_types->printer(), alias, plain).has_value());
    EXPECT_EQ(*printType(m_types->printer(), alias, plain), "PrintAliasInt");
    ASSERT_TRUE(printType(m_types->printer(), alias, desugared).has_value());
    EXPECT_EQ(*printType(m_types->printer(), alias, desugared), "PrintAliasInt (aka Int32)");
    // Не-алиас не получает aka-хвост.
    ASSERT_TRUE(printType(m_types->printer(), int32, desugared).has_value());
    EXPECT_EQ(*printType(m_types->printer(), int32, desugared), "Int32");
}

TEST_F(TypeNameRenderTest, RefWrapperOverTupleUsesSingleOwner) {
    const TypeId tuple = m_types->interner().getOrCreateTupleType(
        {{"a", QualType::fromTypeId(m_types->read().getType(type::Int32))}, {"b", QualType::fromTypeId(m_types->read().getType(type::Float64))}});
    ASSERT_NE(tuple, INVALID_TYPE_ID);
    const TypeId sharedTuple = m_types->interner().applyRefType(QualType::fromTypeId(tuple), RefType::kShared).getTypeId();
    ASSERT_NE(sharedTuple, INVALID_TYPE_ID);

    // Ссылочная обёртка над кортежем строится единым владельцем (базовое имя кортежа даёт
    // кодоген-политика TypeNameResolver: renderTuple + wrapRefKind).
    const char* expectedName = "std::shared_ptr<trust::Tuple<int32_t, double>>";
    const auto viaOwner = renderCppRefWrapper(m_types->read(), test::cppFactsViewOf(m_ctx), sharedTuple, "trust::Tuple<int32_t, double>");
    ASSERT_TRUE(viaOwner.has_value()) << viaOwner.error();
    EXPECT_EQ(*viaOwner, expectedName);
    const ResolveOutcome out = resolve(*m_types, m_ctx, sharedTuple);
    ASSERT_TRUE(out.cpp.has_value());
    EXPECT_EQ(*out.cpp, expectedName);
}

TEST_F(TypeNameRenderTest, RefWrapperPointeeConstAndGuardedPolicy) {
    const TypeId int32 = m_types->read().getType(type::Int32);
    const TypeId ptrConst = m_types->interner().applyRefType(int32, RefType::kPtr, /*pointeeConst=*/true);
    const auto renderedPtr = CppTypeRenderer(m_types->read(), test::cppFactsViewOf(m_ctx)).render(ptrConst);
    ASSERT_TRUE(renderedPtr.has_value()) << renderedPtr.error();
    EXPECT_EQ(*renderedPtr, "const int32_t*");

    // Владелец обёртки сам добавляет низкоуровневый const pointee (bit 26) к базе pointee.
    const auto viaOwner = renderCppRefWrapper(m_types->read(), test::cppFactsViewOf(m_ctx), ptrConst, "int32_t");
    ASSERT_TRUE(viaOwner.has_value()) << viaOwner.error();
    EXPECT_EQ(*viaOwner, *renderedPtr);
}

TEST_F(TypeNameRenderTest, UnnamedStructuralTypeHasExplicitLabel) {
    const TypeId tuple = m_types->interner().getOrCreateTupleType({{"a", QualType::fromTypeId(m_types->read().getType(type::Int32))}});
    ASSERT_NE(tuple, INVALID_TYPE_ID);
    // Кортеж/сигнатура не имеют номинального имени: печатается явная метка, не пустая строка.
    const auto name = printType(m_types->printer(), tuple, TypePrintPolicy{TypePrintTarget::kTrust});
    ASSERT_TRUE(name.has_value());
    EXPECT_FALSE(name->empty());
    EXPECT_EQ(name->rfind("<unnamed type #", 0), 0u);
    EXPECT_EQ(m_types->read().printer().typeNameOf(tuple).rfind("<unnamed type #", 0), 0u);
}

} // namespace
} // namespace trust
