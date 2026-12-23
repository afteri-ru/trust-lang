#pragma once

// Компилятор C++ по умолчанию (из конфигурации CMake). Нейтральный сгенерированный заголовок
// пакета `trust`: значение нужно драйверу/CLI (`PipelineOpts::compiler`), но не принадлежит
// компоненту `toolchain` (иначе `pipeline` зависел бы от него — [toolchain.outside-pipeline]/[component.acyclic-graph]).
#define TRUST_DEFAULT_COMPILER "@CMAKE_CXX_COMPILER@"
