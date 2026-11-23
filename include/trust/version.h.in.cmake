#pragma once

#define TRUST_VERSION_MAJOR @TRUST_VERSION_MAJOR@
#define TRUST_VERSION_MINOR @TRUST_VERSION_MINOR@
#define TRUST_VERSION_PATCH @TRUST_VERSION_PATCH@

// Clean release number, e.g. "0.6.0" (no git hash).
#define TRUST_VERSION_SHORT "@TRUST_VERSION_SHORT@"

#define TRUST_GIT_HASH "@TRUST_GIT_HASH@"

// Full identifying string, always with the git hash, e.g. "0.6.0-<git_hash>".
#define TRUST_VERSION_FULL "@TRUST_VERSION_FULL@"

// Effective version selected by the build mode (cmake/version.cmake):
//   release -> TRUST_VERSION_SHORT (no git hash),
//   dev     -> TRUST_VERSION_FULL (with git hash).
#define TRUST_VERSION "@TRUST_VERSION@"

// Tensor backend plugin ABI major: interface version of runtime/backends/tensor_backend.hpp.
// Owned ONCE here; encoded in the plugin SONAME (libtrust_tensor_torch_<variant>.so.<major>) and
// validated by the loader at load time. Independent of TRUST_VERSION_MAJOR (R48 representation
// contract): the plugin interface may evolve on its own cadence.
#define TRUST_TENSOR_BACKEND_ABI_MAJOR @TRUST_TENSOR_BACKEND_ABI_MAJOR@

#define TRUST_DATE_BUILD "@TRUST_DATE_BUILD@"
