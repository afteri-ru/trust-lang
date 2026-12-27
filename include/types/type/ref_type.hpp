#pragma once

// Единый источник C++-представления ВИДА ССЫЛКИ (RefType) для кодогенерации.
// Оба потребителя (CppTypeRenderer и TypeNameResolver::wrapRefKind) обязаны
// строить обёртку/суффикс только здесь, иначе при добавлении вида они разойдутся.
// C++-имя шаблона-обёртки — целевой факт `target` (`TypeCppFacts::refCppTemplateOf`), передаётся
// вызывающим; в языковой модели строк C++-имён нет ([target.facts-owner]). Include-факты вида — тоже в `target`.

#include "trust/type_state.hpp"

#include <string>
#include <string_view>

namespace trust {

/// C++-имя типа с применённым видом ссылки - ЕДИНЫЙ источник для реестра и транспилятора
/// (дублировать switch по RefType нельзя). Для типа без вида ссылки не вызывается: значение
/// рендерится как имя pointee.
/// @param kind         вид ссылки.
/// @param pointeeCpp   уже готовое C++-имя базового (pointee) типа.
/// @param templateCpp  C++-имя шаблона-обёртки из целевых фактов (`std::shared_ptr`, ...);
///                     обязательно для shared/weak/unique, для прочих не используется.
/// @param deleterCpp   C++-имя deleter'а внешнего ресурса - только для `unique` (D - часть типа);
///                     пусто - без deleter. Для прочих видов игнорируется.
/// Guarded-ссылка (trust::AccessShared<T,Policy>) композируется в CppTypeRenderer:
/// там доступны РЕАЛЬНЫЕ типы обёртки/политики из реестра (строки имён сюда не передаются).
/// kMptr не комбинируется с ref-видами (указатель на член рендерится отдельно) - возвращает pointee.
[[nodiscard]] std::string refTypeCppName(RefType kind, std::string_view pointeeCpp, std::string_view templateCpp = {}, std::string_view deleterCpp = {});

/// Отображаемое имя вида ссылки (мнемоника `refTypeName`) для диагностик/дампов:
/// `shared<T>`, `unique<T, D>` и т.п. Парная к `refTypeCppName` (C++-представление).
/// Для kMptr ОБЯЗАТЕЛЕН `classPart` (`Int32 Class::*`, как C++ `MemberType Class::*`);
/// пустой класс - внутренняя ошибка (EXPECT).
[[nodiscard]] std::string refTypeDisplayName(RefType kind, std::string_view pointeeName, std::string_view deleterName = {}, std::string_view classPart = {});

} // namespace trust
