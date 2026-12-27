#pragma once
// Невладеющие view-представления (ptr, size) и курсор над непрерывным буфером.
// Единая реализация для строки (`Span<char>` = StrSpan) и байтов (`Span<Byte>` = ByteSpan);
// проверка индекса берётся из `trust::checkedIndex`, срез — из `trust::seq_slice` (не дублируются).
// НЕ владеют буфером; контракт времени жизни задаётся на стороне языка `@[dependent@]`.
// Низкоуровневый доступ и UTF-8-валидация живут здесь; `.src` объявляет лишь привязки `%trust::`.

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <type_traits>

#include "trust/sequence_access.hpp"
// UTF-8-валидация ByteSpan->StrChar зовёт единый кодек (C++17 string_view); под низким стандартом
// span-ядро (size/data/[]/slice/sub/trim/find) доступно БЕЗ конверсии из байтов.
#if __cplusplus >= 201703L
#include <string_view>
#include "trust/unicode.hpp"
#endif

namespace trust {

namespace span_detail {

/// ASCII-пробельные байты (без локали): trim для парсеров/лексеров.
[[nodiscard]] inline bool isSpace(unsigned char c) noexcept {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v';
}

} // namespace span_detail

class StrCursor;

/// Невладеющий view над непрерывным буфером `(ptr, size)`. Проверяемый доступ — `operator[]`
/// (`trust::checkedIndex`, отрицательный индекс от конца), срез — `trust::seq_slice`.
/// Один шаблон покрывает строку (`char`) и байты (`std::uint8_t`); алиасы ниже.
template <class Elem>
class Span {
  public:
    using value_type = Elem;

    Span() = default;
    constexpr Span(const Elem* data, std::size_t size) noexcept
    : m_data(data)
    , m_size(size) {}

    /// Байтовый view (`ByteSpan = Span<uint8_t>`) из строкового литерала `const char*`:
    /// литерал — статический буфер байтов; конверсия — reinterpret, длина задана.
    template <class Other, std::enable_if_t<std::is_same_v<Elem, std::uint8_t> && std::is_same_v<Other, char>, int> = 0>
    constexpr Span(const Other* data, std::size_t size) noexcept
    : m_data(reinterpret_cast<const Elem*>(data))
    , m_size(size) {}

    /// Константа «не найдено» (как std::basic_string::npos).
    static constexpr std::size_t npos = static_cast<std::size_t>(-1);

    [[nodiscard]] std::size_t size() const noexcept { return m_size; }
    [[nodiscard]] bool empty() const noexcept { return m_size == 0; }
    [[nodiscard]] const Elem* data() const noexcept { return m_data; }

    /// Проверяемый доступ: отрицательный индекс — от конца, выход за границы — `std::out_of_range`.
    [[nodiscard]] const Elem& operator[](std::int64_t index) const {
        return m_data[static_cast<std::size_t>(checkedIndex(index, static_cast<std::int64_t>(m_size)))];
    }

    /// Полуоткрытый срез `[start, stop)`; отрицательные границы — от конца (логика `seq_slice`).
    [[nodiscard]] Span slice(std::int64_t start, std::int64_t stop) const noexcept {
        const TSeqView<Elem> view = seq_slice(*this, start, stop);
        return Span(view.data(), view.size());
    }

    /// Отбросить первые `n` элементов: `sub(n) == slice(n, size())`.
    [[nodiscard]] Span sub(std::int64_t n) const noexcept { return slice(n, static_cast<std::int64_t>(m_size)); }

    [[nodiscard]] bool starts_with(Span prefix) const noexcept {
        return prefix.m_size <= m_size && std::equal(prefix.m_data, prefix.m_data + prefix.m_size, m_data);
    }

    /// Позиция первого вхождения (в элементах) или `npos` (как std::basic_string::find).
    [[nodiscard]] std::size_t find(Span needle) const noexcept {
        if (needle.m_size == 0) {
            return 0;
        }
        if (needle.m_size > m_size) {
            return npos;
        }
        for (std::size_t i = 0; i + needle.m_size <= m_size; ++i) {
            if (std::equal(needle.m_data, needle.m_data + needle.m_size, m_data + i)) {
                return i;
            }
        }
        return npos;
    }

