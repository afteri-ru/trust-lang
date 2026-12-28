// test/unit/types/type_method_test.cpp
// Юнит-тесты нативных методов на встроенных типах (MethodTable::addMethod/findMethodInfo):
// C-строка = указатель на Char/WChar, метод std::string.c_str() и односторонний поиск.

#include "support/builtin_src_methods_test_util.hpp"
#include "support/test_decl_ids.hpp"
#include "support/cpp_facts_test_util.hpp"
#include "types/type_system.hpp"
#include "types/call/method_signatures.hpp"
#include "types/names.hpp"
#include "utils/strings.hpp"
#include "session/context.hpp"
#include "transpiler/type/cpp_type_renderer.hpp"
#include "gtest/gtest.h"

#include <memory>
#include <stdexcept>
#include <algorithm>

namespace trust {
namespace {

class TypeMethodFixture : public ::testing::Test {
  protected:
    void SetUp() override {
        m_types = std::make_unique<TypeSystem>(m_ctx.diag(), m_ctx.opts());
        m_ctx.setTypes(m_types.get());
        test::installTargetFacts(m_ctx, m_target);
        // Тестовое зеркало `.src`-API (в бою его регистрирует анализатор `=`-тела).
        test::installBuiltinSrcMethods(*m_types);
    }
    Context m_ctx;
    std::unique_ptr<TypeSystem> m_types;
    TargetContract m_target;
};

// Единственная сигнатура метода по имени (встроенные методы не перегружены).
static TypeId effectiveFirstSig(TypeSystem& reg, TypeId type, const MethodRef& method) {
    const std::vector<TypeId> sigs = effectiveMethodSignatures(reg, type, method);
    return sigs.empty() ? INVALID_TYPE_ID : sigs.front();
}

static TypeId findMethodSig(TypeSystem& reg, TypeId type, std::string_view name) {
    const auto m = reg.read().methods().findMethodInfo(type, name);
    if (!m) {
        return INVALID_TYPE_ID;
    }
    // Строковые семейства: методы объявлены на абстрактном `:std::basic_string` с типовым параметром Elem —
    // сигнатура для конкретного семейства получается подстановкой (effectiveMethodSignatures).
    return reg.read().store().isStringType(type) ? effectiveFirstSig(reg, type, *m) : m->entries.front().signature;
}

// C-строка: единое представление `ptr<const Char>` / `ptr<const WChar>` (без отдельного типа).
static TypeId cStringOf(TypeSystem& reg, std::string_view elementName) {
    return reg.interner().applyRefType(reg.read().getType(elementName), RefType::kPtr, /*pointeeConst=*/true);
}

TEST_F(TypeMethodFixture, CharAndWCharAreRealBuiltins) {
    TypeSystem& reg = *m_types;
    const TypeId chr = reg.read().getType("Char");
    const TypeId wch = reg.read().getType("WChar");
    ASSERT_NE(chr, INVALID_TYPE_ID);
    ASSERT_NE(wch, INVALID_TYPE_ID);
    EXPECT_EQ(CppTypeRenderer(reg.read(), test::cppFactsViewOf(m_ctx)).render(chr).value(), "char");
    EXPECT_EQ(CppTypeRenderer(reg.read(), test::cppFactsViewOf(m_ctx)).render(wch).value(), "wchar_t");
    // Char/WChar — самостоятельные типы, не алиасы Int8/Int32.
    EXPECT_NE(chr, reg.read().getType("Int8"));
    EXPECT_NE(wch, reg.read().getType("Int32"));
    // C-строка — производный указатель, не зарегистрированный тип.
    const TypeId cstr = cStringOf(reg, "Char");
    const TypeId wcstr = cStringOf(reg, "WChar");
    EXPECT_EQ(CppTypeRenderer(reg.read(), test::cppFactsViewOf(m_ctx)).render(cstr).value(), "const char*");
    EXPECT_EQ(CppTypeRenderer(reg.read(), test::cppFactsViewOf(m_ctx)).render(wcstr).value(), "const wchar_t*");
}

TEST_F(TypeMethodFixture, StrCharHasCStrMethod) {
    TypeSystem& reg = *m_types;
    const TypeId strChar = reg.read().getType("std::string");
    const TypeId cstr = cStringOf(reg, "Char");
    ASSERT_NE(strChar, INVALID_TYPE_ID);

    // Обычное имя находит нативный метод (ОДНА СТОРОНА). Метод - функциональный тип.
    const auto info = reg.read().methods().findMethodInfo(strChar, "c_str");
    ASSERT_TRUE(info.has_value());
    EXPECT_TRUE(info->key.isConst); // c_str^ — const-метод (C++)
    const TypeId m = effectiveFirstSig(reg, strChar, *info);
    ASSERT_NE(m, INVALID_TYPE_ID);
    const auto* fd = reg.read().store().getTypeDataAs<FunctionTypeData>(m);
    ASSERT_NE(fd, nullptr);
    EXPECT_EQ(fd->returnType, cstr);
    EXPECT_TRUE(fd->paramTypes.empty());

    // Метод ищется ТОЛЬКО по trust-имени (нативное имя — биндинг, не spelling).

    // Несуществующий метод - INVALID_TYPE_ID.
    EXPECT_EQ(findMethodSig(reg, strChar, "nope"), INVALID_TYPE_ID);
}

TEST_F(TypeMethodFixture, StrWCharHasCStrAndDataMethods) {
    TypeSystem& reg = *m_types;
    const TypeId strWide = reg.read().getType("std::wstring");
    const TypeId wcstr = cStringOf(reg, "WChar");
    ASSERT_NE(strWide, INVALID_TYPE_ID);

    for (std::string_view name : {"c_str", "data"}) {
        const auto info = reg.read().methods().findMethodInfo(strWide, name);
        ASSERT_TRUE(info.has_value()) << name;
        EXPECT_TRUE(info->key.isConst) << name;
        const auto* fd = reg.read().store().getTypeDataAs<FunctionTypeData>(effectiveFirstSig(reg, strWide, *info));
        ASSERT_NE(fd, nullptr) << name;
        EXPECT_EQ(fd->returnType, wcstr) << name;
        EXPECT_TRUE(fd->paramTypes.empty()) << name;
    }
    EXPECT_EQ(findMethodSig(reg, strWide, "data"), findMethodSig(reg, strWide, "c_str"));
}

TEST_F(TypeMethodFixture, StrCharStringMethods) {
    TypeSystem& reg = *m_types;
    const TypeId strChar = reg.read().getType("std::string");
    const TypeId u64 = reg.read().getType("UInt64");
    const TypeId bo = reg.read().getType("Bool");
    const TypeId cstr = cStringOf(reg, "Char");
    ASSERT_NE(strChar, INVALID_TYPE_ID);

    // size()/length() → UInt64 (размер std::string). `length` — ВТОРОЕ ИМЯ `size`
    // (та же нативная привязка `%size`, отдельной реализации нет).
    const auto* sz = reg.read().store().getTypeDataAs<FunctionTypeData>(findMethodSig(reg, strChar, "size"));
    const auto* len = reg.read().store().getTypeDataAs<FunctionTypeData>(findMethodSig(reg, strChar, "length"));
    ASSERT_NE(sz, nullptr);
    ASSERT_NE(len, nullptr);
    EXPECT_EQ(findMethodSig(reg, strChar, "size"), findMethodSig(reg, strChar, "length"));
    EXPECT_EQ(reg.read().methods().findMethodInfo(strChar, "length")->key.name, "length");
    EXPECT_EQ(sz->returnType, u64);
    EXPECT_EQ(len->returnType, u64);

    // empty() → Bool.
    const auto* em = reg.read().store().getTypeDataAs<FunctionTypeData>(findMethodSig(reg, strChar, "empty"));
    ASSERT_NE(em, nullptr);
    EXPECT_EQ(em->returnType, bo);

    // data() → pointer to Char (const char*).
    const auto* dt = reg.read().store().getTypeDataAs<FunctionTypeData>(findMethodSig(reg, strChar, "data"));
    ASSERT_NE(dt, nullptr);
    EXPECT_EQ(dt->returnType, cstr);
    EXPECT_EQ(findMethodSig(reg, strChar, "data"), findMethodSig(reg, strChar, "c_str"));
}

TEST_F(TypeMethodFixture, AllStringFamiliesLengthIsSecondNameOfSize) {
    TypeSystem& reg = *m_types;
    // `length` — второе имя `size` у ВСЕХ строковых семейств (одна сигнатура, разные ключи).
    for (const std::string_view name : {"std::string", "std::u8string", "std::u16string", "std::u32string", "std::wstring"}) {
        const TypeId str = reg.read().getType(name);
        ASSERT_NE(str, INVALID_TYPE_ID) << name;
        const auto size = reg.read().methods().findMethodInfo(str, "size");
        const auto length = reg.read().methods().findMethodInfo(str, "length");
        ASSERT_TRUE(size.has_value()) << name;
        ASSERT_TRUE(length.has_value()) << name;
        EXPECT_EQ(length->key.name, "length") << name;
        EXPECT_EQ(size->key.name, "size") << name;
        EXPECT_EQ(effectiveFirstSig(reg, str, *length), effectiveFirstSig(reg, str, *size)) << name;
    }
    // TChar-строка — безымянный канонический инстанс; те же методы шаблона.
    const TypeId tcharStr = reg.read().store().tcharStringType();
    ASSERT_NE(tcharStr, INVALID_TYPE_ID);
    EXPECT_TRUE(reg.read().methods().findMethodInfo(tcharStr, "size").has_value());
    EXPECT_TRUE(reg.read().methods().findMethodInfo(tcharStr, "length").has_value());
}

// Каждое строковое семейство — структурный инстанс `std::basic_string<Elem>` с элементом своей группы kChars:
// `isStringType` + `stringElementType` (владельцы факта). Это опора встроенной индексации `s[i]`.
TEST_F(TypeMethodFixture, StringFamiliesHaveElementType) {
    TypeSystem& reg = *m_types;
    const std::pair<std::string_view, std::string_view> families[] = {
        {"std::string", "Char"}, {"std::u8string", "Char8"}, {"std::u16string", "Char16"}, {"std::u32string", "Char32"}, {"std::wstring", "WChar"},
    };
    for (const auto& [strName, elemName] : families) {
        const TypeId str = reg.read().getType(strName);
        ASSERT_NE(str, INVALID_TYPE_ID) << strName;
        EXPECT_TRUE(reg.read().store().isStringType(str)) << strName;
        EXPECT_EQ(reg.read().store().stringElementType(str), reg.read().getType(elemName)) << strName;
    }
    // TChar-строка — канонический безымянный инстанс (без имени-обёртки).
    const TypeId tcharStr = reg.read().store().tcharStringType();
    ASSERT_NE(tcharStr, INVALID_TYPE_ID);
    EXPECT_TRUE(reg.read().store().isStringType(tcharStr));
    EXPECT_EQ(reg.read().store().stringElementType(tcharStr), reg.read().getType("TChar"));
    // Не-строка: не является string-типом, элемента нет.
    const TypeId notString = reg.read().getType("Int32");
    ASSERT_NE(notString, INVALID_TYPE_ID);
    EXPECT_FALSE(reg.read().store().isStringType(notString));
    EXPECT_EQ(reg.read().store().stringElementType(notString), INVALID_TYPE_ID);
}

// Инвариант «одна форма имени»: повторная регистрация метода в любой из двух форм - ошибка.
// Метод `c_str^` объявлен `.src`-реализацией (overlay); `addMethod` пишет только пользовательские
// типы, поэтому вызов для builtin обязан упасть.
TEST_F(TypeMethodFixture, AddMethodRejectsBuiltinRegistration) {
    TypeSystem& reg = *m_types;
    const TypeId strChar = reg.read().getType("std::string");
    const TypeId cstr = cStringOf(reg, "Char");
    // "c_str^" объявлен `string.src` (overlay встроенного `:std::basic_string`) → повторная регистрация
    // через `addMethod` (пользовательский путь) обязана упасть.
    EXPECT_THROW(reg.methods().addMethod(strChar, "c_str^", reg.interner().getOrCreateFunctionType(cstr, {}), test::nextTestCallableId(), {}, {}, {},
                                         Visibility::Public),
                 std::runtime_error);
}

TEST_F(TypeMethodFixture, AddMethodRejectsExactDuplicate) {
    TypeSystem& reg = *m_types;
    const TypeId strChar = reg.read().getType("std::string");
    const TypeId cstr = cStringOf(reg, "Char");
    // Повторная регистрация того же "c_str^" - ошибка.
    EXPECT_THROW(reg.methods().addMethod(strChar, "c_str^", reg.interner().getOrCreateFunctionType(cstr, {}), test::nextTestCallableId(), {}, {}, {},
                                         Visibility::Public),
                 std::runtime_error);
}

// Универсальный диапазон `:Range` получает методы из `range.src` (trust::Range<Elem>):
// count()/size() → UInt64 (C++ std::size_t), empty() → Bool; `length` — второе имя `count`.
// Единый путь перечисления членов (`MethodTable::methodKeysOf`/`memberKeysOf`) зеркалит
// `findMethodInfo`: для строкового ИНСТАНСА видны методы абстрактного `:std::basic_string` (fallback), overlay
// `.src` участвует наравне с ядровым контрактом.
TEST_F(TypeMethodFixture, MemberKeysOfStringsIncludeImplementationOverlay) {
    TypeSystem& reg = *m_types;
    const TypeId strChar = reg.read().getType("std::string");
    const TypeId strId = reg.read().getType(type::BasicString);
    const TypeId u64 = reg.read().getType("UInt64");
    ASSERT_NE(strChar, INVALID_TYPE_ID);
    ASSERT_NE(strId, INVALID_TYPE_ID);

    const auto hasKey = [](const std::vector<MethodKey>& keys, std::string_view name) {
        return std::any_of(keys.begin(), keys.end(), [&](const MethodKey& key) { return key.name == name; });
    };

    const std::vector<MethodKey> core = reg.methods().methodKeysOf(strChar);
    EXPECT_TRUE(hasKey(core, "size"));
    EXPECT_TRUE(hasKey(core, "c_str"));
    EXPECT_TRUE(hasKey(core, "length")) << "length is a second method name in the implementation overlay";

    const std::vector<MethodKey> withAliases = reg.methods().memberKeysOf(strChar);
    EXPECT_TRUE(hasKey(withAliases, "length"));
    EXPECT_TRUE(hasKey(withAliases, "size"));

    // Overlay: метод, объявленный `.src`-реализацией (`string.src`: capacity^()).
    reg.methods().addBuiltinMethod(strId, methodKeyFromSpelling("capacity^"), reg.interner().getOrCreateFunctionType(u64, {}), {}, test::nextTestCallableId());
    const std::vector<MethodKey> withOverlay = reg.methods().memberKeysOf(strChar);
    EXPECT_TRUE(hasKey(withOverlay, "capacity"));
}

TEST_F(TypeMethodFixture, RangeHasBuiltinMethods) {
    TypeSystem& reg = *m_types;
    const TypeId range = reg.read().getType("Range");
    const TypeId uint64 = reg.read().getType("UInt64");
    ASSERT_NE(range, INVALID_TYPE_ID);

    const auto count = reg.read().methods().findMethodInfo(range, "count");
    ASSERT_TRUE(count.has_value());
    EXPECT_EQ(count->entries.front().signature, findMethodSig(reg, range, "count"));
    EXPECT_EQ(count->key.name, "count");
    EXPECT_FALSE(count->isNative);   // интерфейс без C++-имени
    EXPECT_TRUE(count->key.isConst); // count^
    const auto* fd = reg.read().store().getTypeDataAs<FunctionTypeData>(count->entries.front().signature);
    ASSERT_NE(fd, nullptr);
    EXPECT_EQ(fd->returnType, uint64);
    EXPECT_TRUE(fd->paramTypes.empty());

    // Второе имя: trust `length` — тот же C++-член (`%count`), отдельная запись с тем же типом.
    const auto length = reg.read().methods().findMethodInfo(range, "length");
    ASSERT_TRUE(length.has_value());
    EXPECT_EQ(length->key.name, "length");
    EXPECT_EQ(length->entries.front().signature, count->entries.front().signature);

    // size() - собственное нативное имя.
    const auto size = reg.read().methods().findMethodInfo(range, "size");
    ASSERT_TRUE(size.has_value());
    EXPECT_EQ(size->key.name, "size");

    // Несуществующий метод.
    EXPECT_FALSE(reg.read().methods().findMethodInfo(range, "nope").has_value());
}

// Регистрация const ('^') и не-const методов с ОДИНАКОВЫМИ аргументами (перегрузки по
// константности) допустима; точный дубль (та же константность + имя) - ошибка EXPECT.
TEST_F(TypeMethodFixture, AddMethodConstNonConstOverloads) {
    TypeSystem& reg = *m_types;
    const TypeId base = reg.read().getType("Int64");
    // Пользовательский (не-алиас) тип: enum имеет собственный дескриптор (не канонизируется в базовый).
    const TypeId t = reg.registrar().registerEnumType("MyType", base, std::vector<EnumMemberData>{{"A", "0"}});
    ASSERT_NE(t, INVALID_TYPE_ID);
    const TypeId sig = reg.interner().getOrCreateFunctionType(base, {});
    reg.methods().addMethod(t, "get^", sig, test::nextTestCallableId(), {}, {}, {}, Visibility::Public); // const-перегрузка
    reg.methods().addMethod(t, "get", sig, test::nextTestCallableId(), {}, {}, {}, Visibility::Public);  // не-const перегрузка - допустима
    const auto info = reg.read().methods().findMethodInfo(t, "get");
    ASSERT_TRUE(info.has_value());
    EXPECT_EQ(info->key.name, "get");
    EXPECT_EQ(info->entries.front().signature, sig);
    // Точный дубль (та же константность) - ошибка.
    EXPECT_THROW(reg.methods().addMethod(t, "get^", sig, test::nextTestCallableId(), {}, {}, {}, Visibility::Public), std::runtime_error);
}

// Параметризованный Range<Elem> (C++-модель шаблонов): структурный тип, интернируемый по
// элементному типу; методы объявлены на абстрактном :Range с типовым параметром T и
// подставляются (T→Elem) в instantiateNativeTemplateMethod → точные сигнатуры.
TEST_F(TypeMethodFixture, RangeParametricSubstitution) {
    TypeSystem& reg = *m_types;
    const TypeId int64 = reg.read().getType("Int64");
    const TypeId uint64 = reg.read().getType("UInt64");
    const TypeId rational = reg.read().getType("Rational");
    const TypeId ri = reg.interner().getOrCreateRangeType(int64);
    const TypeId rr = reg.interner().getOrCreateRangeType(rational);
    EXPECT_TRUE(reg.read().store().isRangeType(ri));
    EXPECT_TRUE(reg.read().store().isRangeType(rr));
    EXPECT_NE(ri, rr); // Range<Int64> и Range<Rational> - разные типы
    EXPECT_EQ(reg.read().store().rangeElementType(ri), int64);
    EXPECT_EQ(reg.read().store().rangeElementType(rr), rational);
    EXPECT_EQ(reg.interner().getOrCreateRangeType(int64), ri); // интернирование по elementType

    // `at(UInt64) → T`: индекс — C++ size_t; findMethodInfo(Range<Int64>) находит метод на :Range,
    // instantiateNativeTemplateMethod подставляет T→Int64.
    const auto at = reg.read().methods().findMethodInfo(ri, "at");
    ASSERT_TRUE(at.has_value());
    const auto* fd = reg.read().store().getTypeDataAs<FunctionTypeData>(reg.interner().instantiateNativeTemplateMethod(ri, at->entries.front().signature));
    ASSERT_NE(fd, nullptr);
    EXPECT_EQ(fd->returnType, int64); // at(i) → T (элемент), не индекс
    ASSERT_EQ(fd->paramTypes.size(), 1u);
    EXPECT_EQ(fd->paramTypes[0], uint64);

    // start() → T → Int64.
    const auto start = reg.read().methods().findMethodInfo(ri, "start");
    ASSERT_TRUE(start.has_value());
    const auto* sfd = reg.read().store().getTypeDataAs<FunctionTypeData>(reg.interner().instantiateNativeTemplateMethod(ri, start->entries.front().signature));
    ASSERT_NE(sfd, nullptr);
    EXPECT_EQ(sfd->returnType, int64);

    // contains(T) → Bool: параметр T→Int64.
    const auto contains = reg.read().methods().findMethodInfo(ri, "contains");
    ASSERT_TRUE(contains.has_value());
    const auto* cfd =
        reg.read().store().getTypeDataAs<FunctionTypeData>(reg.interner().instantiateNativeTemplateMethod(ri, contains->entries.front().signature));
    ASSERT_NE(cfd, nullptr);
    EXPECT_EQ(cfd->returnType, reg.read().getType("Bool"));
    ASSERT_EQ(cfd->paramTypes.size(), 1u);
    EXPECT_EQ(cfd->paramTypes[0], int64);

    // count() не зависит от элемента → подстановка не меняет сигнатуру (UInt64).
    const auto count = reg.read().methods().findMethodInfo(ri, "count");
    ASSERT_TRUE(count.has_value());
    EXPECT_EQ(reg.interner().instantiateNativeTemplateMethod(ri, count->entries.front().signature), count->entries.front().signature);
}

TEST_F(TypeMethodFixture, BigIntegerHasDisplayMethod) {
    TypeSystem& reg = *m_types;
    const TypeId bigInt = reg.read().getType(type::BigInteger);
    const TypeId strChar = reg.read().getType(type::String);
    const TypeId i64 = reg.read().getType(type::Int64);
    ASSERT_NE(bigInt, INVALID_TYPE_ID);

    // display(L) → std::string, const-МЕТОД ИНТЕРФЕЙСА (ключ "display^"); реализация (%) приходит
    // из stdlib/builtin/rational.src.
    const auto info = reg.read().methods().findMethodInfo(bigInt, "display");
    ASSERT_TRUE(info.has_value());
    EXPECT_EQ(info->key.name, "display");
    EXPECT_FALSE(info->isNative);
    EXPECT_TRUE(info->key.isConst);

    const auto* fd = reg.read().store().getTypeDataAs<FunctionTypeData>(info->entries.front().signature);
    ASSERT_NE(fd, nullptr);
    EXPECT_EQ(fd->returnType, strChar);
    ASSERT_EQ(fd->paramTypes.size(), 1u);
    EXPECT_EQ(fd->paramTypes[0], i64);

    // Обычное имя находит нативный метод (односторонний поиск).
    EXPECT_EQ(findMethodSig(reg, bigInt, "display"), info->entries.front().signature);
}

TEST_F(TypeMethodFixture, RationalHasDisplayMethod) {
    TypeSystem& reg = *m_types;
    const TypeId rational = reg.read().getType(type::Rational);
    const TypeId strChar = reg.read().getType(type::String);
    const TypeId i64 = reg.read().getType(type::Int64);
    ASSERT_NE(rational, INVALID_TYPE_ID);

    // display(L) → std::string, const-МЕТОД ИНТЕРФЕЙСА (ключ "display^"); реализация (%) приходит
    // из stdlib/builtin/rational.src.
    const auto info = reg.read().methods().findMethodInfo(rational, "display");
    ASSERT_TRUE(info.has_value());
    EXPECT_EQ(info->key.name, "display");
    EXPECT_FALSE(info->isNative);
    EXPECT_TRUE(info->key.isConst);

    const auto* fd = reg.read().store().getTypeDataAs<FunctionTypeData>(info->entries.front().signature);
    ASSERT_NE(fd, nullptr);
    EXPECT_EQ(fd->returnType, strChar);
    ASSERT_EQ(fd->paramTypes.size(), 1u);
    EXPECT_EQ(fd->paramTypes[0], i64);
}

TEST_F(TypeMethodFixture, NativeMemberAliasDuplicateIsRejected) {
    // External C++ does not distinguish `using`: a native member declared with an alias and with
    // its base is ONE C++ symbol. Both the pre-check and addMethod must agree (no EXPECT-FAULT).
    TypeSystem& reg = *m_types;
    const TypeId i32 = reg.read().getType(type::Int32);
    const TypeId cls = test::registerNativeClassFacts(reg, m_target, "NativeBox", "native_box", MapperRange{});
    ASSERT_NE(cls, INVALID_TYPE_ID);
    const TypeId alias = reg.registrar().registerType("MyInt", i32);
    ASSERT_NE(alias, INVALID_TYPE_ID);
    reg.methods().addMethod(cls, "f", reg.interner().getOrCreateFunctionType(i32, {i32}), test::nextTestCallableId(), {}, {}, {}, Visibility::Public);
    EXPECT_TRUE(reg.read().methods().hasOwnMethodSignature(cls, "f", reg.interner().getOrCreateFunctionType(i32, {alias})));
    EXPECT_THROW(
        reg.methods().addMethod(cls, "f", reg.interner().getOrCreateFunctionType(i32, {alias}), test::nextTestCallableId(), {}, {}, {}, Visibility::Public),
        std::runtime_error);
}

// Реализация builtin-типа живёт на АБСТРАКТНОМ типе (`:Array`/`:Range`/`:Tensor`), а метод
// вызывается на СТРУКТУРНОМ инстансе (`Array<Int32>`): делегат обязан находиться и для инстанса
// (тот же fallback, что у include/libs). Иначе `:= %member` из .src молча терялся бы.
TEST_F(TypeMethodFixture, ContainerMethodDelegateResolvesOnInstance) {
    TypeSystem& reg = *m_types;
    const TypeId int32 = reg.read().getType(type::Int32);
    const TypeId arrayAbstract = reg.read().getType(type::Array);
    const TypeId rangeAbstract = reg.read().getType(type_category::Range);
    ASSERT_NE(arrayAbstract, INVALID_TYPE_ID);
    ASSERT_NE(rangeAbstract, INVALID_TYPE_ID);

    // Инстансы структурных контейнеров.
    const TypeId array = reg.interner().getOrCreateArrayType(int32, {3});
    const TypeId range = reg.interner().getOrCreateRangeType(int32);
    ASSERT_NE(array, INVALID_TYPE_ID);
    ASSERT_NE(range, INVALID_TYPE_ID);

    m_target.methodDelegates().set(reg.read().store().desugaredTypeId(arrayAbstract), "count", "size");
    m_target.methodDelegates().set(reg.read().store().desugaredTypeId(rangeAbstract), "count", "count");

    const std::string* arrayDelegate = test::methodDelegateOf(reg.read(), m_target, array, "count");
    ASSERT_NE(arrayDelegate, nullptr);
    EXPECT_EQ(*arrayDelegate, "size");
    const std::string* rangeDelegate = test::methodDelegateOf(reg.read(), m_target, range, "count");
    ASSERT_NE(rangeDelegate, nullptr);
    EXPECT_EQ(*rangeDelegate, "count");

    // Не-контейнер: fallback'а нет.
    EXPECT_EQ(test::methodDelegateOf(reg.read(), m_target, int32, "count"), nullptr);
}

} // namespace
} // namespace trust
