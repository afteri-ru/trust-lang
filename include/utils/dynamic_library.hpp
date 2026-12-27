#pragma once

// RAII-обёртка динамической библиотеки (dlopen/dlsym/dlclose) — общая для загрузчиков
// плагинов компилятора (backend) и рантайма (tensor provider). ABI-домены и политики поиска
// остаются раздельными: здесь только владение handle и типобезопасный поиск символа.

#include <dlfcn.h>

#include <string>
#include <utility>

namespace trust::utils {

class DynamicLibrary {
  public:
    DynamicLibrary() noexcept = default;
    ~DynamicLibrary() { reset(); }
    DynamicLibrary(const DynamicLibrary&) = delete;
    DynamicLibrary& operator=(const DynamicLibrary&) = delete;
    DynamicLibrary(DynamicLibrary&& other) noexcept
    : m_handle(std::exchange(other.m_handle, nullptr)) {}
    DynamicLibrary& operator=(DynamicLibrary&& other) noexcept {
        if (this != &other) {
            reset();
            m_handle = std::exchange(other.m_handle, nullptr);
        }
        return *this;
    }

    [[nodiscard]] bool open(const char* path, int flags) noexcept {
        reset();
        m_handle = ::dlopen(path, flags);
        return m_handle != nullptr;
    }

    [[nodiscard]] void* symbol(const char* name) const noexcept { return m_handle != nullptr ? ::dlsym(m_handle, name) : nullptr; }

    template <typename Fn>
    [[nodiscard]] Fn symbol(const char* name) const noexcept {
        return reinterpret_cast<Fn>(symbol(name));
    }

    /// Отдаёт владение handle вызывающему (библиотека остаётся загруженной до конца процесса).
    [[nodiscard]] void* release() noexcept { return std::exchange(m_handle, nullptr); }
    [[nodiscard]] void* native() const noexcept { return m_handle; }
    [[nodiscard]] explicit operator bool() const noexcept { return m_handle != nullptr; }

    void reset() noexcept {
        if (m_handle != nullptr) {
            ::dlclose(m_handle);
            m_handle = nullptr;
        }
    }

    [[nodiscard]] static std::string lastError() {
        const char* error = ::dlerror();
        return error != nullptr ? std::string(error) : std::string("unknown error");
    }

  private:
    void* m_handle = nullptr;
};

} // namespace trust::utils