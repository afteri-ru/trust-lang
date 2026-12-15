#pragma once

// Internal plain-API bridge between the AST/HIR lowering (static `llvmgen_lib`) and the LLVM/Clang
// implementation (shared `libtrust-llvm.so`). Uses only standard types so the shared library does
// not link project static libraries (no duplicated diagnostics/AST state; no PIC rebuild needed).
#include <cstdint>
#include <string>
#include <string_view>

namespace trust::llvmgen {

enum class ScalarKind { Void, Int32, Int64, Bool, Char };

/// Minimal LLVM IR builder for the supported scalar subset (entry function, string-literal print, return).
class IrBridge {
  public:
    explicit IrBridge(std::string triple);
    ~IrBridge();
    IrBridge(const IrBridge&) = delete;
    IrBridge& operator=(const IrBridge&) = delete;

    [[nodiscard]] bool beginFunction(const std::string& name, ScalarKind returnKind, std::string& error);
    void beginBody();
    [[nodiscard]] bool emitPrintLiteral(std::string_view bytes, const std::string& printSymbol, std::string& error);
    [[nodiscard]] bool emitReturnInt(std::int64_t value, std::string& error);
    [[nodiscard]] bool emitReturnVoid(std::string& error);
    [[nodiscard]] bool emitMainWrapper(std::string& error);
    [[nodiscard]] bool finish(std::string& out, std::string& error);

  private:
    struct Impl;
    Impl* m_impl;
};

} // namespace trust::llvmgen
