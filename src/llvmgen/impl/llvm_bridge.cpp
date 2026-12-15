// LLVM IR building (scalar subset) — implementation of the plain-API IrBridge inside libtrust-llvm.so.
#include "llvmgen/impl/llvm_bridge.hpp"

#include "llvm/IR/Constants.h"
#include "llvm/IR/DerivedTypes.h"
#include "llvm/IR/Function.h"
#include "llvm/IR/GlobalVariable.h"
#include "llvm/IR/IRBuilder.h"
#include "llvm/IR/LLVMContext.h"
#include "llvm/IR/Module.h"
#include "llvm/IR/Verifier.h"
#include "llvm/Support/raw_ostream.h"
#include "llvm/TargetParser/Triple.h"

#include <memory>
#include <string>
#include <utility>

namespace trust::llvmgen {

namespace {

llvm::Type* scalarToLlvm(llvm::LLVMContext& ctx, ScalarKind kind) {
    switch (kind) {
    case ScalarKind::Int32:
        return llvm::Type::getInt32Ty(ctx);
    case ScalarKind::Int64:
        return llvm::Type::getInt64Ty(ctx);
    case ScalarKind::Bool:
        return llvm::Type::getInt1Ty(ctx);
    case ScalarKind::Char:
        return llvm::Type::getInt8Ty(ctx);
    case ScalarKind::Void:
        break;
    }
    return llvm::Type::getVoidTy(ctx);
}

} // namespace

struct IrBridge::Impl {
    llvm::LLVMContext ctx;
    std::string triple;
    std::unique_ptr<llvm::Module> module;
    std::unique_ptr<llvm::IRBuilder<>> builder;
    llvm::Function* entry = nullptr;
    llvm::Type* returnType = nullptr;

    explicit Impl(std::string tripleText)
    : triple(std::move(tripleText))
    , module(std::make_unique<llvm::Module>("trust", ctx)) {
        module->setTargetTriple(llvm::Triple(triple));
    }
};

IrBridge::IrBridge(std::string triple)
: m_impl(new Impl(std::move(triple))) {
}

IrBridge::~IrBridge() {
    delete m_impl;
}

bool IrBridge::beginFunction(const std::string& name, ScalarKind returnKind, std::string& error) {
    if (m_impl->entry != nullptr) {
        error = "entry function is already defined";
        return false;
    }
    m_impl->returnType = scalarToLlvm(m_impl->ctx, returnKind);
    llvm::FunctionType* fnType = llvm::FunctionType::get(m_impl->returnType, /*isVarArg=*/false);
    m_impl->entry = llvm::Function::Create(fnType, llvm::Function::ExternalLinkage, name, m_impl->module.get());
    return true;
}

void IrBridge::beginBody() {
    llvm::BasicBlock* block = llvm::BasicBlock::Create(m_impl->ctx, "entry", m_impl->entry);
    m_impl->builder = std::make_unique<llvm::IRBuilder<>>(block);
}

bool IrBridge::emitPrintLiteral(std::string_view bytes, const std::string& printSymbol, std::string& error) {
    if (m_impl->builder == nullptr) {
        error = "IR builder has no active function body";
        return false;
    }
    llvm::Constant* stringValue = llvm::ConstantDataArray::getString(m_impl->ctx, llvm::StringRef(bytes.data(), bytes.size()), /*AddNull=*/true);
    auto* global =
        new llvm::GlobalVariable(*m_impl->module, stringValue->getType(), /*isConstant=*/true, llvm::GlobalValue::PrivateLinkage, stringValue, ".str");
    llvm::Function* printFn = m_impl->module->getFunction(printSymbol);
    if (printFn == nullptr) {
        llvm::Type* charPtr = llvm::PointerType::getUnqual(m_impl->ctx);
        llvm::FunctionType* printType = llvm::FunctionType::get(llvm::Type::getVoidTy(m_impl->ctx), {charPtr}, /*isVarArg=*/false);
        printFn = llvm::Function::Create(printType, llvm::Function::ExternalLinkage, printSymbol, m_impl->module.get());
    }
    m_impl->builder->CreateCall(printFn, {global});
    return true;
}

bool IrBridge::emitReturnInt(std::int64_t value, std::string& error) {
    if (m_impl->builder == nullptr || m_impl->returnType == nullptr) {
        error = "IR builder has no active function body";
        return false;
    }
    if (!m_impl->returnType->isIntegerTy()) {
        error = "integer return in a non-integer function";
        return false;
    }
    m_impl->builder->CreateRet(
        llvm::ConstantInt::get(static_cast<llvm::IntegerType*>(m_impl->returnType), static_cast<std::uint64_t>(value), /*isSigned=*/true));
    return true;
}

bool IrBridge::emitReturnVoid(std::string& error) {
    if (m_impl->builder == nullptr || m_impl->returnType == nullptr) {
        error = "IR builder has no active function body";
        return false;
    }
    if (!m_impl->returnType->isVoidTy()) {
        error = "void return in a non-void function";
        return false;
    }
    m_impl->builder->CreateRetVoid();
    return true;
}

bool IrBridge::emitMainWrapper(std::string& error) {
    if (m_impl->entry == nullptr) {
        error = "main wrapper requires an entry function";
        return false;
    }
    if (m_impl->module->getFunction("main") != nullptr) {
        return true;
    }
    llvm::Type* i32 = llvm::Type::getInt32Ty(m_impl->ctx);
    llvm::FunctionType* mainType = llvm::FunctionType::get(i32, /*isVarArg=*/false);
    llvm::Function* mainFn = llvm::Function::Create(mainType, llvm::Function::ExternalLinkage, "main", m_impl->module.get());
    llvm::BasicBlock* block = llvm::BasicBlock::Create(m_impl->ctx, "entry", mainFn);
    llvm::IRBuilder<> builder(block);
    llvm::CallInst* result = builder.CreateCall(m_impl->entry);
    if (m_impl->entry->getReturnType()->isVoidTy()) {
        builder.CreateRet(llvm::ConstantInt::get(i32, 0));
    } else if (m_impl->entry->getReturnType()->isIntegerTy(32)) {
        builder.CreateRet(result);
    } else if (m_impl->entry->getReturnType()->isIntegerTy(64)) {
        builder.CreateRet(builder.CreateTrunc(result, i32));
    } else {
        builder.CreateRet(llvm::ConstantInt::get(i32, 0));
    }
    return true;
}

bool IrBridge::finish(std::string& out, std::string& error) {
    std::string verifyText;
    llvm::raw_string_ostream verifyOs(verifyText);
    if (llvm::verifyModule(*m_impl->module, &verifyOs)) {
        verifyOs.flush();
        error = "LLVM module verification failed: " + verifyText;
        return false;
    }
    llvm::raw_string_ostream os(out);
    m_impl->module->print(os, nullptr);
    os.flush();
    return true;
}

} // namespace trust::llvmgen
