#pragma once

// Зона «материализация факта»: запись решения в representation::RepresentationTable. Единственный писатель факта;
// ключи — параметр-узел (слот), единица функции и АДРЕСАЦИЯ «сайт вызова → единица». Решений не принимает.

#include "optimize/analysis/binding.hpp"
#include "optimize/analysis/decision.hpp"
#include "representation/table.hpp"

namespace trust::optimize {

/// Записать решение группы: представления параметров на каждый узел функции, единицы специализации
/// (один раз на канонический узел) и адресацию «сайт вызова → выбранная единица». Цель приведения
/// аргумента кодоген выводит из представления параметра (единицы либо базовой записи).
void materializeGroup(const FunctionGroup& group, FunctionDecision& decision, representation::RepresentationTable& representations);

} // namespace trust::optimize