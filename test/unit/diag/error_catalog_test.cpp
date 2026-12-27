// test/unit/diag/error_catalog_test.cpp
// [fact.owner]: внешний error-код хранится РОВНО в одной записи таблицы компоненты. Тест перебирает
// таблицы всех компонент и проверяет уникальность кодов и непустоту текста-владельца.
#include "ast/nodes/diag.hpp"
#include "diag/base_diags.hpp"
#include "diag/diag_set.hpp"
#include "lsp/services/diag.hpp"
#include "module_api/module_resolver.hpp"
#include "module_loader/loader/diag.hpp"
#include "pipeline/modules/diag.hpp"
#include "semantic/diag.hpp"
#include "solver/impl/diag.hpp"
#include "syntax/util/diag.hpp"

#include "test_diag_ids.hpp"

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <unordered_set>

namespace trust {
namespace {

template <std::size_t N>
void checkCodes(const ErrorDesc (&descs)[N], std::unordered_set<std::uint32_t>& seen, const char* component) {
    for (const ErrorDesc& desc : descs) {
        EXPECT_NE(desc.code, 0u) << component;
        EXPECT_FALSE(desc.message.empty()) << component << " code " << desc.code;
        const bool inserted = seen.insert(desc.code).second;
        EXPECT_TRUE(inserted) << component << " duplicate error code " << desc.code;
    }
}

// Внешний код ошибки — единственное хранилище записи; enum — ключ-индекс, не второй носитель.
TEST(DiagErrorCatalog, CodesUniqueAndMessagesPresent) {
    std::unordered_set<std::uint32_t> seen;
    checkCodes(trust::ast::kErrorIdDescs, seen, "ast");
    checkCodes(trust::syntax::kErrorIdDescs, seen, "syntax");
    checkCodes(trust::semantic::kErrorIdDescs, seen, "semantic");
    checkCodes(trust::module_loader::kErrorIdDescs, seen, "module_loader");
    checkCodes(trust::module_api::kErrorIdDescs, seen, "module_api");
    checkCodes(trust::pipeline::kErrorIdDescs, seen, "pipeline");
    checkCodes(trust::solver::kErrorIdDescs, seen, "solver");
    checkCodes(trust::lsp::kErrorIdDescs, seen, "lsp");
    checkCodes(trust::diag::kErrorIdDescs, seen, "diag-base");
    checkCodes(trust::diagtest::kErrorIdDescs, seen, "diagtest");
}

// ADL-доступы читают ту же запись: код и текст не пересчитываются и не дублируются.
TEST(DiagErrorCatalog, AccessorsReadSingleRecord) {
    using trust::diagtest::ErrorId;
    EXPECT_EQ(trust::diagtest::errorCode(ErrorId::TestNumeric), 99001u);
    EXPECT_EQ(trust::diagtest::errorMessage(ErrorId::TestNumeric), "test numeric error {}");
}

} // namespace
} // namespace trust