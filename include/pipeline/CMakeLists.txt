# include/pipeline/CMakeLists.txt
# Pipeline - transpiler pipeline library + CLI executable `trustc`.

set(SYNTAX_GEN_DIR "${CMAKE_BINARY_DIR}/syntax")

trust_component(pipeline
    INTERNAL_DIRS cli commands
    PUBLIC_DIRS paths backend dsl modules run sourcemap
    PUBLIC_HEADERS pipeline.hpp cli.hpp commands.hpp backend_loader.hpp
    SOURCES
        run/pipeline.cpp commands/commands.cpp cli/cli.cpp
        backend/backend_stage.cpp backend/backend_plugin.cpp
        backend/backend_prepare.cpp backend/backend_verify.cpp backend/backend_noop.cpp backend/artifact_writer.cpp
        dsl/dsl.cpp modules/modules.cpp modules/artifacts.cpp paths/paths.cpp run/run.cpp run/phases.cpp run/emit_output.cpp sourcemap/source_map.cpp
    LINK_PUBLIC
        solver_lib driver_lib symbols_lib ir_lib session_lib semantic_lib representation_lib trust_contract_include_dirs
    LINK_PRIVATE
        target_lib
        # Стадия `Optimize` вызывается только реализацией (src/pipeline/run/phases.cpp); в публичных
        # заголовках pipeline её нет (там — только контракт факта `representation`).
        optimize_lib
        # package/package.hpp + manifest.hpp используются только реализацией pipeline
        # (src/pipeline/**), в публичных заголовках pipeline их нет -> PRIVATE.
        package_lib
        verify_lib syntax_lib module_loader_lib
        trust_llvm_dirs
        ${CMAKE_DL_LIBS}
    # build/include (для trust/version.h) приходит транзитивно через trust_contract_include_dirs.
    # generated/ — байтовый .inc текста LICENSE (cmake/embed_assets.cmake).
    INCLUDE_PRIVATE ${SYNTAX_GEN_DIR} ${CMAKE_BINARY_DIR}/generated
    # Syntax headers trigger -Wswitch and old-style-cast warnings - suppress them
    COMPILE_OPTIONS -Wno-error=switch -Wno-error=old-style-cast
    DEPENDS generate_makefile_header gen_syntax_parsers
)

# The `Llvm` stage body lives in the runtime plugin libtrust-llvm.so (`BackendAbi::stages`, [backend.boundary-by-tool]);
# the host keeps only the stage row (request predicate `stages.hpp::slotRequested`) — no
# `llvmgen` include/link in the host.

# LICENSE встраивается байтовым массивом (cmake/embed_assets.cmake): стандартный C++, поэтому
# source_map.cpp собирается любым компилятором C++23.
trust_embed_asset("${CMAKE_BINARY_DIR}/generated/pipeline/license_bytes.inc" FILE "${CMAKE_SOURCE_DIR}/LICENSE")
# Ассеты stdlib здесь не вшиваются: prelude читается из пакета `share/trust/stdlib.trust`
# через package::readResourcePackageEntry (см. run/pipeline.cpp).
