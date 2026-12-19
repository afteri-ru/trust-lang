// stdlib/resource.hpp - встроенные deleter'ы для ВНЕШНИХ (не-память) ресурсов.
// Delivery: package file `include/stdlib/resource.hpp` inside share/trust/stdlib.trust (available via -Istdlib/include/stdlib).
// Deleter - функтор с `void operator()(V*)`, передаваемый как ВТОРОЙ шаблонный параметр
// `std::unique_ptr<V, D>` (D - часть типа) или как аргумент создания
// `trust::shared_adopt<V>(ptr, D{})` / `trust::unique_adopt<V, D>` (D стирается у shared). Язык выражает это атрибутом
// `@[deleter(D)@]` на владеющем объявлении (см. types/type/REFType.md §9.2).
// Здесь собраны типовые deleter'ы, пригодные для общих случаев; пользовательские
// deleter-функторы объявляются в TrustLang как нативные классы.

#pragma once

#include <cstdio>
#include <cstdlib>

namespace trust {

/// Освобождение памяти, полученной через std::malloc/std::calloc/std::realloc.
/// Принимает `void*`, поэтому применим к любому объектному указателю-ресурсу
/// (`std::unique_ptr<T, FreeDeleter>`).
struct FreeDeleter {
    void operator()(void* ptr) const noexcept { std::free(ptr); }
};

/// Закрытие файлового потока C (`std::FILE*`), полученного через fopen/... .
/// `operator()(std::FILE*)`: применим как `std::unique_ptr<std::FILE, FileDeleter>`.
struct FileDeleter {
    void operator()(std::FILE* file) const noexcept {
        if (file != nullptr) {
            std::fclose(file);
        }
    }
};

} // namespace trust
