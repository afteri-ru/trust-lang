#pragma once

// Типизатор вызова метода `obj.method(args)`: поиск набора сигнатур метода (включая
// Range/Array/Tensor-подстановки), выбор перегрузки, привязка аргументов и многоточие.
// Выделен из AccessResolver: доступ и типизация результата вызова — разные зоны ответственности.

#include "semantic/typer/typer_base.hpp"

#include <string_view>
#include <vector>

namespace trust {

class MethodRef;
class CallTyper;
struct EllipsisInfo;
struct ExtensionCandidateSet;

class MethodCallTyper : public TyperBase {
  public:
    MethodCallTyper(AnalysisContext& actx, NameResolutionPass& core, CallTyper& call)
    : TyperBase(actx, core)
    , m_call(call) {}

    void typeMethodCall(Binary& n, TypeId expectedReturn = INVALID_TYPE_ID);

    /// Implicit member call: неквалифицированный `m(args)` в теле типа, разрешённый в член своей
    /// типа ([call.single-resolver]: лексический поиск — член скрывает внешнее имя). Получатель — `this` (без узла);
    /// выбор кандидата и запись `CallSelection` — общий method-путь.
    void typeImplicitMemberCall(CallExpr& call, TypeId owner, const MethodRef& methodInfo, TypeId expectedReturn = INVALID_TYPE_ID);

    /// Явная форма instance-метода `X::m(receiver, args)`: разрешение на узлах вызова и
    /// получателя (`call` + `receiverNode`); получатель — неявный объект (`explicitInstanceReceiver`),
    /// `boundArguments` — объявленные параметры с позиции 0.
    void typeExplicitInstanceCall(CallExpr& call, const AstNodeBase* receiverNode, TypeId receiverType, const MethodRef& methodInfo,
                                  TypeId expectedReturn = INVALID_TYPE_ID);

  private:
    /// ЕДИНЫЙ путь `x.f(y)` ([call.single-resolver]/[fact.single-derivation]): члены типа (если `methodInfo != nullptr`) ∪ type-scope
    /// расширения — один набор кандидатов, одно ранжирование, один финиш. `methodInfo == nullptr`
    /// обслуживает extension-only форму; fallback `_dot_` и рантайм-выбор остаются за вызывающим
    /// (`typeMethodCall`) при пустом наборе.
    TypeId resolveInstanceMethodFacts(CallExpr& call, const AstNodeBase* receiverNode, TypeId receiverType, const MethodRef* methodInfo, std::string_view mname,
                                      bool staticAccess, CallAxes callerAxes, TypeId expectedReturn, const AstNodePtr& receiverOwner = AstNodePtr{},
                                      const EllipsisInfo* precomputedEllipsis = nullptr, const ExtensionCandidateSet* precomputedExtensions = nullptr);

    /// Конкретные сигнатуры shape-зависимых tensor-методов набора ([call.single-entity-and-axes]).
    /// false — диагностика выдана либо идентичность не каталожная (EXPECT).
    bool applyTensorMethodSignatures(CallExpr& call, TypeId receiverType, const MethodRef& methodInfo, const std::vector<AstNodePtr>& rawArgs,
                                     std::vector<TypeId>& sigs);

    CallTyper& m_call;
};

} // namespace trust
