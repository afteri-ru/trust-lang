# cmake/check_public_api.cmake
# CI-хранитель публичного API компонента.
#
# Правила:
#   A) каждый заголовок в КОРНЕ include/<component>/ объявлен в манифесте trust_component(PUBLIC_HEADERS),
#      либо находится в internal-подкаталоге (тогда он не публичный по определению);
#   C) каждый подкаталог include/<component>/ объявлен в INTERNAL_DIRS (детали реализации) или
#      PUBLIC_DIRS (намеренно публикуемый вложенный каталог, напр. runtime/trust).
#
# Использование: cmake -DROOT=<корень> -P cmake/check_public_api.cmake

include("${CMAKE_CURRENT_LIST_DIR}/guard_common.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/component_manifest.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/internal_dirs.cmake")

guard_begin(public_api_guard)

guard_components(_components)
if(NOT _components)
    message(FATAL_ERROR "public_api_guard: не найдено ни одного компонента в ${ROOT}/include")
endif()

# -- Include-граф больше не нужен: связь компонентов физическая (cmake/header_view.cmake).

foreach(_component IN LISTS _components)
    set(_dir "${ROOT}/include/${_component}")
    set(_cmake "${_dir}/CMakeLists.txt")

    trust_manifest_parse("${_cmake}" M)
    if(NOT M_NAME STREQUAL _component)
        guard_violation("include/${_component}/CMakeLists.txt: trust_component(${M_NAME}) не совпадает с каталогом")
    endif()

    # -- A) все заголовки корня объявлены ---------------------------------
    file(GLOB _root_headers "${_dir}/*.h" "${_dir}/*.hpp")
    foreach(_hdr_path IN LISTS _root_headers)
        get_filename_component(_hdr "${_hdr_path}" NAME)
        if(NOT _hdr IN_LIST M_PUBLIC_HEADERS)
            guard_violation("include/${_component}/${_hdr}: заголовок корня не объявлен в PUBLIC_HEADERS "
                            "(публичный API объявляется явно, детали — в INTERNAL_DIRS)")
        endif()
    endforeach()
    foreach(_hdr IN LISTS M_PUBLIC_HEADERS)
        if(NOT EXISTS "${_dir}/${_hdr}")
            guard_violation("include/${_component}/${_hdr}: объявлен в PUBLIC_HEADERS, но файла нет в корне компонента")
        endif()
    endforeach()

    # -- C) все подкаталоги классифицированы (рекурсивно) -------------------
    # Объявленный подкаталог рекурсивен: вложенный каталог внутри него классифицируется по
    # самому длинному объявленному префиксу, поэтому отдельного объявления не требует.
    file(GLOB_RECURSE _subdirs LIST_DIRECTORIES true "${_dir}/*")
    foreach(_sub IN LISTS _subdirs)
        if(NOT IS_DIRECTORY "${_sub}")
            continue()
        endif()
        file(RELATIVE_PATH _subrel "${_dir}" "${_sub}")
        trust_subdir_classify(_sub_kind "${M_PUBLIC_DIRS}" "${M_INTERNAL_DIRS}" "${_subrel}")
        if(_sub_kind STREQUAL "unknown")
            guard_violation("include/${_component}/${_subrel}/: подкаталог не объявлен ни в INTERNAL_DIRS, ни в PUBLIC_DIRS")
        endif()
    endforeach()

endforeach()

guard_end("публичный API компонентов должен быть объявлен и полон; подкаталоги — классифицированы")
