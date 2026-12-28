#pragma once

// Тестовое зеркало API встроенных типов, объявляемого в stdlib/builtin/*.src.
// В боевом прогоне эти методы регистрирует анализатор `=`-тела (`addBuiltinMethod`);
// здесь то же делается программно, чтобы юнит-тесты MethodTable работали без загрузки модулей.
// Реальная доставка `.src`-API проверяется lit-пайплайном (e2e), не этими юнит-тестами.

#include "types/names/type_names.hpp"
#include "types/type/ref_type.hpp"
#include "types/type/method_key.hpp"
#include "types/type_system.hpp"
#include "location/decl_id.hpp"
#include "session/context.hpp"

#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace trust {
namespace test {

inline void installBuiltinSrcMethods(TypeSystem& reg, Context* ctx = nullptr) {
    auto& interner = reg.interner();
    const auto ft = [&](TypeId ret, std::vector<TypeId> params = {}) { return interner.getOrCreateFunctionType(ret, std::move(params)); };
    const TypeId u64 = reg.read().getType("UInt64");
    const TypeId i64 = reg.read().getType("Int64");
    const TypeId bo = reg.read().getType("Bool");
    const TypeId tp = reg.read().getType(type_category::TemplateParam);
    const TypeId autoId = reg.read().getType(type_generic::Auto);
    const TypeId dict = reg.read().getType(type::Dict);
    const TypeId strChar = reg.read().getType(type::String);
    // Тестовое зеркало: каждый метод получает синтетическую идентичность ([call.single-entity-and-axes]) и целевой
    // C++-факт имени (кодоген проецирует имя по DeclId, без повторного поиска в MethodTable).
    const auto add = [&](TypeId owner, std::string_view spelling, TypeId sig) {
        const MethodKey key = methodKeyFromSpelling(spelling);
        const std::string discriminator = "\\test-builtin:" + std::string(reg.read().printer().typeNameOf(owner)) + "::" + key.name;
        const DeclId id = syntheticDeclId(declarationOwnerHash(discriminator), "builtin-src");
        if (ctx != nullptr) {
            ctx->declCppFacts().setCppName(id, key.name);
        }
        reg.methods().addBuiltinMethod(owner, key, sig, {}, id);
    };

    // :std::basic_string — <string>: публичный API (для тестов достаточно ядровых членов).
    const TypeId strId = reg.read().getType(type::BasicString);
    const TypeId strElem = interner.getOrCreateTemplateParamType("Elem", strId, /*depth=*/0, /*index=*/0);
    // Зеркало ОБЪЯВЛЕНИЯ `string.src`: `<CharT:Chars, Traits = char_traits<CharT>, Alloc = allocator<CharT>>` —
    // арность и дефолты Traits/Alloc (заполняет единая точка `getOrCreateNativeTemplateType`, не хардкод).
    const TypeId strTraits = interner.getOrCreateTemplateParamType("Traits", strId, /*depth=*/0, /*index=*/1);
    const TypeId strAlloc = interner.getOrCreateTemplateParamType("Alloc", strId, /*depth=*/0, /*index=*/2);
    const TypeId traitsTpl = reg.read().getType(type_category::CharTraits);
    const TypeId allocTpl = reg.read().getType(type_category::Allocator);
    const TypeId traitsElem = interner.getOrCreateNativeTemplateType(traitsTpl, {strElem});
    const TypeId allocElem = interner.getOrCreateNativeTemplateType(allocTpl, {strElem});
    reg.registrar().setNativeTemplateParams(strId, {strElem, strTraits, strAlloc}, {INVALID_TYPE_ID, traitsElem, allocElem});
    const TypeId strPtr = interner.applyRefType(strElem, RefType::kPtr, /*pointeeConst=*/true);
    add(strId, "c_str^", ft(strPtr));
    add(strId, "data^", ft(strPtr));
    add(strId, "size^", ft(u64));
    add(strId, "length^", ft(u64));
    add(strId, "empty^", ft(bo));

    // :Range — range.src.
    const TypeId rangeId = reg.read().getType(type_category::Range);
    add(rangeId, "count^", ft(u64));
    add(rangeId, "length^", ft(u64));
    add(rangeId, "size^", ft(u64));
    add(rangeId, "empty^", ft(bo));
    add(rangeId, "start^", ft(tp));
    add(rangeId, "stop^", ft(tp));
    add(rangeId, "step^", ft(tp));
    add(rangeId, "at^", ft(tp, {u64}));
    add(rangeId, "contains^", ft(bo, {tp}));
    add(rangeId, "toVector^", ft(autoId));
    add(rangeId, "toArray^", ft(autoId));
    add(rangeId, "toList^", ft(autoId));
    add(rangeId, "toDict^", ft(dict));
    add(rangeId, "reversed^", ft(autoId));

    // :Array / :Vector — array.src / vector.src.
    const auto addSequence = [&](TypeId owner, bool growable) {
        add(owner, "count^", ft(u64));
        add(owner, "length^", ft(u64));
        add(owner, "size^", ft(u64));
        add(owner, "empty^", ft(bo));
        add(owner, "at^", ft(tp, {u64}));
        add(owner, "_getitem_", ft(tp, {i64}));
        add(owner, "first^", ft(tp));
        add(owner, "front^", ft(tp));
        add(owner, "last^", ft(tp));
        add(owner, "back^", ft(tp));
        if (growable) {
            add(owner, "push_back", ft(INVALID_TYPE_ID, {tp}));
            add(owner, "pop_back", ft(INVALID_TYPE_ID));
            add(owner, "clear", ft(INVALID_TYPE_ID));
            add(owner, "resize", ft(INVALID_TYPE_ID, {u64}));
        }
    };
    addSequence(reg.read().getType(type::Array), /*growable=*/false);
    addSequence(reg.read().getType(type::Vector), /*growable=*/true);

    // :Tensor / :SparseTensor — tensor.src (shape^ объявляется ядром: Vector<Int64>).
    // Элемент — именованный параметр `Elem` владельца (как `<Elem> Tensor = %trust::Tensor<Elem>`).
    const auto addTensor = [&](TypeId owner) {
        const TypeId elem = interner.getOrCreateTemplateParamType("Elem", owner, /*depth=*/0, /*index=*/0);
        add(owner, "rank^", ft(i64));
        add(owner, "size^", ft(i64));
        add(owner, "at^", ft(elem, {i64}));
        add(owner, "_getitem_", ft(elem, {i64}));
    };
    addTensor(reg.read().getType(type::Tensor));
    addTensor(reg.read().getType(type::SparseTensor));
    // shape^ уже в ядре (минимальный программный интерфейс) — не дублируем.

    // :Dict — dict.src.
    add(reg.read().getType(type::Dict), "size^", ft(u64));

    // :BigInteger / :Rational — rational.src.
    add(reg.read().getType(type::BigInteger), "display^", ft(strChar, {i64}));
    add(reg.read().getType(type::Rational), "display^", ft(strChar, {i64}));
}

} // namespace test
} // namespace trust