    /// Срез без ведущих/замыкающих ASCII-пробельных байт.
    [[nodiscard]] Span trim() const noexcept {
        std::size_t begin = 0;
        std::size_t end = m_size;
        while (begin < end && span_detail::isSpace(static_cast<unsigned char>(m_data[begin]))) {
            ++begin;
        }
        while (end > begin && span_detail::isSpace(static_cast<unsigned char>(m_data[end - 1]))) {
            --end;
        }
        return Span(m_data + begin, end - begin);
    }

  private:
    const Elem* m_data = nullptr;
    std::size_t m_size = 0;
};

template <class Elem>
constexpr std::size_t Span<Elem>::npos;

using StrSpan = Span<char>;
using ByteSpan = Span<std::uint8_t>;

/// Курсор обхода `StrSpan`: позиция + продвижение/просмотр/сопоставление префикса. Значение.
class StrCursor {
  public:
    StrCursor() = default;
    StrCursor(const char* begin, const char* end) noexcept
    : m_cur(begin)
    , m_end(end) {}

    [[nodiscard]] std::size_t size() const noexcept { return static_cast<std::size_t>(m_end - m_cur); }
    [[nodiscard]] bool at_end() const noexcept { return m_cur == m_end; }

    /// Код следующего байта (0..255) либо -1 в конце.
    [[nodiscard]] std::int32_t peek() const noexcept { return at_end() ? -1 : static_cast<std::int32_t>(static_cast<unsigned char>(*m_cur)); }

    /// Продвинуть на n байт; за конец — исключение (не UB).
    void advance(std::uint64_t n) {
        if (n > size()) {
            throw std::out_of_range("trust: index out of range");
        }
        m_cur += n;
    }

    [[nodiscard]] bool matches(StrSpan prefix) const noexcept { return StrSpan(m_cur, size()).starts_with(prefix); }

    /// Съесть префикс, если совпал (потребляющий `matches`). Возвращает признак совпадения.
    bool eat(StrSpan prefix) {
        if (matches(prefix)) {
            m_cur += prefix.size();
            return true;
        }
        return false;
    }

    [[nodiscard]] StrSpan remaining() const noexcept { return StrSpan(m_cur, size()); }

  private:
    const char* m_cur = nullptr;
    const char* m_end = nullptr;
};

// --- Конверсии (объявляются в stdlib `span.src` привязками `%trust::<name>`; без EMBED) ---

[[nodiscard]] inline StrCursor cursorOfSpan(StrSpan span) noexcept {
    return StrCursor(span.data(), span.data() + span.size());
}

/// StrChar (базис `std::basic_string<char>`) -> StrSpan: view без копии.
[[nodiscard]] inline StrSpan strSpanFromString(const std::basic_string<char>& s) noexcept {
    return StrSpan(s.data(), s.size());
}

/// (const char*, len) -> StrSpan.
[[nodiscard]] inline StrSpan strSpanOfPtr(const char* data, std::uint64_t len) noexcept {
    return StrSpan(data, static_cast<std::size_t>(len));
}

/// (const char*, len) -> ByteSpan: тот же буфер как байты (NUL/невалидный UTF-8 допустимы).
[[nodiscard]] inline ByteSpan byteSpanOfPtr(const char* data, std::uint64_t len) noexcept {
    return ByteSpan(reinterpret_cast<const std::uint8_t*>(data), static_cast<std::size_t>(len));
}

/// ByteSpan -> байты с ЯВНОЙ валидацией UTF-8 (строгий кодек). Возвращает std::string;
/// в StrChar конвертирует штатный converting-constructor базиса. NUL сохраняется, невалидный — исключение.
#if __cplusplus >= 201703L
[[nodiscard]] inline std::string strFromBytes(ByteSpan bytes) {
    const std::string_view view(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    (void)unicode::decode<char>(view);
    return std::string(view.data(), view.size());
}
#endif

} // namespace trust
