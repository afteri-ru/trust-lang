#include "trust_import/attributes.hpp"
#include "trust_import/emit.hpp"
#include "trust_import/merge.hpp"
#include "trust_import/naming.hpp"
#include "trust_import/standards.hpp"
#include "trust_import/types.hpp"

#include "attrs/attr_builtin.hpp"

#include <gtest/gtest.h>

#include <string>
#include <vector>

namespace trust_import {
namespace {

CppStandard standard(int year) {
    return CppStandard{year};
}

StandardRange fullRange() {
    StandardRange range;
    range.first = standard(11);
    return range;
}

void requireMainHeader(Entity& entity) {
    entity.m_required_headers.push_back(HeaderRequirement{"mylib.hpp", fullRange()});
}

std::vector<CppStandard> standardsOf(std::initializer_list<int> years) {
    std::vector<CppStandard> out;
    for (const int year : years) {
        out.push_back(standard(year));
    }
    return out;
}

TEST(StandardsTest, ParsesEverySupportedStandard) {
    EXPECT_EQ(parseStandard("c++11").value().year, 11);
    EXPECT_EQ(parseStandard("c++14").value().year, 14);
    EXPECT_EQ(parseStandard("c++17").value().year, 17);
    EXPECT_EQ(parseStandard("c++20").value().year, 20);
    EXPECT_EQ(parseStandard("c++23").value().year, 23);
    EXPECT_EQ(parseStandard("c++26").value().year, 26);
}

TEST(StandardsTest, RejectsUnknownStandard) {
    EXPECT_FALSE(parseStandard("c++99").has_value());
    EXPECT_FALSE(parseStandard("20").has_value());
    EXPECT_FALSE(parseStandard("").has_value());
    EXPECT_FALSE(parseStandard("c++").has_value());
}

TEST(StandardsTest, ParsesListIncludingAllKeyword) {
    const auto list = parseStandardList("c++11,c++20");
    ASSERT_TRUE(list.has_value());
    ASSERT_EQ(list->size(), 2U);
    EXPECT_EQ((*list)[0].year, 11);
    EXPECT_EQ((*list)[1].year, 20);

    const auto everything = parseStandardList("all");
    ASSERT_TRUE(everything.has_value());
    EXPECT_EQ(everything->size(), allStandards().size());

    EXPECT_FALSE(parseStandardList("c++11,bogus").has_value());
}

TEST(StandardsTest, RangeIsHalfOpen) {
    StandardRange range;
    range.first = standard(20);
    range.last = standard(23);
    EXPECT_FALSE(range.contains(standard(17)));
    EXPECT_TRUE(range.contains(standard(20)));
    EXPECT_FALSE(range.contains(standard(23)));
    EXPECT_FALSE(range.contains(standard(26)));

    StandardRange openEnded;
    openEnded.first = standard(20);
    EXPECT_TRUE(openEnded.contains(standard(20)));
    EXPECT_TRUE(openEnded.contains(standard(26)));
    EXPECT_FALSE(openEnded.contains(standard(17)));
}

TEST(StandardsTest, FoldsContiguousVisibilityIntoOneRange) {
    const std::vector<StandardRange> ranges = foldToRanges(standardsOf({20, 23, 26}));
    ASSERT_EQ(ranges.size(), 1U);
    EXPECT_EQ(ranges[0].first.year, 20);
    EXPECT_FALSE(ranges[0].last.has_value());
}

TEST(StandardsTest, FoldsPartialVisibilityWithUpperBound) {
    const std::vector<StandardRange> ranges = foldToRanges(standardsOf({11, 14, 17}));
    ASSERT_EQ(ranges.size(), 1U);
    EXPECT_EQ(ranges[0].first.year, 11);
    ASSERT_TRUE(ranges[0].last.has_value());
    EXPECT_EQ(ranges[0].last->year, 20);
}

TEST(StandardsTest, ReportsGapAsTwoRanges) {
    const std::vector<StandardRange> ranges = foldToRanges(standardsOf({11, 14, 20, 23}));
    ASSERT_EQ(ranges.size(), 2U);
    EXPECT_EQ(ranges[0].first.year, 11);
    ASSERT_TRUE(ranges[0].last.has_value());
    EXPECT_EQ(ranges[0].last->year, 17);
    EXPECT_EQ(ranges[1].first.year, 20);
}

TEST(StandardsTest, FormatsAttributeArguments) {
    StandardRange openEnded;
    openEnded.first = standard(20);
    EXPECT_EQ(rangeArguments(openEnded), "\"c++20\"");

    StandardRange bounded;
    bounded.first = standard(11);
    bounded.last = standard(17);
    EXPECT_EQ(rangeArguments(bounded), "\"c++11\", \"c++17\"");
}

TEST(StandardsTest, DetectsFullCoverage) {
    StandardRange openEnded;
    openEnded.first = standard(11);
    EXPECT_TRUE(coversAll(openEnded, allStandards()));

    StandardRange from20;
    from20.first = standard(20);
    EXPECT_FALSE(coversAll(from20, allStandards()));
}

TEST(NamingTest, SplitsQualifiedNames) {
    const std::vector<std::string> segments = splitQualifiedName("a::b::Cls");
    ASSERT_EQ(segments.size(), 3U);
    EXPECT_EQ(segments[0], "a");
    EXPECT_EQ(segments[2], "Cls");
    EXPECT_EQ(shortName("a::b::Cls"), "Cls");
    EXPECT_EQ(shortName("Cls"), "Cls");
}

TEST(NamingTest, RejectsReservedNames) {
    EXPECT_TRUE(isImportableName("ns::Cls"));
    EXPECT_TRUE(isImportableName("_lower"));
    EXPECT_FALSE(isImportableName("__internal"));
    EXPECT_FALSE(isImportableName("_Upper"));
    EXPECT_FALSE(isImportableName(""));
}

TEST(NamingTest, BuildsModulePathFromHeader) {
    EXPECT_EQ(modulePathForHeader("mylib.hpp"), "trust_mylib");
    EXPECT_EQ(modulePathForHeader("path/to/my-lib.hpp"), "trust_my_lib");
    EXPECT_EQ(moduleHeaderLine("trust_mylib"), "\\trust_mylib;");
}

TEST(TypesTest, MapsConstReferenceAndRvalueReference) {
    EXPECT_EQ(trustParamTypeOf("const Int32 &").value(), "@[reftype(\"ref\")@] Int32^");
    EXPECT_EQ(trustParamTypeOf("Int32 &&").value(), "@[reftype(\"rref\")@] Int32");
    EXPECT_FALSE(trustParamTypeOf("Int32 &&&").has_value());
}

TEST(TypesTest, RejectsMultiLevelPointerAndVolatile) {
    EXPECT_FALSE(trustFieldTypeOf("Int32 **").has_value());
    EXPECT_FALSE(trustFieldTypeOf("volatile Int32").has_value());
    EXPECT_FALSE(trustTypeOf("void (*)(int)").has_value());
}

TEST(TypesTest, MapsScalarTypes) {
    EXPECT_EQ(trustTypeOf("void").value(), "Void");
    EXPECT_EQ(trustTypeOf("bool").value(), "Bool");
    EXPECT_EQ(trustTypeOf("char").value(), "Char");
    EXPECT_EQ(trustTypeOf("signed char").value(), "Int8");
    EXPECT_EQ(trustTypeOf("unsigned char").value(), "UInt8");
    EXPECT_EQ(trustTypeOf("short").value(), "Int16");
    EXPECT_EQ(trustTypeOf("unsigned short").value(), "UInt16");
    EXPECT_EQ(trustTypeOf("int").value(), "Int32");
    EXPECT_EQ(trustTypeOf("unsigned int").value(), "UInt32");
    EXPECT_EQ(trustTypeOf("long").value(), "Int64");
    EXPECT_EQ(trustTypeOf("long long").value(), "Int64");
    EXPECT_EQ(trustTypeOf("unsigned long").value(), "UInt64");
    EXPECT_EQ(trustTypeOf("std::size_t").value(), "UInt64");
    EXPECT_EQ(trustTypeOf("float").value(), "Float32");
    EXPECT_EQ(trustTypeOf("double").value(), "Float64");
    EXPECT_EQ(trustTypeOf("std::string").value(), "StrChar");
}

TEST(TypesTest, MapsConstPointeeToConstSigil) {
    EXPECT_EQ(trustFieldTypeOf("int*").value(), "@[reftype(\"ptr\")@] Int32");
    EXPECT_EQ(trustFieldTypeOf("const int*").value(), "@[reftype(\"ptr\")@] Int32^");
    EXPECT_EQ(trustFieldTypeOf("char*").value(), "@[reftype(\"ptr\")@] Char");
    EXPECT_EQ(trustFieldTypeOf("const char*").value(), "@[reftype(\"ptr\")@] Char^");
}

TEST(TypesTest, MapsReferencesToRefKind) {
    EXPECT_EQ(trustParamTypeOf("const std::string&").value(), "@[reftype(\"ref\")@] StrChar^");
    EXPECT_EQ(trustParamTypeOf("int&").value(), "@[reftype(\"ref\")@] Int32");
}

TEST(TypesTest, PassesThroughNamedAndTemplateTypes) {
    EXPECT_EQ(trustTypeOf("std::vector<int>").value(), "std::vector<int>");
    EXPECT_EQ(trustTypeOf("ns::Widget").value(), "ns::Widget");
    EXPECT_EQ(trustTypeOf("Outer<T>::value_type").value(), "Outer<T>::value_type");
    EXPECT_EQ(trustTypeOf("typename T::value_type").value(), "T::value_type");
    EXPECT_EQ(trustTypeOf("::ns::Widget").value(), "ns::Widget");
}

TEST(TypesTest, RejectsUnmappableType) {
    EXPECT_FALSE(trustTypeOf("").has_value());
    EXPECT_FALSE(trustTypeOf("int&&[]").has_value());
    EXPECT_FALSE(trustTypeOf("1invalid").has_value());
}

TEST(EntityKeyTest, DistinguishesOverloadsBySignature) {
    Entity first;
    first.m_kind = EntityKind::Function;
    first.m_cpp_qualified_name = "ns::f";
    first.m_signature = "ns::f(int)";
    Entity second = first;
    second.m_signature = "ns::f(double)";
    EXPECT_NE(entityKey(first), entityKey(second));
}

TEST(MergeTest, DetectsRangeAcrossAllStandards) {
    Fragment fragment;
    fragment.m_standard = standard(11);
    Entity entity;
    entity.m_kind = EntityKind::Typedef;
    entity.m_cpp_qualified_name = "ns::Handle";
    entity.m_trust_name = "ns::Handle";
    entity.m_signature = "ns::Handle";
    entity.m_trust_underlying_type = "UInt64";
    fragment.m_entities.push_back(entity);

    std::vector<Fragment> fragments;
    for (const CppStandard& value : allStandards()) {
        Fragment copy = fragment;
        copy.m_standard = value;
        fragments.push_back(copy);
    }

    const MergeResult merged = mergeFragments(fragments, {"mylib.hpp"}, "trust_mylib", {}, allStandards(), {{"mylib.hpp", allStandards()}});
    ASSERT_TRUE(merged.ok);
    ASSERT_EQ(merged.module.m_entities.size(), 1U);
    EXPECT_TRUE(coversAll(merged.module.m_entities.front().m_range, allStandards()));
}

TEST(MergeTest, KeepsUpperBoundForRemovedEntity) {
    std::vector<Fragment> fragments;
    for (const int year : {11, 14, 17}) {
        Fragment fragment;
        fragment.m_standard = standard(year);
        Entity entity;
        entity.m_kind = EntityKind::Typedef;
        entity.m_cpp_qualified_name = "ns::Old";
        entity.m_trust_name = "ns::Old";
        entity.m_signature = "ns::Old";
        entity.m_trust_underlying_type = "Int32";
        fragment.m_entities.push_back(entity);
        fragments.push_back(fragment);
    }
    const MergeResult merged = mergeFragments(fragments, {"mylib.hpp"}, "trust_mylib", {}, allStandards(), {{"mylib.hpp", allStandards()}});
    ASSERT_TRUE(merged.ok);
    ASSERT_EQ(merged.module.m_entities.size(), 1U);
    const StandardRange& range = merged.module.m_entities.front().m_range;
    EXPECT_EQ(range.first.year, 11);
    ASSERT_TRUE(range.last.has_value());
    EXPECT_EQ(range.last->year, 20);
}

TEST(MergeTest, RejectsNonContiguousVisibility) {
    std::vector<Fragment> fragments;
    for (const int year : {11, 20}) {
        Fragment fragment;
        fragment.m_standard = standard(year);
        Entity entity;
        entity.m_kind = EntityKind::Typedef;
        entity.m_cpp_qualified_name = "ns::Gap";
        entity.m_trust_name = "ns::Gap";
        entity.m_signature = "ns::Gap";
        entity.m_trust_underlying_type = "Int32";
        fragment.m_entities.push_back(entity);
        fragments.push_back(fragment);
    }
    const MergeResult merged = mergeFragments(fragments, {"mylib.hpp"}, "trust_mylib", {}, allStandards(), {{"mylib.hpp", allStandards()}});
    EXPECT_FALSE(merged.ok);
}

TEST(EmitTest, EmitsNativeClassBindingForm) {
    ImportModule module;
    module.m_header_paths = {"mylib.hpp"};
    module.m_module_path = "trust_mylib";
    module.m_requested_standards = allStandards();

    Entity entity;
    entity.m_kind = EntityKind::Class;
    entity.m_cpp_qualified_name = "mylib::Widget";
    entity.m_trust_name = "mylib::Widget";
    entity.m_signature = "mylib::Widget{}";
    entity.m_range.first = standard(11);
    MemberDecl method;
    method.m_kind = MemberDecl::Kind::Method;
    method.m_name = "size";
    method.m_plain_name = "size";
    method.m_trust_type = "Int32";
    method.m_is_const = true;
    entity.m_members.push_back(method);
    requireMainHeader(entity);
    module.m_entities.push_back(entity);

    const std::string text = emitModule(module, EmitOptions{});
    EXPECT_NE(text.find("\\trust_mylib;"), std::string::npos);
    EXPECT_NE(text.find("@[include(\"mylib.hpp\")@]"), std::string::npos);
    EXPECT_NE(text.find("mylib::Widget ::- %mylib::Widget {"), std::string::npos);
    EXPECT_NE(text.find(".size^(): Int32 := ...;"), std::string::npos);
    EXPECT_EQ(text.find("cpp_std"), std::string::npos);
}

TEST(EmitTest, EmitsCppStdOnlyForPartialCoverage) {
    ImportModule module;
    module.m_header_paths = {"mylib.hpp"};
    module.m_module_path = "trust_mylib";
    module.m_requested_standards = allStandards();

    Entity entity;
    entity.m_kind = EntityKind::Typedef;
    entity.m_cpp_qualified_name = "mylib::Handle";
    entity.m_trust_name = "mylib::Handle";
    entity.m_signature = "mylib::Handle";
    entity.m_trust_underlying_type = "UInt64";
    entity.m_range.first = standard(20);
    requireMainHeader(entity);
    module.m_entities.push_back(entity);

    const std::string text = emitModule(module, EmitOptions{});
    EXPECT_NE(text.find("@[cpp_std(\"c++20\")@]"), std::string::npos);

    EmitOptions full;
    full.m_emit_full_ranges = true;
    entity.m_range.first = standard(11);
    module.m_entities.front() = entity;
    const std::string textAll = emitModule(module, full);
    EXPECT_NE(textAll.find("@[cpp_std(\"c++11\")@]"), std::string::npos);
}

TEST(EmitTest, EmitsStdlibLoadForStringFamily) {
    ImportModule module;
    module.m_header_paths = {"mylib.hpp"};
    module.m_module_path = "trust_mylib";
    module.m_requested_standards = allStandards();

    Entity entity;
    entity.m_kind = EntityKind::Function;
    entity.m_cpp_qualified_name = "mylib::rename";
    entity.m_trust_name = "mylib::rename";
    entity.m_signature = "mylib::rename()";
    entity.m_trust_return_type = "Void";
    entity.m_range.first = standard(11);
    ParamDecl param;
    param.m_name = "title";
    param.m_trust_type = "StrChar";
    entity.m_params.push_back(param);
    requireMainHeader(entity);
    module.m_entities.push_back(entity);

    const std::string text = emitModule(module, EmitOptions{});
    EXPECT_NE(text.find("\\std();"), std::string::npos);

    // Без строковых типов загрузка стандартной библиотеки не нужна.
    ImportModule plain;
    plain.m_header_paths = {"mylib.hpp"};
    plain.m_module_path = "trust_mylib";
    plain.m_requested_standards = allStandards();
    Entity scalar;
    scalar.m_kind = EntityKind::Function;
    scalar.m_cpp_qualified_name = "mylib::count";
    scalar.m_trust_name = "mylib::count";
    scalar.m_signature = "mylib::count()";
    scalar.m_trust_return_type = "Int32";
    scalar.m_range.first = standard(11);
    plain.m_entities.push_back(scalar);
    EXPECT_EQ(emitModule(plain, EmitOptions{}).find("\\std();"), std::string::npos);
}

TEST(EmitTest, EmitsDeterministicOutput) {
    ImportModule module;
    module.m_header_paths = {"mylib.hpp"};
    module.m_module_path = "trust_mylib";
    module.m_requested_standards = allStandards();

    Entity second;
    second.m_kind = EntityKind::Function;
    second.m_cpp_qualified_name = "mylib::zeta";
    second.m_trust_name = "mylib::zeta";
    second.m_signature = "mylib::zeta()";
    second.m_trust_return_type = "Int32";
    second.m_range.first = standard(11);
    module.m_entities.push_back(second);

    Entity first;
    first.m_kind = EntityKind::Function;
    first.m_cpp_qualified_name = "mylib::alpha";
    first.m_trust_name = "mylib::alpha";
    first.m_signature = "mylib::alpha()";
    first.m_trust_return_type = "Int32";
    first.m_range.first = standard(11);
    module.m_entities.push_back(first);

    const std::string text = emitModule(module, EmitOptions{});
    const std::size_t alpha = text.find("mylib::alpha");
    const std::size_t zeta = text.find("mylib::zeta");
    ASSERT_NE(alpha, std::string::npos);
    ASSERT_NE(zeta, std::string::npos);
    EXPECT_LT(alpha, zeta);
    EXPECT_EQ(text, emitModule(module, EmitOptions{}));
}

TEST(AttributesTest, CatalogIncludesEveryTrustLangBuiltinAttribute) {
    const std::string text = attributeCatalogText();
    for (const trust::BuiltinAttrRule& rule : trust::builtinAttrRules()) {
        const std::string needle = "  " + std::string(rule.m_name) + " [";
        EXPECT_NE(text.find(needle), std::string::npos) << "missing builtin attribute in catalog: " << rule.m_name;
    }
}

TEST(AttributesTest, ConvertsVirtualContractOnNativeMethodOnly) {
    CppAttribute virtual_attribute;
    virtual_attribute.m_kind = CppAttributeKind::Virtual;
    virtual_attribute.m_name = "virtual";
    const AttributeDecision supported = decideAttribute(virtual_attribute, AttributeCarrier::NativeClassMethod);
    EXPECT_EQ(supported.m_support, AttributeSupport::Supported);
    EXPECT_EQ(supported.m_trust_attribute, "virtual");

    const AttributeDecision wrong_carrier = decideAttribute(virtual_attribute, AttributeCarrier::NativeEntity);
    EXPECT_EQ(wrong_carrier.m_support, AttributeSupport::NotAllowedOnNative);
    EXPECT_FALSE(wrong_carrier.m_reason.empty());
}

TEST(AttributesTest, ReportsEveryKnownUnsupportedAttribute) {
    const std::vector<CppAttributeKind> unsupported = {
        CppAttributeKind::NoDiscard,     CppAttributeKind::Deprecated,  CppAttributeKind::MaybeUnused, CppAttributeKind::NoUniqueAddress,
        CppAttributeKind::NoReturn,      CppAttributeKind::NoExcept,    CppAttributeKind::Override,    CppAttributeKind::Final,
        CppAttributeKind::AlwaysInline,  CppAttributeKind::NoInline,    CppAttributeKind::Flatten,     CppAttributeKind::Hot,
        CppAttributeKind::Cold,          CppAttributeKind::Used,        CppAttributeKind::Unused,      CppAttributeKind::Visibility,
        CppAttributeKind::Aligned,       CppAttributeKind::Packed,      CppAttributeKind::Section,     CppAttributeKind::Likely,
        CppAttributeKind::Unlikely,      CppAttributeKind::Fallthrough, CppAttributeKind::Assume,      CppAttributeKind::CarriesDependency,
        CppAttributeKind::Indeterminate, CppAttributeKind::Other,
    };
    for (const CppAttributeKind kind : unsupported) {
        CppAttribute attribute;
        attribute.m_kind = kind;
        attribute.m_name = "test";
        const AttributeDecision decision = decideAttribute(attribute, AttributeCarrier::NativeClassMethod);
        EXPECT_NE(decision.m_support, AttributeSupport::Supported);
        EXPECT_FALSE(decision.m_reason.empty());
        EXPECT_FALSE(decision.m_trust_attribute.empty() && decision.m_support == AttributeSupport::Supported);
    }
}

TEST(AttributesTest, PreservesReasonCategories) {
    CppAttribute deprecated;
    deprecated.m_kind = CppAttributeKind::Deprecated;
    EXPECT_EQ(decideAttribute(deprecated, AttributeCarrier::NativeEntity).m_support, AttributeSupport::NotAllowedOnNative);
    CppAttribute fallthrough;
    fallthrough.m_kind = CppAttributeKind::Fallthrough;
    EXPECT_EQ(decideAttribute(fallthrough, AttributeCarrier::NativeEntity).m_support, AttributeSupport::NoTrustEquivalent);
    CppAttribute unknown;
    unknown.m_kind = CppAttributeKind::Other;
    unknown.m_name = "vendor::magic";
    EXPECT_EQ(decideAttribute(unknown, AttributeCarrier::NativeEntity).m_support, AttributeSupport::Unknown);
}

TEST(AttributesTest, CatalogListsSupportedAndUnsupportedEntryPoints) {
    const std::string text = attributeCatalogText();
    EXPECT_NE(text.find("virtual -> @[virtual]"), std::string::npos);
    EXPECT_NE(text.find("nodiscard"), std::string::npos);
    EXPECT_NE(text.find("no TrustLang equivalent"), std::string::npos);
    EXPECT_NE(text.find("unknown"), std::string::npos);
}

TEST(EmitTest, EmitsIncludeWindowAndConvertedVirtualAttribute) {
    ImportModule module;
    module.m_header_paths = {"mylib.hpp"};
    module.m_module_path = "trust_mylib";
    module.m_requested_standards = allStandards();

    Entity entity;
    entity.m_kind = EntityKind::Class;
    entity.m_cpp_qualified_name = "mylib::Widget";
    entity.m_trust_name = "mylib::Widget";
    entity.m_signature = "mylib::Widget{}";
    entity.m_range = fullRange();
    entity.m_required_headers.push_back(HeaderRequirement{"mylib.hpp", fullRange()});
    MemberDecl method;
    method.m_kind = MemberDecl::Kind::Method;
    method.m_name = "run";
    method.m_plain_name = "run";
    method.m_trust_type = "Int32";
    method.m_range = fullRange();
    method.m_attributes.push_back(TrustAttribute{"virtual"});
    entity.m_members.push_back(method);
    module.m_entities.push_back(entity);

    const std::string text = emitModule(module, EmitOptions{});
    EXPECT_NE(text.find("@[virtual@] .run(): Int32 := ...;"), std::string::npos);
}

TEST(EmitTest, EmitsHeaderStandardWindowAndAvoidsDuplicateCppStd) {
    ImportModule module;
    module.m_header_paths = {"mylib.hpp"};
    module.m_module_path = "trust_mylib";
    module.m_requested_standards = allStandards();

    StandardRange from20;
    from20.first = standard(20);
    Entity entity;
    entity.m_kind = EntityKind::Typedef;
    entity.m_cpp_qualified_name = "mylib::Handle";
    entity.m_trust_name = "mylib::Handle";
    entity.m_signature = "mylib::Handle";
    entity.m_trust_underlying_type = "UInt64";
    entity.m_range = from20;
    entity.m_required_headers.push_back(HeaderRequirement{"mylib.hpp", from20});
    module.m_entities.push_back(entity);

    const std::string text = emitModule(module, EmitOptions{});
    EXPECT_NE(text.find("@[include(\"mylib.hpp\", \"c++20\")@]"), std::string::npos);
    EXPECT_EQ(text.find("@[cpp_std"), std::string::npos);
}

TEST(EmitTest, EmitsRequiredHeadersInDeclaredOrderWithoutDuplicates) {
    ImportModule module;
    module.m_header_paths = {"a.hpp", "b.hpp"};
    module.m_module_path = "trust_ab";
    module.m_requested_standards = allStandards();

    Entity entity;
    entity.m_kind = EntityKind::Function;
    entity.m_cpp_qualified_name = "ns::f";
    entity.m_trust_name = "ns::f";
    entity.m_signature = "ns::f()";
    entity.m_trust_return_type = "Int32";
    entity.m_range = fullRange();
    entity.m_required_headers.push_back(HeaderRequirement{"a.hpp", fullRange()});
    entity.m_required_headers.push_back(HeaderRequirement{"b.hpp", fullRange()});
    module.m_entities.push_back(entity);

    const std::string text = emitModule(module, EmitOptions{});
    const std::size_t first = text.find("@[include(\"a.hpp\")@]");
    const std::size_t second = text.find("@[include(\"b.hpp\")@]");
    ASSERT_NE(first, std::string::npos);
    ASSERT_NE(second, std::string::npos);
    EXPECT_LT(first, second);
}

TEST(MergeTest, ReportsDifferentAttributesAcrossStandards) {
    std::vector<Fragment> fragments;
    for (const int year : {11, 14}) {
        Fragment fragment;
        fragment.m_standard = standard(year);
        Entity entity;
        entity.m_kind = EntityKind::Class;
        entity.m_cpp_qualified_name = "ns::C";
        entity.m_trust_name = "ns::C";
        entity.m_signature = "ns::C{}";
        entity.m_required_headers.push_back(HeaderRequirement{"mylib.hpp", fullRange()});
        MemberDecl member;
        member.m_kind = MemberDecl::Kind::Method;
        member.m_name = "f";
        member.m_plain_name = "f";
        member.m_trust_type = "Int32";
        if (year == 14) {
            member.m_attributes.push_back(TrustAttribute{"virtual"});
        }
        entity.m_members.push_back(member);
        fragment.m_entities.push_back(entity);
        fragments.push_back(fragment);
    }
    const MergeResult merged = mergeFragments(fragments, {"mylib.hpp"}, "trust_mylib", {}, allStandards(), {{"mylib.hpp", allStandards()}});
    EXPECT_FALSE(merged.ok);
}

TEST(MergeTest, DeduplicatesAttributeFindingsAcrossStandards) {
    std::vector<Fragment> fragments;
    for (const int year : {11, 14}) {
        Fragment fragment;
        fragment.m_standard = standard(year);
        fragment.m_findings.push_back(AttributeFinding{"mylib.hpp", 3, 5, "ns::f", "nodiscard", "not allowed on native"});
        fragments.push_back(fragment);
    }
    const MergeResult merged = mergeFragments(fragments, {"mylib.hpp"}, "trust_mylib", {}, allStandards(), {{"mylib.hpp", allStandards()}});
    ASSERT_TRUE(merged.ok);
    ASSERT_EQ(merged.m_findings.size(), 1U);
    EXPECT_EQ(merged.m_findings.front().m_attribute, "nodiscard");
}

TEST(StandardsTest, ReportsCatalogAndWindowSemantics) {
    const std::string text = standardsCatalogText();
    for (const CppStandard& standard_value : allStandards()) {
        EXPECT_NE(text.find(standard_value.name()), std::string::npos);
    }
    EXPECT_NE(text.find("half-open"), std::string::npos);
}

} // namespace
} // namespace trust_import