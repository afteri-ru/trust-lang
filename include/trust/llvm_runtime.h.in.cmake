#pragma once

// Path to the LLVM-backend runtime archive (built by the project; C++ ABI shims).
// Generated at configure time; the archive is linked into programs emitted by the LLVM backend.
#define TRUST_DEFAULT_LLVM_RUNTIME_ARCHIVE "@TRUST_LLVM_RUNTIME_ARCHIVE_PATH@"
#define TRUST_DEFAULT_LLVM_LINKER "@TRUST_LLVM_LINKER@"
