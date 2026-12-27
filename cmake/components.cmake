# cmake/components.cmake
# Подключение компонентов (include/<component>/CMakeLists.txt), драйвера `trustc`,
# stdlib-пакетов (через владельца — include/stdlib) и агрегата пакетов `trust_packages`.

# Precompiled header: torch_pch (libtorch) only; project TUs always compile from fully
# explicit includes. PCH is a build helper, not a component: it lives in cmake/torch_pch.cmake.
include(${CMAKE_SOURCE_DIR}/cmake/torch_pch.cmake)

# Компонент-декларация `trust` добавляется ПЕРВЫМ (его пространство имён/заголовок версии
# используется остальными); цикл ниже пропускает его.
add_subdirectory(include/trust)

# -- trustc executable (CLI-драйвер) --
# Бинарь объявлен здесь, а НЕ в манифесте компонента: он не компонент, а программа-драйвер,
# линкующая конвейер (`pipeline_lib`) и драйвер сборки (`builddriver_lib`). Объявление вне
# компонентного манифеста — так граница «компиляционный конвейер ↔ toolchain» остаётся в модели
# компонент (физическая видимость include: cmake/header_view.cmake), а не размывается исполняемым файлом.
# Цель создаётся ДО цикла компонент: `runtime`/`stdlib`-пакеты добавляют к ней add_dependencies.
# Связывание с библиотеками — ПОСЛЕ цикла (target_link_libraries ниже).
add_executable(trustc ${TRUST_SRC_DIR}/trustc.cpp)

# -- Subdirectories (компоненты) --
# Компонент = каталог include/<component>/ с CMakeLists.txt, поэтому список
# НЕ поддерживается вручную: он выводится из дерева (CONFIGURE_DEPENDS). Порядок — алфавитный.
file(GLOB _trust_component_dirs CONFIGURE_DEPENDS
    "${CMAKE_SOURCE_DIR}/include/*/CMakeLists.txt")
list(SORT _trust_component_dirs)
foreach(_component_cmake IN LISTS _trust_component_dirs)
    get_filename_component(_component_dir "${_component_cmake}" DIRECTORY)
    get_filename_component(_component_name "${_component_dir}" NAME)
    if(_component_name STREQUAL "trust")
        continue()  # компонент-декларация добавлен выше
    endif()
    add_subdirectory("${_component_dir}")
endforeach()

# -- trustc executable: линковка (цель создана выше) --
# diag не зависит от module_loader (ModuleLoader внедряется в Context из Pipeline) и не владеет
# TypeRegistry - циклическая зависимость, требовавшая --start-group/--end-group, отсутствует.
target_link_libraries(trustc PRIVATE
    builddriver_lib
    pipeline_lib
    module_loader_lib
    diag_lib
    ast_lib
    # src/trustc.cpp напрямую включает package/package.hpp: зависимость объявляется явно
    # (pipeline_lib линкует package_lib как PRIVATE — в его публичных заголовках package нет).
    package_lib
    # src/trustc.cpp напрямую использует форматтер (`runFormatCommand`, `--format-dump-config`):
    # прямая зависимость исполняемого файла объявляется здесь, а не через транзитивную утечку.
    formatter_lib
)

# Каждый .cpp компонента зарегистрирован ровно в одном trust_component(SOURCES ...) —
# ловит TU, выпавшие из сборки после перегруппировки файлов (см. cmake/component.cmake).
trust_component_verify_sources()

# All packages (core stdlib and providers) self-register in TRUST_PACKAGE_TARGETS (see their
# CMakeLists). One aggregate target keeps distribution/test ordering free of a hardcoded
# package list; the archive itself copies the whole share/trust directory.
get_property(TRUST_PACKAGE_TARGETS GLOBAL PROPERTY TRUST_PACKAGE_TARGETS)
add_custom_target(trust_packages ALL)
if(TRUST_PACKAGE_TARGETS)
    add_dependencies(trust_packages ${TRUST_PACKAGE_TARGETS})
endif()

if(TARGET package)
    add_dependencies(package trust_packages)
endif()
if(TARGET deb)
    add_dependencies(deb trust_packages)
endif()

# The standard library package and all registered provider packages must exist before anything
# that runs the pipeline (product LSP/playground as well as the test harnesses).
add_dependencies(trust-lsp trust_packages)
add_dependencies(trust-playground trust_packages)

# -- trust-import is a regular component (include/trust_import/CMakeLists.txt);
# its Clang dependency is gated by TRUST_BUILD_IMPORT_TOOL inside the component manifest.