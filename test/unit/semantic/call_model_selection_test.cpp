// test/unit/semantic/call_model_selection_test.cpp
// [call.single-entity-and-axes]: формат-вызов и tensor-методы используют единую call-модель: выбранный callee — запись
// `Callable` по `DeclId` (`CallableOverload` либо `BuiltinOp`), форма — из синтаксиса вызова,
// эффективная сигнатура материализована семантикой.
#include "analysis/builtin_catalog.hpp"
#include "ast/ast_nodes.hpp"
#include "ast/owned_walk.hpp"
#include "ast/token_base.hpp"
#include "ast/value_slots.hpp"
#include "support/analyzed_hir_fixture.hpp"
#include "semantic/typer/call_resolver.hpp"
#include "types/call/callable_info.hpp"
#include "types/group.hpp"
#include "types/names/type_names.hpp"
#include "types/registry/method_ref.hpp"
#include "types/registry/method_table.hpp"
#include "types/type/data_payload.hpp"
#include "types/type_read.hpp"

#include <algorithm>
#include <cstddef>
#include <memory>
#include <string_view>
#include <vector>

#include "gtest/gtest.h"

namespace trust {
namespace {

template <typename Node>
std::vector<const Node*> collectNodes(const AnalyzedHir& analyzed) {
    std::vector<const Node*> found;
    walkOwnedRoots(analyzed.hir().nodes(), [&](const AstNodeBase& node) {
        if (node.is<Node>()) {
            found.push_back(node.as<Node>());
        }
    });
    return found;
}

/// Единственный `CallExpr` с выбранным `callee` (идентичность — владелец факта, [fact.owner]).
const CallExpr& onlyCallWithCallee(const std::vector<const CallExpr*>& calls, DeclId callee) {
    const CallExpr* found = nullptr;
    for (const CallExpr* call : calls) {
        if (call->selection.callee == callee) {
            EXPECT(found == nullptr && "the fixture must contain exactly one call with this callee");
            found = call;
        }
    }
    EXPECT(found != nullptr && "the fixture must contain a call with the expected callee");
    return *found;
}

const CallExpr* findCallByCalleeText(const std::vector<const CallExpr*>& calls, std::string_view text) {
    for (const CallExpr* call : calls) {
        if (call->m_callee && requiredText(*call->m_callee) == text) {
            return call;
        }
    }
    return nullptr;
}

TEST(CallModelSelection, StdFormatLiteralSelectsOrdinaryDeclaration) {
    AnalyzedHir analyzed("f():StrChar := { return \"ab{}{}\"(1, \"x\"); };\n");
    ASSERT_EQ(analyzed.errorCount(), 0u) << analyzed.diagnostics();
    const std::vector<const CallExpr*> calls = collectNodes<CallExpr>(analyzed);
    const CallExpr& call = onlyCallWithCallee(calls, builtinStdFormatDeclId());
    const TypeReadModel& reg = analyzed.context().readTypes();
    const CallableOverload* record = reg.callables().find(call.selection.callee);
    ASSERT_NE(record, nullptr);
    EXPECT_TRUE(record->signatureDependent);
    EXPECT_EQ(reg.callables().argumentLoweringOf(call.selection.callee), ArgumentLowering::kPrintFormatArgs);
    EXPECT_EQ(reg.callables().builtinOpOf(call.selection.callee), nullptr);
    EXPECT_EQ(call.selection.axes, (CallAxes{}));
    const auto* fd = reg.store().getTypeDataAs<FunctionTypeData>(call.selection.effectiveSignature);
    ASSERT_NE(fd, nullptr);
    EXPECT_EQ(fd->paramTypes.size(), 3u); // формат-строка + два аргумента
    EXPECT_EQ(fd->returnType, fd->paramTypes.front());
    // Формат-строка — обычный аргумент 0 (`boundArguments` ссылается на узел callee); приведения не материализуются.
    ASSERT_TRUE(call.callResolution.hasBoundArguments());
    ASSERT_EQ(call.callResolution.boundArgumentCount(), 3u);
    EXPECT_EQ(call.callResolution.boundArguments().front().value, call.m_callee.get());
    ASSERT_NE(call.callResolution.boundArgumentAt(1)->value, nullptr);
    ASSERT_NE(call.callResolution.boundArgumentAt(2)->value, nullptr);
    EXPECT_NE(call.callResolution.boundArgumentAt(1)->value, call.m_callee.get());
    EXPECT_TRUE(call.callResolution.argumentCasts().empty());
}

TEST(CallModelSelection, StdFormatNamedArgumentsRewriteLiteralText) {
    AnalyzedHir analyzed("f():StrChar := { s := \"ab{$name}{}\"(7, name = \"N\"); return s; };\n");
    ASSERT_EQ(analyzed.errorCount(), 0u) << analyzed.diagnostics();
    const std::vector<const CallExpr*> calls = collectNodes<CallExpr>(analyzed);
    const CallExpr& call = onlyCallWithCallee(calls, builtinStdFormatDeclId());
    ASSERT_TRUE(call.m_callee != nullptr);
    ASSERT_TRUE(call.m_callee->is<Literal>());
    EXPECT_EQ(requiredText(*call.m_callee), "ab{1}{0}");
    ASSERT_TRUE(call.callResolution.hasBoundArguments());
    ASSERT_EQ(call.callResolution.boundArgumentCount(), 3u);
    EXPECT_EQ(call.callResolution.boundArguments().front().value, call.m_callee.get());
    ASSERT_NE(call.callResolution.boundArgumentAt(1)->value, nullptr);
    ASSERT_NE(call.callResolution.boundArgumentAt(2)->value, nullptr);
    EXPECT_EQ(requiredText(*call.callResolution.boundArgumentAt(1)->value), "7");
    EXPECT_EQ(requiredText(*call.callResolution.boundArgumentAt(2)->value), "N");
}

TEST(CallModelSelection, PrintfLiteralSelectsRuntimeSymbol) {
    AnalyzedHir analyzed("f():StrChar := { s := @[format(\"printf\")@] \"%d %s\"(42, \"hi\"); return s; };\n");
    ASSERT_EQ(analyzed.errorCount(), 0u) << analyzed.diagnostics();
    const std::vector<const CallExpr*> calls = collectNodes<CallExpr>(analyzed);
    const CallExpr& call = onlyCallWithCallee(calls, runtimeSymbolDeclId(RuntimeSymbolId::kFormatPrintf));
    const TypeReadModel& reg = analyzed.context().readTypes();
    const BuiltinOp* op = reg.callables().builtinOpOf(call.selection.callee);
    ASSERT_NE(op, nullptr);
    EXPECT_EQ(op->kind(), BuiltinOpKind::kRuntimeSymbol);
    EXPECT_EQ(op->runtime(), RuntimeSymbolId::kFormatPrintf);
    EXPECT_EQ(reg.callables().argumentLoweringOf(call.selection.callee), ArgumentLowering::kPassthrough);
    EXPECT_EQ(call.selection.axes, (CallAxes{}));
    // Валидная вариативная сигнатура (fmt)->fmt с хвостом Auto; приведения не материализуются.
    const auto* fd = reg.store().getTypeDataAs<FunctionTypeData>(call.selection.effectiveSignature);
    ASSERT_NE(fd, nullptr);
    ASSERT_EQ(fd->paramTypes.size(), 1u);
    EXPECT_EQ(fd->paramTypes.front(), fd->returnType);
    EXPECT_EQ(reg.store().desugaredTypeId(fd->variadicType), reg.store().desugaredTypeId(reg.getType(type_generic::Auto)));
    ASSERT_TRUE(call.callResolution.hasBoundArguments());
    EXPECT_EQ(call.callResolution.boundArgumentCount(), 3u);
    EXPECT_EQ(call.callResolution.boundArguments().front().value, call.m_callee.get());
    EXPECT_TRUE(call.callResolution.argumentCasts().empty());
}

TEST(CallModelSelection, DynamicFormatValueSelectsRuntimeSymbol) {
    AnalyzedHir analyzed("f(fmt:StrChar):StrChar := { return fmt(1); };\n");
    ASSERT_EQ(analyzed.errorCount(), 0u) << analyzed.diagnostics();
    const std::vector<const CallExpr*> calls = collectNodes<CallExpr>(analyzed);
    const CallExpr& call = onlyCallWithCallee(calls, runtimeSymbolDeclId(RuntimeSymbolId::kFormatDynamic));
    const TypeReadModel& reg = analyzed.context().readTypes();
    const BuiltinOp* op = reg.callables().builtinOpOf(call.selection.callee);
    ASSERT_NE(op, nullptr);
    EXPECT_EQ(op->kind(), BuiltinOpKind::kRuntimeSymbol);
    EXPECT_EQ(op->runtime(), RuntimeSymbolId::kFormatDynamic);
    EXPECT_EQ(reg.callables().argumentLoweringOf(call.selection.callee), ArgumentLowering::kPrintFormatArgs);
    EXPECT_EQ(call.selection.axes, (CallAxes{}));
    const auto* fd = reg.store().getTypeDataAs<FunctionTypeData>(call.selection.effectiveSignature);
    ASSERT_NE(fd, nullptr);
    ASSERT_EQ(fd->paramTypes.size(), 1u);
    EXPECT_EQ(fd->paramTypes.front(), fd->returnType);
    EXPECT_EQ(reg.store().desugaredTypeId(fd->variadicType), reg.store().desugaredTypeId(reg.getType(type_generic::Auto)));
    ASSERT_TRUE(call.callResolution.hasBoundArguments());
    EXPECT_EQ(call.callResolution.boundArgumentCount(), 2u); // формат-значение (узел callee) + аргумент 1
    EXPECT_EQ(call.callResolution.boundArguments().front().value, call.m_callee.get());
    EXPECT_TRUE(call.callResolution.argumentCasts().empty());
}

TEST(CallModelSelection, TensorMethodSelectsSyntheticMethodDeclaration) {
    AnalyzedHir analyzed("a :Int32[2,2] := [1,2,3,4,];\n"
                         "s := a.sum();\n"
                         "sp := a.toSparse();\n");
    ASSERT_EQ(analyzed.errorCount(), 0u) << analyzed.diagnostics();
    const std::vector<const CallExpr*> calls = collectNodes<CallExpr>(analyzed);
    const TypeReadModel& reg = analyzed.context().readTypes();

    const DeclId sumDecl = builtinTensorMethodDeclId("sum");
    const CallExpr& sumCall = onlyCallWithCallee(calls, sumDecl);
    const CallableOverload* sumRecord = reg.callables().find(sumDecl);
    ASSERT_NE(sumRecord, nullptr);
    EXPECT_TRUE(sumRecord->signatureDependent);
    EXPECT_EQ(reg.callables().builtinOpOf(sumDecl), nullptr);
    EXPECT_EQ(reg.callables().argumentLoweringOf(sumDecl), ArgumentLowering::kDeclared);
    EXPECT_EQ(sumCall.selection.axes.syntax, CallSyntax::kDot);
    EXPECT_EQ(sumCall.selection.axes.calleeKind, CallCalleeKind::kFunction);
    EXPECT_TRUE(sumCall.selection.methodOwner != INVALID_TYPE_ID);
    EXPECT_EQ(reg.groupOf(sumCall.selection.methodOwner), Group::kTensors);
    const auto* sumFd = reg.store().getTypeDataAs<FunctionTypeData>(sumCall.selection.effectiveSignature);
    ASSERT_NE(sumFd, nullptr);
    EXPECT_TRUE(sumFd->paramTypes.empty());
    EXPECT_EQ(reg.groupOf(sumFd->returnType), Group::kTensors);

    const DeclId toSparseDecl = builtinTensorMethodDeclId("toSparse");
    const CallExpr& toSparseCall = onlyCallWithCallee(calls, toSparseDecl);
    EXPECT_TRUE(toSparseCall.selection.methodOwner != INVALID_TYPE_ID);
    const auto* toSparseFd = reg.store().getTypeDataAs<FunctionTypeData>(toSparseCall.selection.effectiveSignature);
    ASSERT_NE(toSparseFd, nullptr);
    EXPECT_TRUE(reg.store().isSparseTensorType(toSparseFd->returnType));
}

TEST(CallModelSelection, AllTensorMethodsSelectSyntheticDeclaration) {
    struct Row {
        std::string_view name;
        std::string_view source;
    };
    const std::vector<Row> rows = {
        {"sum", "a :Int32[2,2] := [1,2,3,4,];\ns := a.sum();\n"},
        {"matmul", "a :Int32[2,2] := [1,2,3,4,];\ns := a.matmul(a);\n"},
        {"reshape", "a :Int32[2,2] := [1,2,3,4,];\ns := a.reshape(4);\n"},
        {"abs", "a :Int32[1,2] := [1,2,];\ns := a.abs();\n"},
        {"exp", "a :Float32[1,2] := [1,2,];\ns := a.exp();\n"},
        {"log", "a :Float32[1,2] := [1,2,];\ns := a.log();\n"},
        {"sqrt", "a :Float32[1,2] := [1,2,];\ns := a.sqrt();\n"},
        {"neg", "a :Int32[1,2] := [1,2,];\ns := a.neg();\n"},
        {"max", "a :Int32[1,2] := [1,2,];\ns := a.max();\n"},
        {"min", "a :Int32[1,2] := [1,2,];\ns := a.min();\n"},
        {"mean", "a :Float32[1,2] := [1,2,];\ns := a.mean();\n"},
        {"transpose", "a :Int32[2,2] := [1,2,3,4,];\ns := a.transpose();\n"},
        {"flatten", "a :Int32[2,2] := [1,2,3,4,];\ns := a.flatten();\n"},
        {"squeeze", "a :Int32[2,2] := [1,2,3,4,];\ns := a.squeeze();\n"},
        {"unsqueeze", "a :Int32[2,2] := [1,2,3,4,];\ns := a.unsqueeze(0);\n"},
        {"toSparse", "a :Int32[2,2] := [1,2,3,4,];\ns := a.toSparse();\n"},
        {"toDense", "a :Int32[2,2] := [1,2,3,4,];\ns := a.toDense();\n"},
    };
    // Каждое имя каталога покрыто строкой теста (единый владелец списка — X-macro каталога).
    ASSERT_EQ(rows.size(), builtinTensorMethodNames().size());
    for (const Row& row : rows) {
        const auto catalog = builtinTensorMethodNames();
        EXPECT_NE(std::find(catalog.begin(), catalog.end(), row.name), catalog.end()) << "test row '" << row.name << "' is not in the tensor-method catalog";
        AnalyzedHir analyzed(row.source);
        ASSERT_EQ(analyzed.errorCount(), 0u) << row.name << ": " << analyzed.diagnostics();
        const std::vector<const CallExpr*> calls = collectNodes<CallExpr>(analyzed);
        const DeclId decl = builtinTensorMethodDeclId(row.name);
        ASSERT_TRUE(decl.isValid()) << row.name;
        const CallExpr& call = onlyCallWithCallee(calls, decl);
        EXPECT_EQ(call.selection.axes.syntax, CallSyntax::kDot) << row.name;
        EXPECT_EQ(call.selection.axes.calleeKind, CallCalleeKind::kFunction) << row.name;
        EXPECT_TRUE(call.selection.effectiveSignature != INVALID_TYPE_ID) << row.name;
        EXPECT_TRUE(call.selection.methodOwner != INVALID_TYPE_ID) << row.name;
        EXPECT_EQ(analyzed.context().readTypes().groupOf(call.selection.methodOwner), Group::kTensors) << row.name;
        const CallableOverload* record = analyzed.context().readTypes().callables().find(decl);
        ASSERT_NE(record, nullptr) << row.name;
        EXPECT_TRUE(record->signatureDependent) << row.name;
    }
}

TEST(CallModelSelection, TensorMethodIsResolvedThroughMethodTable) {
    AnalyzedHir analyzed("a :Int32[2,2] := [1,2,3,4,];\n"
                         "s := a.sum();\n");
    ASSERT_EQ(analyzed.errorCount(), 0u) << analyzed.diagnostics();
    const TypeReadModel& reg = analyzed.context().readTypes();
    const DeclId sumDecl = builtinTensorMethodDeclId("sum");
    EXPECT_EQ(tensorMethodIdOfDecl(sumDecl), TensorMethodId::kSum);
    EXPECT_FALSE(tensorMethodIdOfDecl(builtinStdFormatDeclId()).has_value());
    // Кандидат — проекция владельца (`MethodTable` абстрактного `:Tensor`), а не отдельная ветка выбора.
    const TypeId tensorMarker = reg.getType(type::Tensor);
    const std::optional<MethodRef> found = reg.methods().findMethodInfo(tensorMarker, "sum^");
    ASSERT_TRUE(found.has_value());
    ASSERT_EQ(found->entries.size(), 1u);
    EXPECT_EQ(found->entries.front().decl, sumDecl);
    EXPECT_EQ(found->owner, tensorMarker);
    const std::vector<const CallExpr*> calls = collectNodes<CallExpr>(analyzed);
    const CallExpr& call = onlyCallWithCallee(calls, sumDecl);
    EXPECT_EQ(call.selection.methodOwner, tensorMarker);
    EXPECT_EQ(call.selection.axes.syntax, CallSyntax::kDot);
    EXPECT_EQ(call.selection.axes.calleeKind, CallCalleeKind::kFunction);
}

TEST(CallModelSelection, TensorMethodDiagnosticsComeFromSignatureResolver) {
    {
        AnalyzedHir analyzed("a :Int32[1,2] := [1,2,];\n"
                             "s := a.exp();\n");
        EXPECT_GT(analyzed.errorCount(), 0u);
        EXPECT_NE(analyzed.diagnostics().find("exp() requires a numeric floating-point tensor"), std::string::npos) << analyzed.diagnostics();
    }
    {
        AnalyzedHir analyzed("a :Int32[2,2] := [1,2,3,4,];\n"
                             "s := a.reshape(3);\n");
        EXPECT_GT(analyzed.errorCount(), 0u);
        EXPECT_NE(analyzed.diagnostics().find("reshape() changes the number of elements"), std::string::npos) << analyzed.diagnostics();
    }
}

TEST(CallModelSelection, ImplicitMemberCallInTypeBodyHidesFreeFunction) {
    // [call.single-resolver] (C++-модель): неквалифицированный `m()` в теле типа разрешается в член типа-тела
    // (член скрывает внешнее имя) общим method-путём; свободная `m(x)` не участвует.
    AnalyzedHir analyzed("C ::= :Class {\n"
                         "    m(): Int32 := { return 1; };\n"
                         "    h(): Int32 := { return m(); };\n"
                         "};\n"
                         "m(x: Int32): Int32 := { return x; };\n");
    ASSERT_EQ(analyzed.errorCount(), 0u) << analyzed.diagnostics();
    const std::vector<const CallExpr*> calls = collectNodes<CallExpr>(analyzed);
    const TypeReadModel& reg = analyzed.context().readTypes();
    const CallExpr* call = findCallByCalleeText(calls, "m");
    ASSERT_NE(call, nullptr);
    EXPECT_EQ(call->selection.axes.syntax, CallSyntax::kDirect);
    EXPECT_EQ(call->selection.axes.calleeKind, CallCalleeKind::kFunction);
    EXPECT_TRUE(call->selection.callee.isValid());
    EXPECT_TRUE(call->selection.methodOwner != INVALID_TYPE_ID);
    ASSERT_TRUE(reg.callables().containsOverload(call->selection.callee));
    const CallableOverload* record = reg.callables().find(call->selection.callee);
    ASSERT_NE(record, nullptr);
    const auto* fd = reg.store().getTypeDataAs<FunctionTypeData>(record->signature);
    ASSERT_NE(fd, nullptr);
    EXPECT_TRUE(fd->paramTypes.empty()); // метод `m()`, а не свободная `m(x)`
}

TEST(CallModelSelection, CallAritySatisfiedHandlesVariadicTail) {
    // Единый предикат достаточности арности — variadic допускает хвост аргументов,
    // фиксированная форма требует точного совпадения. (Вариадический оператор `()` сам по себе
    // отклоняется representation-check как невыразимый в C++; предикат общий для всех форм.)
    FunctionTypeData fd;
    fd.paramTypes = {TypeId::fromRaw(1)};
    fd.variadicType = TypeId::fromRaw(2);
    EXPECT_TRUE(callAritySatisfied(fd, 1));
    EXPECT_TRUE(callAritySatisfied(fd, 3));
    EXPECT_FALSE(callAritySatisfied(fd, 0));
    fd.variadicType = INVALID_TYPE_ID;
    EXPECT_TRUE(callAritySatisfied(fd, 1));
    EXPECT_FALSE(callAritySatisfied(fd, 2));
}

TEST(CallModelSelection, ImplicitMemberCallInTypeBodyIgnoresSupersedeExtension) {
    // [call.single-resolver]: неявный вызов `m(args)` в теле типа разрешается только по поверхности членов типа.
    // Type-scope расширение требует получателя-аргумента (узла получателя нет) и не может
    // подменить член в неявной форме, даже с `@[supersede@]`.
    AnalyzedHir analyzed("C ::= :Class {\n"
                         "    m(x: Int32): Int32 := { return x; };\n"
                         "    h(): Int32 := { return m(1); };\n"
                         "};\n"
                         "C:: { @[supersede@] m(recv: C, x: Int32): Int32 := { return 2; }; };\n");
    ASSERT_EQ(analyzed.errorCount(), 0u) << analyzed.diagnostics();
    const std::vector<const CallExpr*> calls = collectNodes<CallExpr>(analyzed);
    const CallExpr* call = findCallByCalleeText(calls, "m");
    ASSERT_NE(call, nullptr);
    EXPECT_TRUE(isImplicitMemberCall(call->selection));
    EXPECT_TRUE(call->selection.methodOwner != INVALID_TYPE_ID);
    EXPECT_FALSE(isFreeExtensionCall(call->selection));
    ASSERT_TRUE(call->selection.callee.isValid());
    EXPECT_TRUE(analyzed.context().readTypes().callables().containsOverload(call->selection.callee));
}

TEST(CallModelSelection, MemberNameNonViableFallsBackToTypeExtension) {
    AnalyzedHir analyzed("C ::= :Class { f(n: Int32): Int32 := { return n + 10; }; };\n"
                         "C:: { f(v: C, s: StrChar): Int32 := { return 1; }; };\n"
                         "main(): Int32 := { c := C(); return c.f(\"abc\"); };\n");
    ASSERT_EQ(analyzed.errorCount(), 0u) << analyzed.diagnostics();
    const std::vector<const CallExpr*> calls = collectNodes<CallExpr>(analyzed);
    const CallExpr* call = findCallByCalleeText(calls, "f");
    ASSERT_NE(call, nullptr);
    EXPECT_TRUE(isFreeExtensionCall(call->selection));
    EXPECT_TRUE(call->selection.callee.isValid());
    EXPECT_TRUE(call->selection.effectiveSignature != INVALID_TYPE_ID);
    EXPECT_EQ(call->selection.methodOwner, INVALID_TYPE_ID);
}

TEST(CallModelSelection, VariantAlternativeSelectsSyntheticDeclaration) {
    AnalyzedHir analyzed("V ::= (A:Int32, B,):Variant;\n"
                         "v : V := V.A(1);\n");
    ASSERT_EQ(analyzed.errorCount(), 0u) << analyzed.diagnostics();
    const std::vector<const CallExpr*> calls = collectNodes<CallExpr>(analyzed);
    const CallExpr* call = findCallByCalleeText(calls, "A");
    ASSERT_NE(call, nullptr);
    const TypeReadModel& reg = analyzed.context().readTypes();
    EXPECT_EQ(call->selection.axes.calleeKind, CallCalleeKind::kConstructor);
    ASSERT_TRUE(call->selection.callee.isValid());
    EXPECT_EQ(reg.callables().builtinOpOf(call->selection.callee), nullptr);
    EXPECT_EQ(reg.callables().argumentLoweringOf(call->selection.callee), ArgumentLowering::kDeclared);
    const CallableOverload* record = reg.callables().find(call->selection.callee);
    ASSERT_NE(record, nullptr);
    EXPECT_EQ(record->signature, call->selection.effectiveSignature);
}

TEST(CallModelSelection, MixedGenericOverloadNamedArgumentsSelectsTemplateCandidate) {
    // 2.1/[fact.single-derivation]: признак template-aware — по КАНДИДАТУ, а не по представителю символа и не по форме
    // вызова. Набор смешивает не-шаблонную и шаблонную перегрузки; named-аргументы делают
    // жизнеспособной только шаблонную — она обязана быть унифицирована и инстанцирована.
    AnalyzedHir analyzed("f(x: Int32): Int32 := { return x; };\n"
                         "<T> f(x: T, y: T): T := { return x; };\n"
                         "g(): Int32 := { return f(.x = 1, .y = 2); };\n");
    ASSERT_EQ(analyzed.errorCount(), 0u) << analyzed.diagnostics();
    const std::vector<const CallExpr*> calls = collectNodes<CallExpr>(analyzed);
    const CallExpr* call = findCallByCalleeText(calls, "f");
    ASSERT_NE(call, nullptr);
    ASSERT_TRUE(call->selection.callee.isValid());
    ASSERT_TRUE(call->selection.effectiveSignature != INVALID_TYPE_ID);
    const std::vector<const FuncDecl*> decls = collectNodes<FuncDecl>(analyzed);
    const FuncDecl* generic = nullptr;
    for (const FuncDecl* fn : decls) {
        if (requiredText(*fn) == "f" && fn->m_templateParams.has_value()) {
            generic = fn;
        }
    }
    ASSERT_NE(generic, nullptr);
    EXPECT_EQ(call->selection.callee, generic->declId());
    const TypeReadModel& reg = analyzed.context().readTypes();
    const auto* fd = reg.store().getTypeDataAs<FunctionTypeData>(call->selection.effectiveSignature);
    ASSERT_NE(fd, nullptr);
    EXPECT_EQ(reg.store().desugaredTypeId(fd->returnType), reg.store().desugaredTypeId(reg.getType(type::Int32)));
}

TEST(CallModelAxes, CallSubjectFormatsByExplicitForm) {
    using enum CallDiagnosticForm;
    EXPECT_EQ((CallSubject{kFunction, "f"}.format()), "function 'f'");
    EXPECT_EQ((CallSubject{kMethod, "m", "C"}.format()), "method 'm' of type 'C'");
    EXPECT_EQ((CallSubject{kStaticMember, "s"}.format()), "static member 's'");
    EXPECT_EQ((CallSubject{kNativeFunction, "n"}.format()), "native function 'n'");
    EXPECT_EQ((CallSubject{kOperator, "+"}.format()), "operator '+'");
    EXPECT_EQ((CallSubject{kConstructor, {}, "C"}.format()), "constructor of 'C'");
    EXPECT_EQ((CallSubject{kVariantAlternative, "A", "V"}.format()), "variant alternative 'V.A'");
    EXPECT_EQ((CallSubject{kGenericLambda}.format()), "generic lambda");
    EXPECT_EQ((CallSubject{kGenericValue}.format()), "generic function value");
    EXPECT_EQ((CallSubject{kOperatorMember, "[]", "X", CallOwnerStyle::kOf}.format()), "operator '[]' of 'X'");
    EXPECT_EQ((CallSubject{kOperatorMember, "()", "X", CallOwnerStyle::kOfType}.format()), "operator '()' of type 'X'");
    EXPECT_TRUE(isValidCallAxes(directFunctionAxes()));
    EXPECT_TRUE(isValidCallAxes(dotFunctionAxes()));
    EXPECT_TRUE(isValidCallAxes(explicitInstanceAxes()));
    EXPECT_TRUE(isValidCallAxes(qualifiedStaticAxes()));
    EXPECT_TRUE(isValidCallAxes(explicitTemplateAxes()));
    EXPECT_TRUE(isValidCallAxes(operatorCallAxes()));
    EXPECT_TRUE(isValidCallAxes(constructorCallAxes()));
    EXPECT_TRUE(isValidCallAxes(aggregateCallAxes()));
    EXPECT_FALSE(isValidCallAxes(CallAxes{CallSyntax::kDot, CallCalleeKind::kOperator}));
}

TEST(CallModelAxes, KindPredicatesMatchCalleeKinds) {
    const CallAxes ctorAxes{CallSyntax::kDirect, CallCalleeKind::kConstructor};
    EXPECT_FALSE(isAggregateInitCall(ctorAxes));
    EXPECT_FALSE(isValueCalleeCall(ctorAxes));

    const CallAxes aggregateAxes{CallSyntax::kDirect, CallCalleeKind::kAggregate};
    EXPECT_TRUE(isAggregateInitCall(aggregateAxes));

    const CallAxes extensionAxes{CallSyntax::kDot, CallCalleeKind::kFunction};
    EXPECT_TRUE(isFreeExtensionCall(extensionAxes, INVALID_TYPE_ID));

    const CallAxes indirectAxes{CallSyntax::kDirect, CallCalleeKind::kIndirect};
    EXPECT_TRUE(isValueCalleeCall(indirectAxes));

    const CallAxes operatorAxes{CallSyntax::kDirect, CallCalleeKind::kOperator};
    EXPECT_TRUE(isOperatorCall(operatorAxes));
}

TEST(CallModelAxes, PredicateMatrixMatchesAxes) {
    const TypeId owner = TypeId::fromRaw(1);
    const auto makeSelection = [&](CallAxes axes, TypeId methodOwner) {
        CallSelection selection;
        selection.axes = axes;
        selection.methodOwner = methodOwner;
        return selection;
    };

    const CallSelection directFree = makeSelection({CallSyntax::kDirect, CallCalleeKind::kFunction}, INVALID_TYPE_ID);
    EXPECT_FALSE(isImplicitMemberCall(directFree));
    EXPECT_FALSE(isFreeExtensionCall(directFree));
    EXPECT_FALSE(isOperatorCall(directFree.axes));

    const CallSelection implicitMember = makeSelection({CallSyntax::kDirect, CallCalleeKind::kFunction}, owner);
    EXPECT_TRUE(isImplicitMemberCall(implicitMember));
    EXPECT_FALSE(isFreeExtensionCall(implicitMember));

    const CallSelection dotMethod = makeSelection({CallSyntax::kDot, CallCalleeKind::kFunction}, owner);
    EXPECT_FALSE(isFreeExtensionCall(dotMethod));
    EXPECT_FALSE(isImplicitMemberCall(dotMethod));

    const CallSelection extension = makeSelection({CallSyntax::kDot, CallCalleeKind::kFunction}, INVALID_TYPE_ID);
    EXPECT_TRUE(isFreeExtensionCall(extension));

    EXPECT_TRUE(isMemberOperatorCall(makeSelection({CallSyntax::kDirect, CallCalleeKind::kOperator}, owner)));
    EXPECT_TRUE(isFreeOperatorCall(makeSelection({CallSyntax::kDirect, CallCalleeKind::kOperator}, INVALID_TYPE_ID)));
    EXPECT_TRUE(isMemberConversionCall(CallAxes{CallSyntax::kDirect, CallCalleeKind::kConversion}));
    EXPECT_TRUE(isExplicitTemplateCall(CallAxes{CallSyntax::kExplicitTemplate, CallCalleeKind::kFunction}));
    EXPECT_TRUE(isExplicitInstanceCall(CallAxes{CallSyntax::kExplicitInstance, CallCalleeKind::kFunction}));
    EXPECT_TRUE(isQualifiedStaticCall(CallAxes{CallSyntax::kQualifiedStatic, CallCalleeKind::kFunction}));
    EXPECT_FALSE(isAggregateInitCall(CallAxes{CallSyntax::kDirect, CallCalleeKind::kConstructor}));
    EXPECT_TRUE(isAggregateInitCall(CallAxes{CallSyntax::kDirect, CallCalleeKind::kAggregate}));
    EXPECT_TRUE(isValueCalleeCall(CallAxes{CallSyntax::kDirect, CallCalleeKind::kIndirect}));
}

TEST(CallModelAxes, WriterApiIsTheOnlyWayToSetSelection) {
    const DeclId callee = DeclId::fromParts(7u, 3u);
    const TypeId sig = TypeId::fromRaw(11);
    const TypeId owner = TypeId::fromRaw(5);

    CallExpr call;
    applyCallSelection(call, callee, sig, CallAxes{CallSyntax::kDot, CallCalleeKind::kFunction}, owner);
    EXPECT_EQ(call.selection.callee, callee);
    EXPECT_EQ(call.selection.effectiveSignature, sig);
    EXPECT_EQ(call.selection.methodOwner, owner);
    EXPECT_EQ(call.selection.axes, (CallAxes{CallSyntax::kDot, CallCalleeKind::kFunction}));

    CallExpr aggregate;
    applyAggregateSelection(aggregate);
    EXPECT_FALSE(aggregate.selection.callee.isValid());
    EXPECT_EQ(aggregate.selection.effectiveSignature, INVALID_TYPE_ID);
    EXPECT_EQ(aggregate.selection.methodOwner, INVALID_TYPE_ID);
    EXPECT_EQ(aggregate.selection.axes.calleeKind, CallCalleeKind::kAggregate);

    CallExpr indirect;
    applyIndirectSelection(indirect);
    EXPECT_FALSE(indirect.selection.callee.isValid());
    EXPECT_EQ(indirect.selection.effectiveSignature, INVALID_TYPE_ID);
    EXPECT_TRUE(isValueCalleeCall(indirect.selection.axes));
}

TEST(CallModelAxes, MakeSoleOutcomeFillsAllSelectionFacts) {
    const DeclId decl = DeclId::fromParts(9u, 2u);
    const TypeId sig = TypeId::fromRaw(21);
    const TypeId owner = TypeId::fromRaw(5);
    const CallOutcome out = makeSoleOutcome(decl, sig, CallAxes{CallSyntax::kQualifiedStatic, CallCalleeKind::kFunction}, owner, /*candidateCount=*/4);
    EXPECT_TRUE(out.chosen());
    EXPECT_TRUE(out.resolved());
    EXPECT_EQ(out.decl, decl);
    EXPECT_EQ(out.effectiveSignature(), sig);
    EXPECT_EQ(out.methodOwner, owner);
    EXPECT_EQ(out.axes, (CallAxes{CallSyntax::kQualifiedStatic, CallCalleeKind::kFunction}));
    EXPECT_EQ(out.candidateCount, 4u);
    EXPECT_TRUE(out.anyCandidateBuilt);
    EXPECT_FALSE(out.hasBoundArguments);
}

TEST(CallModelAxes, CallSiteViewExposesSelectionAndResolutionForAllCarriers) {
    CallExpr call;
    EXPECT_EQ(ast::callSiteOf(call).selection, &call.selection);
    EXPECT_EQ(ast::callSiteOf(call).resolution, &call.callResolution);

    Binary binary(ParserToken::Kind::MathOp, std::make_shared<IdentName>("x"), std::make_shared<IdentName>("y"));
    EXPECT_EQ(ast::callSiteOf(binary).selection, &binary.selection);
    EXPECT_EQ(ast::callSiteOf(binary).resolution, &binary.callResolution);

    RefTakeExpr take(ParserToken::Kind::RefTakeExpr);
    EXPECT_EQ(ast::callSiteOf(take).selection, &take.selection);
    EXPECT_EQ(ast::callSiteOf(take).resolution, &take.callResolution);

    DictLiteralNode dict(ParserToken::Kind::DictLiteral);
    EXPECT_EQ(ast::callSiteOf(dict).selection, &dict.selection);
    EXPECT_EQ(ast::callSiteOf(dict).resolution, &dict.callResolution);
}

TEST(CallModelAxes, QualifiedStaticCallMaterializesOwnerType) {
    AnalyzedHir analyzed("C ::= :Class{ @::make(): Int32 := { return 1; }; };\n"
                         "main(): Int32 := { return C::make(); };\n");
    ASSERT_EQ(analyzed.errorCount(), 0u) << analyzed.diagnostics();
    const std::vector<const CallExpr*> calls = collectNodes<CallExpr>(analyzed);
    const CallExpr* qualifiedStatic = nullptr;
    for (const CallExpr* call : calls) {
        if (isQualifiedStaticCall(call->selection.axes)) {
            qualifiedStatic = call;
            break;
        }
    }
    ASSERT_NE(qualifiedStatic, nullptr);
    EXPECT_EQ(qualifiedStatic->selection.axes.calleeKind, CallCalleeKind::kFunction);
    EXPECT_TRUE(qualifiedStatic->selection.methodOwner != INVALID_TYPE_ID);
    EXPECT_TRUE(qualifiedStatic->selection.callee.isValid());
}

TEST(CallModelAxes, DotMethodCallHasDotSyntaxAndFunctionCalleeKind) {
    AnalyzedHir analyzed("C ::= :Class { m(): Int32 := { return 1; }; };\n"
                         "main(): Int32 := { c := C(); return c.m(); };\n");
    ASSERT_EQ(analyzed.errorCount(), 0u) << analyzed.diagnostics();
    const std::vector<const CallExpr*> calls = collectNodes<CallExpr>(analyzed);
    const CallExpr* call = findCallByCalleeText(calls, "m");
    ASSERT_NE(call, nullptr);
    EXPECT_EQ(call->selection.axes.syntax, CallSyntax::kDot);
    EXPECT_EQ(call->selection.axes.calleeKind, CallCalleeKind::kFunction);
    EXPECT_TRUE(call->selection.methodOwner != INVALID_TYPE_ID);
    EXPECT_TRUE(call->selection.callee.isValid());
}

TEST(CallModelAxes, ExplicitInstanceCallHasExplicitInstanceSyntax) {
    AnalyzedHir analyzed("C ::= :Class { add(n: Int32): Int32 := { return n; }; };\n"
                         "main(): Int32 := { c := C(); return C::add(c, 5); };\n");
    ASSERT_EQ(analyzed.errorCount(), 0u) << analyzed.diagnostics();
    const std::vector<const CallExpr*> calls = collectNodes<CallExpr>(analyzed);
    const CallExpr* explicitInstance = nullptr;
    for (const CallExpr* call : calls) {
        if (call->selection.axes.syntax == CallSyntax::kExplicitInstance) {
            explicitInstance = call;
            break;
        }
    }
    ASSERT_NE(explicitInstance, nullptr);
    EXPECT_EQ(explicitInstance->selection.axes.calleeKind, CallCalleeKind::kFunction);
    EXPECT_TRUE(explicitInstance->selection.methodOwner != INVALID_TYPE_ID);
    EXPECT_TRUE(explicitInstance->selection.callee.isValid());
}

TEST(CallModelSelection, PrintBuiltinMaterializesSignatureAndLowering) {
    AnalyzedHir analyzed("@main(): Int32 := { @print(\"{}\\n\", 1); return 0; };\n");
    ASSERT_EQ(analyzed.errorCount(), 0u) << analyzed.diagnostics();
    const std::vector<const CallExpr*> calls = collectNodes<CallExpr>(analyzed);
    const CallExpr& call = onlyCallWithCallee(calls, runtimeSymbolDeclId(RuntimeSymbolId::kTrustPrint));
    const TypeReadModel& reg = analyzed.context().readTypes();
    EXPECT_EQ(reg.callables().argumentLoweringOf(call.selection.callee), ArgumentLowering::kPrintFormatArgs);
    ASSERT_NE(call.selection.effectiveSignature, INVALID_TYPE_ID);
    const auto* fd = reg.store().getTypeDataAs<FunctionTypeData>(call.selection.effectiveSignature);
    ASSERT_NE(fd, nullptr);
    EXPECT_EQ(reg.groupOf(fd->returnType), Group::kVoid);
    EXPECT_TRUE(call.callResolution.argumentCasts().empty());
}

TEST(CallModelSelection, NativeSingleSignatureMaterializesSelection) {
    AnalyzedHir analyzed("fsqrt(x: Float64): Float64 := %sqrt...;\n@main(): Int32 := { y := fsqrt(2.0); return 0; };\n");
    ASSERT_EQ(analyzed.errorCount(), 0u) << analyzed.diagnostics();
    const std::vector<const CallExpr*> calls = collectNodes<CallExpr>(analyzed);
    const CallExpr* call = findCallByCalleeText(calls, "fsqrt");
    ASSERT_NE(call, nullptr);
    EXPECT_TRUE(call->selection.effectiveSignature != INVALID_TYPE_ID);
    const TypeReadModel& reg = analyzed.context().readTypes();
    const CallableOverload* record = reg.callables().find(call->selection.callee);
    ASSERT_NE(record, nullptr);
    EXPECT_TRUE(record->nativeCpp);
    const auto* fd = reg.store().getTypeDataAs<FunctionTypeData>(call->selection.effectiveSignature);
    ASSERT_NE(fd, nullptr);
    EXPECT_EQ(fd->paramTypes.size(), 1u);
}

TEST(CallModelSelection, ConstructorCallWritesResolutionFacts) {
    AnalyzedHir analyzed("C ::= :Class{ a: Int32 := 1; C(x: Int32) := { a = x; }; };\n"
                         "@main(): Int32 := { c := C(5); return c.a; };\n");
    ASSERT_EQ(analyzed.errorCount(), 0u) << analyzed.diagnostics();
    const std::vector<const CallExpr*> calls = collectNodes<CallExpr>(analyzed);
    const CallExpr* constructorCall = nullptr;
    for (const CallExpr* call : calls) {
        if (call->selection.axes.calleeKind == CallCalleeKind::kConstructor) {
            constructorCall = call;
            break;
        }
    }
    ASSERT_NE(constructorCall, nullptr);
    EXPECT_TRUE(constructorCall->selection.callee.isValid());
    EXPECT_TRUE(constructorCall->selection.effectiveSignature != INVALID_TYPE_ID);
    EXPECT_TRUE(constructorCall->callResolution.hasBoundArguments());
    EXPECT_EQ(constructorCall->callResolution.boundArgumentCount(), 1u);
}

TEST(CallModelSelection, RecordConstructorNamedArgumentsUseRegisteredMetadata) {
    // Метаданные параметров конструктора читаются по DeclId из CallableRegistry (в кандидате нет
    // raw `params`): named-аргументы и default-слоты связываются по зарегистрированной записи.
    AnalyzedHir analyzed("C ::= :Class{\n"
                         "    a: Int32 := _;\n"
                         "    b: Int32 := _;\n"
                         "    C(x: Int32, y: Int32 = 0) := { a = x; b = y; };\n"
                         "};\n"
                         "@main(): Int32 := { c := C(.x = 3, .y = 4); return c.a + c.b; };\n");
    ASSERT_EQ(analyzed.errorCount(), 0u) << analyzed.diagnostics();
    const std::vector<const CallExpr*> calls = collectNodes<CallExpr>(analyzed);
    const CallExpr* constructorCall = nullptr;
    for (const CallExpr* call : calls) {
        if (call->selection.axes.calleeKind == CallCalleeKind::kConstructor) {
            constructorCall = call;
            break;
        }
    }
    ASSERT_NE(constructorCall, nullptr);
    EXPECT_TRUE(constructorCall->selection.callee.isValid());
    EXPECT_TRUE(constructorCall->callResolution.hasBoundArguments());
    EXPECT_EQ(constructorCall->callResolution.boundArgumentCount(), 2u);
}

TEST(CallModelAxes, CallSiteBuilderDerivesCharSitesFromCallArgs) {
    AnalyzedHir analyzed("f(x: StrChar): Int32 := { return 0; };\n"
                         "g(): Int32 := { return f(\"c\"); };\n");
    ASSERT_EQ(analyzed.errorCount(), 0u) << analyzed.diagnostics();
    const std::vector<const CallExpr*> calls = collectNodes<CallExpr>(analyzed);
    const CallExpr* call = findCallByCalleeText(calls, "f");
    ASSERT_NE(call, nullptr);
    ASSERT_TRUE(call->m_args && !call->m_args->empty());
    const AstNodeBase* literal = call->m_args->front().get();
    if (literal != nullptr && literal->is<CallArgument>()) {
        literal = literal->as<CallArgument>()->m_value.get();
    }
    ASSERT_NE(literal, nullptr);
    CallArgs args;
    args.args.push_back(CallArgSite{INVALID_TYPE_ID, literal, TypeId::fromRaw(77)});
    const CallSite site = makeCallSite(std::move(args), CallSiteSpec{call->range(), CallSubject{CallDiagnosticForm::kFunction, "f"}});
    ASSERT_EQ(site.charSites().size(), 1u);
    EXPECT_TRUE(site.charSites().front().hasValue);
    EXPECT_EQ(site.charSites().front().element, TypeId::fromRaw(77));
    EXPECT_FALSE(site.charSites().front().literalText.empty());
}

TEST(CallModelSelection, ConstructorInOwnTypeBodyResolvesByCalleeType) {
    AnalyzedHir analyzed("C ::= :Class{\n"
                         "    a: Int32 := _;\n"
                         "    C(x: Int32) := { a = x; };\n"
                         "    make(): Int32 := { c := C(3); return c.a; };\n"
                         "};\n"
                         "@main(): Int32 := { return 0; };\n");
    ASSERT_EQ(analyzed.errorCount(), 0u) << analyzed.diagnostics();
    const std::vector<const CallExpr*> calls = collectNodes<CallExpr>(analyzed);
    const CallExpr* constructorCall = nullptr;
    for (const CallExpr* call : calls) {
        if (call->selection.axes.calleeKind == CallCalleeKind::kConstructor) {
            constructorCall = call;
            break;
        }
    }
    ASSERT_NE(constructorCall, nullptr);
    EXPECT_TRUE(constructorCall->selection.callee.isValid());
    EXPECT_TRUE(constructorCall->selection.effectiveSignature != INVALID_TYPE_ID);
    EXPECT_TRUE(constructorCall->callResolution.hasBoundArguments());
}

} // namespace
} // namespace trust
