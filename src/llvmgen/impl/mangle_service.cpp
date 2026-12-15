// C++ name mangling via Clang: parse a small declaration-only snippet and mangle the
// named FunctionDecl with clang::MangleContext (no hand-written Itanium mangler).
#include "llvmgen/llvmgen.hpp"

#include "clang/AST/ASTContext.h"
#include "clang/AST/Decl.h"
#include "clang/AST/DeclBase.h"
#include "clang/AST/GlobalDecl.h"
#include "clang/AST/Mangle.h"
#include "clang/Frontend/ASTUnit.h"
#include "clang/Tooling/Tooling.h"
#include "llvm/ADT/StringRef.h"
#include "llvm/Support/Casting.h"
#include "llvm/Support/raw_ostream.h"

#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace trust::llvmgen {

namespace {

const clang::FunctionDecl* findFunction(const clang::DeclContext* context, std::string_view name) {
    for (const clang::Decl* decl : context->decls()) {
        if (const clang::NamespaceDecl* ns = llvm::dyn_cast<clang::NamespaceDecl>(decl)) {
            if (const clang::FunctionDecl* found = findFunction(ns, name)) {
                return found;
            }
        }
        if (const clang::FunctionDecl* fn = llvm::dyn_cast<clang::FunctionDecl>(decl)) {
            if (fn->getNameAsString() == name) {
                return fn;
            }
        }
    }
    return nullptr;
}

} // namespace

std::optional<std::string> mangleFunction(std::string_view declaration, std::string_view functionName, std::string_view triple) {
    if (declaration.empty() || functionName.empty()) {
        return std::nullopt;
    }
    std::vector<std::string> args = {"-std=c++23", "-fsyntax-only"};
    if (!triple.empty()) {
        args.emplace_back("-target");
        args.emplace_back(triple);
    }
    std::unique_ptr<clang::ASTUnit> ast =
        clang::tooling::buildASTFromCodeWithArgs(llvm::StringRef(declaration.data(), declaration.size()), args, "llvmgen_mangle_probe.cpp");
    if (ast == nullptr) {
        return std::nullopt;
    }
    clang::ASTContext& context = ast->getASTContext();
    const clang::FunctionDecl* fn = findFunction(context.getTranslationUnitDecl(), functionName);
    if (fn == nullptr) {
        return std::nullopt;
    }
    std::unique_ptr<clang::MangleContext> mangle(context.createMangleContext());
    if (mangle == nullptr) {
        return std::nullopt;
    }
    std::string out;
    llvm::raw_string_ostream os(out);
    mangle->mangleName(clang::GlobalDecl(fn), os);
    os.flush();
    if (out.empty()) {
        return std::nullopt;
    }
    return out;
}

} // namespace trust::llvmgen
