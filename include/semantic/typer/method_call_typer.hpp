#pragma once

// Типизатор вызова метода `obj.method(args)`: поиск набора сигнатур метода (включая
// Range/Array/Tensor-подстановки), выбор перегрузки, привязка аргументов и многоточие.
// Выделен из AccessResolver: доступ и типизация результата вызова — разные зоны ответственности.

#include "semantic/typer/typer_base.hpp"

namespace trust {

class ContainerTyper;
class CallTyper;
struct MethodRef;

class MethodCallTyper : public TyperBase {
  public:
    MethodCallTyper(AnalysisContext& actx, NameResolutionPass& core, ContainerTyper& container, CallTyper& call)
    : TyperBase(actx, core)
    , m_container(container)
    , m_call(call) {}

    void typeMethodCall(Binary& n, TypeId expectedReturn = INVALID_TYPE_ID);

    /// Implicit member call: неквалифицированный `m(args)` в теле типа, разрешённый в член своей
    /// типа (R65: лексический поиск — член скрывает внешнее имя). Получатель — `this` (без узла);
    /// выбор кандидата и запись `CallSelection` — общий method-путь.
    void typeImplicitMemberCall(CallExpr& call, TypeId owner, const MethodRef& methodInfo, TypeId expectedReturn = INVALID_TYPE_ID);

    /// Явная форма instance-метода `X::m(receiver, args)`: разрешение на узлах вызова и
    /// получателя (`call` + `receiverNode`); получатель — неявный объект (`explicitInstanceReceiver`),
    /// `boundArguments` — объявленные параметры с позиции 0.
    void typeExplicitInstanceCall(CallExpr& call, const AstNodeBase* receiverNode, TypeId receiverType, const MethodRef& methodInfo,
                                  TypeId expectedReturn = INVALID_TYPE_ID);

  private:
    /// Разрешение уже найденного instance-метода. Явная форма (`axes.syntax=kExplicitInstance`)
    /// хранит получателя отдельно (`explicitInstanceReceiver`), объявленные аргументы — с позиции 0;
    /// неявный объект ранжируется отдельным компонентом (`methodImplicitObject`). `callerAxes` —
    /// синтаксическая форма сайта (вход разрешения; в `CallSelection` попадает только из выбора
    /// кандидата). Возвращает тип результата (INVALID — вызов не разрешён/диагностирован).
    TypeId resolveInstanceMethodFacts(CallExpr& call, const AstNodeBase* receiverNode, TypeId receiverType, const MethodRef& methodInfo, std::string_view mname,
                                      bool staticAccess, CallAxes callerAxes, TypeId expectedReturn, const AstNodePtr& receiverOwner = AstNodePtr{});

    ContainerTyper& m_container;
    CallTyper& m_call;
};

} // namespace trust
