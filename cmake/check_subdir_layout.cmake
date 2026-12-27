# cmake/check_subdir_layout.cmake
# CI-хранитель раскладки подкаталогов компонента.
#
# Правила:
#   A) реализация не лежит в корне src/<component>/ — каждый TU живёт в подкаталоге
#      ответственности. Компонент, спроектированный как один TU, объявляет ROOT_TU в СВОЁМ
#      манифесте (намерение рядом с компонентом);
#   B) каждый подкаталог src/<component>/** классифицирован: объявлен в INTERNAL_DIRS или
#      PUBLIC_DIRS манифеста (объявленный подкаталог рекурсивен);
#   E) объявленный подкаталог существует (в include/ или в src/) и не вложен в подкаталог другого вида.
#
# Исключений нет: корневой TU допустим только у компонента с ROOT_TU в манифесте.
#
# Использование: cmake -DROOT=<корень> -P cmake/check_subdir_layout.cmake

include("${CMAKE_CURRENT_LIST_DIR}/guard_common.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/component_manifest.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/internal_dirs.cmake")

guard_begin(subdir_layout_guard)

guard_components(_components)
if(NOT _components)
    message(FATAL_ERROR "subdir_layout_guard: не найдено ни одного компонента в ${ROOT}/include")
endif()

foreach(_component IN LISTS _components)
    set(_include_dir "${ROOT}/include/${_component}")
    set(_src_dir "${ROOT}/src/${_component}")
    set(_manifest "${_include_dir}/CMakeLists.txt")
    trust_manifest_parse("${_manifest}" M)

    # -- E) объявленные подкаталоги: существуют и не конфликтуют ----------------
    foreach(_dir IN LISTS M_PUBLIC_DIRS)
        if(NOT IS_DIRECTORY "${_include_dir}/${_dir}")
            guard_violation("include/${_component}/CMakeLists.txt: публичный подкаталог '${_dir}' "
                            "отсутствует в include/${_component}/")
        endif()
    endforeach()
    foreach(_dir IN LISTS M_INTERNAL_DIRS)
        if(NOT IS_DIRECTORY "${_include_dir}/${_dir}" AND NOT IS_DIRECTORY "${_src_dir}/${_dir}")
            guard_violation("include/${_component}/CMakeLists.txt: internal-подкаталог '${_dir}' "
                            "отсутствует и в include/${_component}/, и в src/${_component}/")
        endif()
    endforeach()
    foreach(_dir IN LISTS M_PUBLIC_DIRS M_INTERNAL_DIRS)
        foreach(_other IN LISTS M_PUBLIC_DIRS M_INTERNAL_DIRS)
            if(_dir STREQUAL _other OR NOT _dir MATCHES "^${_other}/")
                continue()
            endif()
            trust_subdir_classify(_kind "${M_PUBLIC_DIRS}" "${M_INTERNAL_DIRS}" "${_dir}")
            trust_subdir_classify(_other_kind "${M_PUBLIC_DIRS}" "${M_INTERNAL_DIRS}" "${_other}")
            if(NOT _kind STREQUAL _other_kind)
                guard_violation("include/${_component}/CMakeLists.txt: подкаталог '${_dir}' (${_kind}) "
                                "вложен в подкаталог другого вида '${_other}' (${_other_kind})")
            endif()
        endforeach()
    endforeach()

    # -- A) реализация вне корня src/<component>/ ------------------------------
    file(GLOB _root_tu "${_src_dir}/*.cpp")
    foreach(_tu IN LISTS _root_tu)
        get_filename_component(_tu_name "${_tu}" NAME)
        if(NOT M_ROOT_TU)
            guard_violation("src/${_component}/${_tu_name}: TU лежит в корне компонента — "
                            "перенесите его в подкаталог ответственности либо объявите ROOT_TU "
                            "в манифесте компонента")
        endif()
    endforeach()

    # -- B) подкаталоги src классифицированы ------------------------------------
    if(IS_DIRECTORY "${_src_dir}")
        file(GLOB_RECURSE _src_subdirs LIST_DIRECTORIES true "${_src_dir}/*")
        foreach(_sub IN LISTS _src_subdirs)
            if(NOT IS_DIRECTORY "${_sub}")
                continue()
            endif()
            file(RELATIVE_PATH _rel "${_src_dir}" "${_sub}")
            trust_subdir_classify(_kind "${M_PUBLIC_DIRS}" "${M_INTERNAL_DIRS}" "${_rel}")
            if(_kind STREQUAL "unknown")
                guard_violation("src/${_component}/${_rel}/: каталог не объявлен ни в INTERNAL_DIRS, "
                                "ни в PUBLIC_DIRS (подкаталог ответственности должен быть явным)")
            endif()
        endforeach()
    endif()
endforeach()

guard_end("раскладка подкаталогов: реализация вне корня, подкаталоги объявлены")

