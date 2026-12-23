# cmake/compiler_flags.cmake
# Глобальные настройки компиляции/линковки проекта и интерфейсные цели include-путей.
# Подключается из корневого CMakeLists.txt ПОСЛЕ project().

# -- Global settings --
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# -- Symlink compile_commands.json into project root for clang-tidy --
if(NOT EXISTS "${CMAKE_SOURCE_DIR}/compile_commands.json")
    file(CREATE_LINK "${CMAKE_BINARY_DIR}/compile_commands.json"
         "${CMAKE_SOURCE_DIR}/compile_commands.json" SYMBOLIC)
endif()
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})

# -- Strict compile options --
# NOTE: These flags apply to ALL project code via add_compile_options.
# Exceptions are made for:
#   - System/external headers: marked as SYSTEM include directories
#     (see cmake/dependencies.cmake and component CMakeLists.txt)
#   - Generated files (lexer.yy.cpp, parser.yy.cpp): use
#     set_source_files_properties(... COMPILE_OPTIONS "-Wno-old-style-cast")
#     (see include/syntax/CMakeLists.txt, test/unit/CMakeLists.txt)
#   - test/unit/unit_tests: additional -Wno-unused-result
# Подавление предупреждений НЕ публикуется в зависимые компоненты
# (PUBLIC_COMPILE_OPTIONS для -Wno-error* запрещён: GN public_configs/configs).
add_compile_options(
    -Werror
    -Wold-style-cast
    -Wreorder
    -Wnon-virtual-dtor
    -Woverloaded-virtual
)

# -- Linker options --
# -rdynamic нужен для backtrace_symbols() - чтобы видеть имена функций
# в стеке вызовов. Применяем ко всем исполняемым файлам.
set(CMAKE_EXE_LINKER_FLAGS "${CMAKE_EXE_LINKER_FLAGS} -rdynamic")

# -- lld linker (fallback на системный bfd) --
# Измерение (Debug, llvm-24): линковка unit_tests bfd ~5.7s против lld ~0.8s.
# Берём АБСОЛЮТНЫЙ путь: clang выводит lld по имени из своего каталога LLVM, но в Debian
# `ld.lld` в PATH нет (есть ld.lld-<версия>), поэтому по имени могут быть расхождения.
find_program(TRUST_LD_LLD NAMES "ld.lld" "ld.lld-${CLANG_VERSION}"
             HINTS "/usr/lib/llvm-${CLANG_VERSION}/bin" "/usr/local/lib/llvm-${CLANG_VERSION}/bin")
if(TRUST_LD_LLD)
    set(CMAKE_EXE_LINKER_FLAGS    "${CMAKE_EXE_LINKER_FLAGS} -fuse-ld=${TRUST_LD_LLD}")
    set(CMAKE_SHARED_LINKER_FLAGS "${CMAKE_SHARED_LINKER_FLAGS} -fuse-ld=${TRUST_LD_LLD}")
    message(STATUS "Linker:     ${TRUST_LD_LLD}")
else()
    message(STATUS "Linker: lld не найден, используется системный линкер (bfd)")
endif()

# -- Interface targets --
# `trust/…` — контракт представления ([representation.versioned-with-compiler]): заголовки include/runtime/trust доступны как `trust/…`.
# `<build>/include` — сгенерированный пакетный namespace (trust/version.h и пр.).
# Эти пути всеобщи ПО ЗАМЫСЛУ и не являются «проходом» между компонентами: внутренние заголовки
# компонентов через них недоступны (см. cmake/header_view.cmake).
add_library(trust_contract_include_dirs INTERFACE)
target_include_directories(trust_contract_include_dirs INTERFACE
    "${PROJECT_INCLUDE_DIR}/runtime" "${CMAKE_BINARY_DIR}/include")

# -- Unified LLVM system include target --
# `-idirafter` (not `-isystem`): with clang++ over libstdc++ an `-isystem` LLVM dir
# shadows <cxxabi.h> with LLVM's libc++abi header; gtest (which includes <cxxabi.h>) then
# fails with conflicting __cxa_init_primary_exception declarations. LLVM headers remain
# available, but standard-library headers are searched first.
add_library(trust_llvm_dirs INTERFACE)
foreach(_llvm_include IN LISTS LLVM_INCLUDE_DIRS)
    target_compile_options(trust_llvm_dirs INTERFACE "-idirafter" "${_llvm_include}")
endforeach()