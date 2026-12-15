#include <gtest/gtest.h>

#include "pipeline/backend_loader.hpp"
#include "utils/string_interner.hpp"

int main(int argc, char** argv) {
    ::testing::InitGoogleTest(&argc, argv);

    // Backend plugins (libtrust-cpp.so) must be loaded before the first Context freezes the
    // diagnostics registry (see pipeline/backend/backend_plugin.hpp).
    [[maybe_unused]] trust::backend::BackendBootstrap backend_bootstrap;

    // Юнит-тесты создают синтетические AST-узлы/символы вне компиляции (нет Pipeline::run).
    // Это явное объявление: интернирование идёт в процессный пул; внутри прогона активный
    // StringInternerScope (Parser/Pipeline) перекрывает его.
    trust::ManualInternerScope manualInternerScope;

#ifdef BUILD_USING_MODULE
    const char* build_mode = " as module";
#else
    const char* build_mode = "";
#endif
    printf("Running main()%s from %s\n", build_mode, __FILE__);
    testing::InitGoogleTest(&argc, argv);

    // #0  __GI___libc_free (mem=0x1) at malloc.c:3102
    // #1  0x00007fffe3d0c113 in llvm::cl::Option::~Option() () from ../contrib/libtorch/lib/libtorch_cpu.so
    // #2  0x00007fffd93eafde in __cxa_finalize (d=0x7ffff6c74000) at cxa_finalize.c:83
    // #3  0x00007fffe0b80723 in __do_global_dtors_aux () from ../contrib/libtorch/lib/libtorch_cpu.so
    // #4  0x00007fffffffdd80 in ?? ()
    // #5  0x00007ffff7fe0f6b in _dl_fini () at dl-fini.c:138

    // #0  0x00000000c0200000 in ?? ()
    // #1  0x00007fffda7b844f in ?? () from /lib/x86_64-linux-gnu/libLLVM-13.so.1
    // #2  0x00007fffd95ecfde in __cxa_finalize (d=0x7fffdf9a0ba0) at cxa_finalize.c:83
    // #3  0x00007fffda743cd7 in ?? () from /lib/x86_64-linux-gnu/libLLVM-13.so.1
    // #4  0x00007fffffffdd80 in ?? ()
    // #5  0x00007ffff7fe0f6b in _dl_fini () at dl-fini.c:138

    // При завершении приложения происходит Segmentation fault из-за двойного освобожнения памяти статической переменой
    // llvm::cl::Option::~Option() во время выгрузки динамически библиотек libLLVM или libtorch_cpu
    // Чтобы убрать этот coredump вместо нормального завершения main вызываю _exit, чтобы
    // все остальные функции освобождения памяти не вызывались при завершении процесса.

    return RUN_ALL_TESTS();
    //_exit(RUN_ALL_TESTS());
}
