# cmake/check_component_kind.cmake
# CI-хранитель ВИДА компонента и чистоты декларации.
#
# Правила (проверки среды сборки, AGENTS.md §16):
#   A) C++-модульные файлы (`*.cppm`) не лежат в корне include/ — каждый файл принадлежит
#      компоненту либо не существует (CMake: every source belongs to a target);
#   B) KIND компонента ∈ {library, header_contract, package_container, asset_tree, declaration};
#      по умолчанию выводится из флагов (INTERFACE → header_contract, иначе library);
#   C) KIND согласован с объявлением:
#        library           — есть SOURCES, не INTERFACE, не NO_LIB;
#        header_contract   — INTERFACE, без SOURCES, не NO_LIB;
#        package_container — INTERFACE, без SOURCES, не NO_LIB;
#        asset_tree        — NO_LIB, без SOURCES/LINK_*, без C++-кода компонента;
#        declaration       — NO_LIB, без SOURCES/LINK_*, без C++-кода компонента;
#   D) PUBLIC_COMPILE_OPTIONS не ослабляет диагностику (`-Wno-error*`, `-w`): подавление
#      предупреждений не публикуется в зависимые компоненты (GN public_configs/configs).
#
# Использование: cmake -DROOT=<корень> -P cmake/check_component_kind.cmake

include("${CMAKE_CURRENT_LIST_DIR}/guard_common.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/component_manifest.cmake")

guard_begin(component_kind_guard)

guard_components(_components)
if(NOT _components)
    message(FATAL_ERROR "component_kind_guard: не найдено ни одного компонента в ${ROOT}/include")
endif()

set(_known_kinds library header_contract package_container asset_tree declaration)

# -- A) *.cppm вне компонента ------------------------------------------------------------
file(GLOB _root_modules "${ROOT}/include/*.cppm")
foreach(_module IN LISTS _root_modules)
    get_filename_component(_module_name "${_module}" NAME)
    guard_violation("include/${_module_name}: C++-модульный файл лежит вне компонента — объявите его в манифесте компонента")
endforeach()

foreach(_component IN LISTS _components)
    set(_manifest "${ROOT}/include/${_component}/CMakeLists.txt")
    trust_manifest_parse("${_manifest}" M)

    # -- B) вид компонента ---------------------------------------------------------------
    set(_kind "${M_KIND}")
    if(_kind STREQUAL "")
        if(M_NO_LIB)
            set(_kind "declaration") # неоднозначно: NO_LIB обязан объявить KIND явно
        elseif(M_INTERFACE)
            set(_kind "header_contract")
        else()
            set(_kind "library")
        endif()
    endif()
    if(M_NO_LIB AND M_KIND STREQUAL "")
        guard_violation("include/${_component}/CMakeLists.txt: NO_LIB-компонент обязан объявить KIND (declaration|asset_tree)")
        continue()
    endif()
    if(NOT _kind IN_LIST _known_kinds)
        guard_violation("include/${_component}/CMakeLists.txt: неизвестный KIND '${_kind}' (допустимо: ${_known_kinds})")
        continue()
    endif()

    # -- C) согласованность KIND и объявления --------------------------------------------
    if(_kind STREQUAL "library")
        if(M_INTERFACE OR M_NO_LIB)
            guard_violation("include/${_component}: KIND library несовместим с INTERFACE/NO_LIB")
        endif()
        if(NOT M_SOURCES)
            guard_violation("include/${_component}: KIND library требует непустой SOURCES")
        endif()
    elseif(_kind STREQUAL "header_contract" OR _kind STREQUAL "package_container")
        if(NOT M_INTERFACE OR M_NO_LIB)
            guard_violation("include/${_component}: KIND ${_kind} требует INTERFACE и запрещает NO_LIB")
        endif()
        if(M_SOURCES)
            guard_violation("include/${_component}: KIND ${_kind} не может иметь SOURCES (единиц трансляции нет)")
        endif()
    else() # asset_tree | declaration
        if(NOT M_NO_LIB OR M_INTERFACE)
            guard_violation("include/${_component}: KIND ${_kind} требует NO_LIB (библиотечной цели нет)")
        endif()
        if(M_SOURCES OR M_LINK_PUBLIC OR M_LINK_PRIVATE)
            guard_violation("include/${_component}: KIND ${_kind} не может иметь SOURCES/LINK_*")
        endif()
        file(GLOB _code "${ROOT}/include/${_component}/*.hpp" "${ROOT}/include/${_component}/*.h")
        file(GLOB_RECURSE _src_code "${ROOT}/src/${_component}/*.cpp")
        if(_code OR _src_code)
            guard_violation("include/${_component}: KIND ${_kind} — компонент-декларация не содержит C++-кода (найдены заголовки/TU)")
        endif()
    endif()

    # -- D) подавление предупреждений не публикуется --------------------------------------
    file(READ "${_manifest}" _manifest_text)
    if(_manifest_text MATCHES "PUBLIC_COMPILE_OPTIONS[^\\n]*(-Wno-error|-w)")
        guard_violation("include/${_component}/CMakeLists.txt: PUBLIC_COMPILE_OPTIONS ослабляет диагностику "
                        "(-Wno-error/-w) — подавление предупреждений не публикуется в зависимые")
    endif()
endforeach()

guard_end("вид компонента согласован с объявлением; подавление предупреждений не публикуется")