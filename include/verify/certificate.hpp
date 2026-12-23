#pragma once

// Сертификат доказательств `*.trustcert`: детерминированный JSON (байт-стабильный вывод).
// Поля: версия формата, хеш входа, решатель + версия, обязательства со статусами и причинами envelope.

#include "verify/model/obligation.hpp"

#include <string>
#include <string_view>
#include <vector>

namespace trust {
namespace verify {

/// Версия формата сертификата (меняется при изменении состава полей).
inline constexpr std::string_view kCertificateFormat = "trustcert/1";

/// Запись сертификата: обязательство + итоговый статус.
struct CertificateEntry {
    Obligation obligation;
    ProofStatus status = ProofStatus::Unknown;
};

/// Порт «путь исходника для локации сертификата». Владелец данных — карта исходников прогона;
/// сертификат НЕ хранит run-внутренние индексы файлов (`FileIdx`): иначе он зависел бы от порядка
/// загрузки модулей ([fact.identity]/[determinism.reproducibility]), а адресат артефакта не смог бы его прочитать вне прогона.
class SiteNameResolver {
  public:
    virtual ~SiteNameResolver() = default;
    /// Путь исходника (нормализованный относительно корня проекта) для диапазона.
    /// Пусто — локация неизвестна (для валидного диапазона это нарушение контракта).
    [[nodiscard]] virtual std::string pathOf(MapperRange range) const = 0;
};

/// Собрать JSON сертификата. Порядок ключей и записей фиксирован ВХОДОМ (без сортировок по
/// контейнерам с нестабильным порядком), поэтому вывод побайтно воспроизводим.
[[nodiscard]] std::string composeCertificate(std::string_view subjectHash, std::string_view tool, std::string_view toolVersion,
                                             const std::vector<CertificateEntry>& entries, const SiteNameResolver& sites);

} // namespace verify
} // namespace trust
