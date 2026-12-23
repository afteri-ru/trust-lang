#include "verify/certificate.hpp"
#include "verify/model/obligation.hpp"

#include "location/location.hpp"
#include "session/context.hpp"

#include <gtest/gtest.h>

#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace trust {
namespace {

/// Тестовый порт путей: один и тот же путь независимо от run-внутреннего FileIdx — проверяет,
/// что сертификат адресует исходник путём, а не индексом загрузки ([fact.identity]/[determinism.reproducibility]).
class FixedPathSites final : public verify::SiteNameResolver {
  public:
    [[nodiscard]] std::string pathOf(MapperRange /*range*/) const override { return "main.src"; }
};

/// Порт, транслирующий локацию в имя файла карты исходников (как продакшн-адаптер).
class SourceMapSites final : public verify::SiteNameResolver {
  public:
    explicit SourceMapSites(const SourceMapWriter& map) noexcept
    : m_map(map) {}

    [[nodiscard]] std::string pathOf(MapperRange range) const override { return std::string(m_map.filename(range.begin)); }

  private:
    const SourceMapWriter& m_map;
};

TEST(VerifyCertificate, ByteStableAndDeterministic) {
    std::vector<verify::CertificateEntry> entries;
    verify::Obligation proved;
    proved.kind = verify::ObligationKind::Contract;
    proved.goal = "postcondition";
    entries.push_back({proved, verify::ProofStatus::Proved});

    verify::Obligation envelope;
    envelope.kind = verify::ObligationKind::Invariant;
    envelope.envelope = "loop without invariant";
    entries.push_back({envelope, verify::ProofStatus::Envelope});

    const FixedPathSites sites;
    const std::string first = verify::composeCertificate("abc123", "smt", "z3", entries, sites);
    const std::string second = verify::composeCertificate("abc123", "smt", "z3", entries, sites);
    EXPECT_EQ(first, second);
    EXPECT_NE(first.find("\"format\": \"trustcert/1\""), std::string::npos);
    EXPECT_NE(first.find("\"status\": \"proved\""), std::string::npos);
    EXPECT_NE(first.find("\"status\": \"envelope\""), std::string::npos);
    EXPECT_NE(first.find("\"envelope\": \"loop without invariant\""), std::string::npos);
    // Локация вне исходника (synthetic/invalid) остаётся явной, а не подменяется индексом.
    EXPECT_NE(first.find("\"site\": \"<unknown>\""), std::string::npos);
}

/// Сертификат не зависит от run-внутреннего `FileIdx`: тот же путь при разных файлах → тот же JSON.
TEST(VerifyCertificate, SitePathIsRunIndependent) {
    Context ctx;
    const MapperFile first = ctx.source().addSource("main.src", "x := 1;\n");
    const MapperFile second = ctx.source().addSource("other.src", "y := 2;\n");
    ASSERT_NE(first, second);
    const MapperRange rangeA = ctx.source().makeRange(ctx.source().makeLoc(first, 0), ctx.source().makeLoc(first, 3));
    const MapperRange rangeB = ctx.source().makeRange(ctx.source().makeLoc(second, 0), ctx.source().makeLoc(second, 3));

    verify::Obligation obligation;
    obligation.kind = verify::ObligationKind::Contract;
    obligation.site = rangeA;
    const std::vector<verify::CertificateEntry> entriesA{{obligation, verify::ProofStatus::Proved}};
    obligation.site = rangeB;
    const std::vector<verify::CertificateEntry> entriesB{{obligation, verify::ProofStatus::Proved}};

    const FixedPathSites sites;
    const std::string certA = verify::composeCertificate("hash", "smt", "none", entriesA, sites);
    const std::string certB = verify::composeCertificate("hash", "smt", "none", entriesB, sites);
    EXPECT_EQ(certA, certB);
}

/// `site` печатается путём исходника из карты, а не `file<runIndex>`.
TEST(VerifyCertificate, SiteUsesSourcePath) {
    Context ctx;
    const MapperFile file = ctx.source().addSource("main.src", "x := 1;\n");
    const MapperRange range = ctx.source().makeRange(ctx.source().makeLoc(file, 0), ctx.source().makeLoc(file, 3));
    verify::Obligation obligation;
    obligation.site = range;
    const std::vector<verify::CertificateEntry> entries{{obligation, verify::ProofStatus::Proved}};

    const SourceMapSites sites(ctx.source());
    const std::string json = verify::composeCertificate("hash", "smt", "none", entries, sites);
    EXPECT_NE(json.find("main.src:0"), std::string::npos) << json;
    EXPECT_EQ(json.find("\"site\": \"file"), std::string::npos) << json;
}

TEST(VerifyCertificate, EscapesStrings) {
    std::vector<verify::CertificateEntry> entries;
    verify::Obligation obligation;
    obligation.envelope = "quote \" and \\ slash";
    entries.push_back({obligation, verify::ProofStatus::Envelope});
    const FixedPathSites sites;
    const std::string json = verify::composeCertificate("hash", "smt", "none", entries, sites);
    EXPECT_NE(json.find("quote \\\" and \\\\ slash"), std::string::npos);
}

TEST(VerifyObligationIds, StableKindAndStatusIds) {
    using verify::ObligationKind;
    using verify::ProofStatus;
    EXPECT_EQ(verify::obligationKindId(ObligationKind::Overflow), std::string_view("overflow"));
    EXPECT_EQ(verify::obligationKindId(ObligationKind::DivZero), std::string_view("divzero"));
    EXPECT_EQ(verify::obligationKindId(ObligationKind::Bounds), std::string_view("bounds"));
    EXPECT_EQ(verify::obligationKindId(ObligationKind::Dependent), std::string_view("dependent"));
    EXPECT_EQ(verify::obligationKindId(ObligationKind::Contract), std::string_view("contract"));
    EXPECT_EQ(verify::obligationKindId(ObligationKind::Invariant), std::string_view("invariant"));
    EXPECT_EQ(verify::obligationKindId(ObligationKind::Stack), std::string_view("stack"));

    EXPECT_EQ(verify::proofStatusId(ProofStatus::Proved), std::string_view("proved"));
    EXPECT_EQ(verify::proofStatusId(ProofStatus::Failed), std::string_view("failed"));
    EXPECT_EQ(verify::proofStatusId(ProofStatus::Unknown), std::string_view("unknown"));
    EXPECT_EQ(verify::proofStatusId(ProofStatus::Envelope), std::string_view("envelope"));
}

TEST(VerifyObligationIds, InvalidValuesFault) {
    EXPECT_THROW((void)verify::obligationKindId(static_cast<verify::ObligationKind>(255)), std::runtime_error);
    EXPECT_THROW((void)verify::proofStatusId(static_cast<verify::ProofStatus>(255)), std::runtime_error);
}

} // namespace
} // namespace trust
