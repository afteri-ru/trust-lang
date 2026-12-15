// LLVM IR -> object file emission via TargetMachine (in-process, no external compiler).
#include "llvmgen/llvmgen.hpp"

#include "llvm/IR/LLVMContext.h"
#include "llvm/IR/LegacyPassManager.h"
#include "llvm/IR/Module.h"
#include "llvm/IRReader/IRReader.h"
#include "llvm/MC/TargetRegistry.h"
#include "llvm/Support/CodeGen.h"
#include "llvm/Support/FileSystem.h"
#include "llvm/Support/MemoryBuffer.h"
#include "llvm/Support/SourceMgr.h"
#include "llvm/Support/TargetSelect.h"
#include "llvm/Support/raw_ostream.h"
#include "llvm/Target/TargetMachine.h"
#include "llvm/Target/TargetOptions.h"
#include "llvm/TargetParser/Triple.h"

#include <memory>
#include <mutex>
#include <string>
#include <system_error>

namespace trust::llvmgen {

namespace {

void initializeTargets() {
    static std::once_flag once;
    std::call_once(once, [] {
        llvm::InitializeAllTargetInfos();
        llvm::InitializeAllTargets();
        llvm::InitializeAllTargetMCs();
        llvm::InitializeAllAsmParsers();
        llvm::InitializeAllAsmPrinters();
    });
}

} // namespace

bool emitObject(const std::string& irText, const std::string& triple, const std::string& outputPath, std::string& error) {
    if (triple.empty()) {
        error = "target triple is empty";
        return false;
    }
    initializeTargets();
    const llvm::Triple parsedTriple(triple);
    std::string targetError;
    const llvm::Target* target = llvm::TargetRegistry::lookupTarget(parsedTriple, targetError);
    if (target == nullptr) {
        error = "cannot find LLVM target for '" + triple + "': " + targetError;
        return false;
    }
    llvm::TargetOptions options;
    std::unique_ptr<llvm::TargetMachine> machine(target->createTargetMachine(parsedTriple, "generic", "", options, llvm::Reloc::PIC_));
    if (!machine) {
        error = "cannot create LLVM TargetMachine for '" + triple + "'";
        return false;
    }

    llvm::LLVMContext context;
    llvm::SMDiagnostic diagnostic;
    std::unique_ptr<llvm::Module> module = llvm::parseIR(llvm::MemoryBufferRef(irText, "trust-ir"), diagnostic, context);
    if (!module) {
        std::string message;
        llvm::raw_string_ostream os(message);
        diagnostic.print("llvmgen", os);
        os.flush();
        error = "cannot parse LLVM IR: " + message;
        return false;
    }
    module->setDataLayout(machine->createDataLayout());
    module->setTargetTriple(parsedTriple);

    std::error_code ec;
    llvm::raw_fd_ostream dest(outputPath, ec, llvm::sys::fs::OF_None);
    if (ec) {
        error = "cannot open object output '" + outputPath + "': " + ec.message();
        return false;
    }
    llvm::legacy::PassManager passManager;
    if (machine->addPassesToEmitFile(passManager, dest, nullptr, llvm::CodeGenFileType::ObjectFile)) {
        error = "LLVM target machine cannot emit an object file";
        return false;
    }
    passManager.run(*module);
    dest.flush();
    if (dest.has_error()) {
        error = "error writing object file '" + outputPath + "': " + dest.error().message();
        dest.clear_error();
        return false;
    }
    return true;
}

} // namespace trust::llvmgen
