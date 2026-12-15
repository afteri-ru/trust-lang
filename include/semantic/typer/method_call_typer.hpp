#pragma once

// Типизатор вызова метода `obj.method(args)`: поиск набора сигнатур метода (включая
// Range/Array/Tensor-подстановки), выбор перегрузки, привязка аргументов и многоточие.
// Выделен из AccessResolver: доступ и типизация результата вызова — разные зоны ответственности.

#include "semantic/typer/typer_base.hpp"

namespace trust {

class ContainerTyper;

class MethodCallTyper : public TyperBase {
  public:
    MethodCallTyper(AnalysisContext& actx, NameResolutionPass& core, ContainerTyper& container)
    : TyperBase(actx, core)
    , m_container(container) {}

    void typeMethodCall(Binary& n);

  private:
    ContainerTyper& m_container;
};

} // namespace trust
