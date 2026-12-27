#pragma once

// Семантическая диагностика F3: `StrChar`-значение (`trust::TString<char>`) в позиции аргумента
// конструктора нативного класса, не являющегося `std::string`. ЕДИНЫЙ вход для обоих путей
// конструкции (`:T(x)` в ContainerTyper и `T(x)` в CallTyper); строковый литерал допустим
// (в C++ это `const char*`), цель `std::string` допустима (явная конверсия).

#include "ast/token_type.hpp"
#include "semantic/diag.hpp"
#include "session/context.hpp"
#include "target/cpp_string_class.hpp"
#include "target/target.hpp"
#include "types/type_id.hpp"
#include "types/type_read.hpp"
#include "types/typekind.hpp"
#include "types/names.hpp"

#include <string>
#include <string_view>

namespace trust::semantic {

/// true — диагностика выдана (конструкция недопустима).
[[nodiscard]] inline bool rejectStrCharNativeConstructor(Context& ctx, TypeId argType, TypeId targetType, const AstNodeBase& argNode) {
    if (argType == INVALID_TYPE_ID || is_string_literal_kind(argNode.kind())) {
        return false;
    }
    const TypeReadModel& reg = ctx.readTypes();
    const TypeId src = reg.store().desugaredTypeId(argType);
    const TypeId target = reg.store().desugaredTypeId(targetType);
    if (src != reg.getType(type::StrChar) || !reg.store().isNativeClassType(target)) {
        return false;
    }
    const std::string_view cppName = ctx.target().typeCppFacts().cppNameOf(reg.store().cppFactsKeyOf(target));
    if (isCppNarrowStringClass(cppName)) {
        return false;
    }
    ctx.diag().reportError(ErrorId::SemanticStringConversion, argNode.range(), std::string(cppName));
    ctx.diag().reportNote(argNode.range(),
                          "StrChar is trust::TString<char>, not std::string; import the string module (\\stdcpp\\string();) and convert explicitly: "
                          "':std::string(s)' (then pass it to the native API such as std::filesystem::path)");
    return true;
}

} // namespace trust::semantic
