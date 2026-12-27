# cmake/project_options.cmake
# Опции сборки и режимы проекта (release|dev), второй компилятор целевой матрицы ([target.executability]),
# трассировка, отладочная информация, severity clean-tree, пути libtorch, файлы расширения.
# Подключается ПОСЛЕ cmake/version.cmake (TRUST_IS_RELEASE — единственный источник режима).

# -- Options --
# The tensor runtime loader (libtrust_tensor.so) is built and shipped ALWAYS, without a build switch;
# the compiler is torch-agnostic and compiles tensor programs unconditionally. The provider plugins
# (libtrust-tensor-torch-<suffix>-<abi>.so) link their own libtorch tree; libtorch is a BUILD prerequisite
# (headers) of the plugins AND a RUNTIME dependency of a loaded plugin (resolved by the loader via
# standard paths + TRUST_TENSOR_PATH / --trust:tensor-path=). libtorch is vendored under contrib/
# (git-ignored) and fetched at CONFIGURE time by the CMake mechanism in cmake/vendor_deps.cmake — not a
# shell script and not the build directory.
option(WITH_SOLVER "Enable SMT solver (Z3) for formal verification (only meaningful with TRUST_BUILD_SMT_BACKEND=ON)" OFF)
# -- SMT backend (runtime plugin libtrust-smt.so) --
# The SMT/verification backend is optional and OFF by default. When OFF, the plugin
# `trust_backend_smt` (libtrust-smt.so), the `solver` component's implementation and its tests are
# excluded; `--solver-mode` / `--verify` are rejected fail-closed at runtime. When ON, the plugin is
# built (WITH_SOLVER=ON additionally links Z3 into it). trustc has no link-time dependency on it.
option(TRUST_BUILD_SMT_BACKEND "Build the SMT backend plugin (libtrust-smt.so) and its tests" OFF)
# Distribution artifacts (VSIX / archive + .deb) are part of the default build only in release
# builds, so their option defaults follow the release-mode flag; they can still be forced on a
# dev build (-DTRUST_BUILD_VSIX=ON / -DTRUST_BUILD_PACKAGE=ON) to run their tests.
option(TRUST_BUILD_VSIX "Build trust-lang VSIX package (requires Node.js)" ${TRUST_IS_RELEASE})
option(TRUST_BUILD_DAP "Build trust-dap debug adapter (requires GDB)" OFF)
option(TRUST_BUILD_PACKAGE "Build distribution archive and Debian package (and run their tests)" ${TRUST_IS_RELEASE})

# Build the trust-import utility (C++ header -> TrustLang interface module generator).
# It links against static Clang libraries, so its dependency is kept OFF by default in dev builds;
# release builds and distribution artifacts always ship the utility.
option(TRUST_BUILD_IMPORT_TOOL "Build the trust-import utility (requires libclang-<CLANG_VERSION>-dev)" ${TRUST_IS_RELEASE})
if(TRUST_BUILD_PACKAGE AND NOT TRUST_BUILD_IMPORT_TOOL)
    message(FATAL_ERROR "TRUST_BUILD_PACKAGE=ON requires TRUST_BUILD_IMPORT_TOOL=ON (the distribution ships trust-import)")
endif()

# -- Native LLVM backend (runtime plugin libtrust-llvm.so) --
# The native LLVM backend is optional and OFF by default: it is a runtime plugin (dlopen) that pulls
# LLVM/Clang. When OFF, the plugin `trust_backend_llvm` (libtrust-llvm.so in <build>/backends/), the
# runtime ABI shim `trust_llvm_rt`, the `find_package(Clang)` lookup and the backend's unit/lit tests
# are excluded from the build; `--backend=llvm` / `--emit-llvm` are rejected fail-closed at runtime
# (the plugin is not loaded). trustc has no link-time dependency on the plugin.
# The LLVM *library* itself stays a build dependency regardless: it is used outside the backend
# (MD5/ArrayRef/target parser in utils/sourcemap/target).
option(TRUST_BUILD_LLVM_BACKEND "Build the native LLVM backend (llvmgen + libtrust-llvm.so) and its tests" OFF)

# -- Heavy lit phase (compile+link+run) --
# A heavy lit test keeps its light `--emit-cpp` + `%FileCheck` phase always-on; only the compile+link+run
# phase is wrapped with the `%run-if-full` substitution, which executes it only in a full run. TRUST_LIT_FULL
# drives that helper via the environment (lit.cfg.py sets TRUST_LIT_FULL=1/0). Default: dev fast (heavy
# phase skipped), release full (heavy phase ALWAYS runs; disabling is a configuration error — AGENTS §5).
# Declared HERE, not in test/lit/CMakeLists.txt: lit.cfg.py is configured in cmake/generate_files.cmake,
# which runs BEFORE the test subdirectories are added, so the value must exist at that point.
if(TRUST_IS_RELEASE)
    set(_trust_lit_full_default ON)
else()
    set(_trust_lit_full_default OFF)
endif()
option(TRUST_LIT_FULL "Run the heavy lit tail (native-build tests) in full" ${_trust_lit_full_default})
if(TRUST_IS_RELEASE AND NOT TRUST_LIT_FULL)
    message(FATAL_ERROR
        "TRUST_LIT_FULL=OFF недопустим в release-сборке: тяжёлые lit-тесты обязательны (полный прогон)")
endif()

