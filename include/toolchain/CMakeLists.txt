# include/toolchain/CMakeLists.txt
# Слой C++-сборки: build-файлы (Makefile/build.conf), компиляция/линковка, кеш `--run`,
# поиск рантайм-библиотек и план линковки. Не зависит от `semantic`/`transpiler`/`ir`:
# вход — `toolchain::BuildRequest` (пути юнитов, рантайм-заголовки, link-libs, параметры сборки).

# Лицензия встраивается в компилятор (build-каталог и архив --emit-build-dir несут её копию).
trust_embed_asset("${CMAKE_BINARY_DIR}/include/toolchain/license.inc" FILE "${CMAKE_SOURCE_DIR}/LICENSE")

trust_component(toolchain
    PUBLIC_DIRS build
    INTERNAL_DIRS cache runtime
    PUBLIC_HEADERS build.hpp cache.hpp
    SOURCES
        build/build.cpp build/compile.cpp build/link_plan.cpp cache/run_cache.cpp
        runtime/runtime_locator.cpp
    LINK_PUBLIC driver_lib trust_contract_include_dirs
    LINK_PRIVATE package_lib utils_lib
    # Шаблон Makefile генерируется в <build>/gen/toolchain/makefile_build.hpp — приватный
    # сгенерированный каталог (НЕ контрактный корень): заголовок нужен только toolchain.
    # (см. cmake/generate_files.cmake).
    INCLUDE_PRIVATE ${CMAKE_BINARY_DIR}/gen
    DEPENDS generate_makefile_header
)