# -- Второй компилятор целевой матрицы ([target.executability]) --
# Целевая матрица — основной компилятор (clang) + второй (g++), стандарт берётся из целевого
# контракта. Отсутствие компилятора — ОШИБКА конфигурации, а не тихий пропуск lit-кейса
# (AGENTS.md §10); ось отключается только явно: -DTRUST_SECOND_CXX=none.
set(TRUST_SECOND_CXX "" CACHE STRING
    "Путь ко второму компилятору целевой матрицы (по умолчанию auto-detect g++; 'none' — ось отключена)")
if(TRUST_SECOND_CXX STREQUAL "")
    find_program(_trust_second_cxx_auto NAMES g++-13 g++-14 g++-15 g++)
    if(_trust_second_cxx_auto)
        set(TRUST_SECOND_CXX "${_trust_second_cxx_auto}")
    endif()
endif()
if(NOT TRUST_SECOND_CXX STREQUAL "none" AND NOT EXISTS "${TRUST_SECOND_CXX}")
    message(FATAL_ERROR
        "Второй компилятор целевой матрицы не найден (TRUST_SECOND_CXX='${TRUST_SECOND_CXX}').\n"
        "Установите g++ или задайте путь: -DTRUST_SECOND_CXX=/path/to/g++; "
        "отключить ось явно: -DTRUST_SECOND_CXX=none")
endif()

# -- Compiler debug tracing (two levels: C++ TRUST_DEBUG/TRUST_SCOPE and TrustLang @__DEBUG__/@__DEBUG_SCOPE__) --
# TRUST_TRACE_ENABLED=1 in dev builds, 0 in release: at 0 the C++ macros are compiled out entirely
# (arguments not evaluated) and the TrustLang system macros produce no output (a warning instead).
set(_trust_trace_default ON)
if(TRUST_IS_RELEASE)
    set(_trust_trace_default OFF)
endif()
option(TRUST_ENABLE_TRACE "Enable compiler debug tracing (TRUST_TRACE_ENABLED)" ${_trust_trace_default})
if(TRUST_ENABLE_TRACE)
    add_compile_definitions(TRUST_TRACE_ENABLED=1)
else()
    add_compile_definitions(TRUST_TRACE_ENABLED=0)
endif()

# -- C++ debug information (Debug builds) --
# fine — полный -g (по умолчанию, текущее поведение); gmlt — только line-tables (-gmlt: сборка
# быстрее/легче, в отладчике нет локальных переменных); none — без отладочной информации.
set(TRUST_BUILD_DEBUG_INFO "fine" CACHE STRING "C++ debug info level: fine | gmlt | none")
set_property(CACHE TRUST_BUILD_DEBUG_INFO PROPERTY STRINGS fine gmlt none)
if(NOT TRUST_BUILD_DEBUG_INFO MATCHES "^(fine|gmlt|none)$")
    message(FATAL_ERROR
        "TRUST_BUILD_DEBUG_INFO: ожидается fine, gmlt или none (получено '${TRUST_BUILD_DEBUG_INFO}')")
endif()
if(TRUST_BUILD_DEBUG_INFO STREQUAL "gmlt")
    string(REPLACE "-g" "-gmlt" CMAKE_CXX_FLAGS_DEBUG "${CMAKE_CXX_FLAGS_DEBUG}")
elseif(TRUST_BUILD_DEBUG_INFO STREQUAL "none")
    set(CMAKE_CXX_FLAGS_DEBUG "")
endif()

# -- Clean-tree pre-check severity for artifact targets (package / deb / VSIX) --
# Artifacts that embed VERSION/TRUST_VERSION must correspond to a committed state: hard error in
# release builds (artifacts in the default build), warning when force-enabled on a dev build.
# require_clean_tree.cmake.in is configured once here; referenced by cmake/package.cmake and
# include/vscode/CMakeLists.txt.
if(TRUST_IS_RELEASE)
    set(TRUST_CLEAN_SEVERITY "error")
else()
    set(TRUST_CLEAN_SEVERITY "warning")
endif()
configure_file(
    ${CMAKE_SOURCE_DIR}/cmake/require_clean_tree.cmake.in
    ${CMAKE_BINARY_DIR}/cmake/require_clean_tree.cmake
    @ONLY
)

# -- libtorch (tensor provider plugin build prerequisite) --
# libtorch is vendored under contrib/ (git-ignored) and fetched at CONFIGURE time by the CMake
# mechanism in cmake/vendor_deps.cmake (no shell script). The provider plugins each link their own
# tree (cmake/runtime_targets.cmake); the compiler-side consumers (torch PCH, unit tests) use the
# PRIMARY variant (cpu, deterministic). libtorch is a BUILD prerequisite of the plugins AND a
# RUNTIME dependency of a loaded plugin: the loader resolves it via standard paths +
# TRUST_TENSOR_PATH / `--trust:tensor-path=` (never a compiled-in path). It is NOT a compile-time
# capability of programs: the generated program only links the plugin loader.
set(LIBTORCH_ROOT "${TRUST_VENDOR_DIR}/libtorch-${TRUST_PRIMARY_TORCH_VARIANT}")
set(LIBTORCH_INCLUDE_DIRS
    ${LIBTORCH_ROOT}/include
    ${LIBTORCH_ROOT}/include/torch/csrc/api/include
)
set(LIBTORCH_LIB_DIRS ${LIBTORCH_ROOT}/lib)

# -- Project metadata and extension sources --
set(TRUST_LICENSE "LGPL+commercial")
set(_trust_ext_dir "${CMAKE_SOURCE_DIR}/include/vscode/extensions/trust-lang")
configure_file("${_trust_ext_dir}/package.json.in" "${_trust_ext_dir}/package.json" @ONLY)
configure_file("${_trust_ext_dir}/package-lock.json.in" "${_trust_ext_dir}/package-lock.json" @ONLY)