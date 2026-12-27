# cmake/header_view.cmake
# ФИЗИЧЕСКАЯ видимость include: у каждой цели есть ровно своё дерево + публичные виды объявленных
# деп. Запрещённый #include (чужой internal-заголовок, необъявленная депа) — ОШИБКА КОМПИЛЯЦИИ,
# а не находка строкового гейта.
#
# Модель (финальная, без промежуточных опций):
#   <build>/public/<c>/   — публичный вид компонента: symlink ТОЛЬКО на PUBLIC_HEADERS и PUBLIC_DIRS
#                           из include/<c>/. Это единственное, что наследует потребитель (и ровно это
#                           уезжает в stdlib.trust).
#   <build>/view/<c>/     — собственное представление для компиляции <c>: symlink <c> -> include/<c>
#                           (полное своё дерево) + <dep> -> <build>/public/<dep>.
# Внутри компонента включения своих internal-заголовков сохраняются (своё дерево полное).
#
# Контрактные корни (намеренно всеобщие, не компонентные) — trust_contract_include_dirs.

include_guard(GLOBAL)

include("${CMAKE_CURRENT_LIST_DIR}/component_manifest.cmake")

# _trust_component_map_init(): единовременное построение карты «цель → компонент» из манифестов.
# Нужна, чтобы по LINK_* (имена целей) получить компоненты-депы независимо от порядка обработки.
function(_trust_component_map_init)
    get_property(_ready GLOBAL PROPERTY TRUST_COMPONENT_MAP_READY)
    if(_ready)
        return()
    endif()
    set_property(GLOBAL PROPERTY TRUST_COMPONENT_MAP_READY TRUE)
    file(GLOB _cmakes "${PROJECT_INCLUDE_DIR}/*/CMakeLists.txt")
    foreach(_cmake IN LISTS _cmakes)
        get_filename_component(_dir "${_cmake}" DIRECTORY)
        get_filename_component(_c "${_dir}" NAME)
        trust_manifest_parse("${_cmake}" _M)
        if(_M_NO_LIB AND _M_TARGET STREQUAL "")
            continue() # компонент без библиотечной цели
        endif()
        set(_t "${_M_TARGET}")
        if(_t STREQUAL "")
            set(_t "${_c}_lib")
        endif()
        set_property(GLOBAL PROPERTY "TRUST_TARGET_COMPONENT_${_t}" "${_c}")
    endforeach()
endfunction()

# trust_dep_components(<out_var> <target...>): компоненты среди перечисленных целей (без дублей).
function(trust_dep_components _out)
    _trust_component_map_init()
    set(_comps "")
    foreach(_t IN LISTS ARGN)
        get_property(_c GLOBAL PROPERTY "TRUST_TARGET_COMPONENT_${_t}")
        if(NOT _c STREQUAL "")
            list(APPEND _comps "${_c}")
        endif()
    endforeach()
    if(_comps)
        list(REMOVE_DUPLICATES _comps)
    endif()
    set(${_out} "${_comps}" PARENT_SCOPE)
endfunction()

# trust_public_view(<component> <out_var>): <build>/public/<component> (идемпотентно).
# Внутри — подкаталог с ИМЕНЕМ компонента: включения пишутся как "<c>/<h>", поэтому
# include-каталогом служит <build>/public/<c> (в нём лежит <c>/...).
function(trust_public_view _component _out)
    set(_dir "${CMAKE_BINARY_DIR}/public/${_component}")
    get_property(_item GLOBAL PROPERTY "TRUST_PUBLIC_VIEW_${_component}")
    if(NOT _item)
        set_property(GLOBAL PROPERTY "TRUST_PUBLIC_VIEW_${_component}" TRUE)
        set(_root "${_dir}/${_component}")
        file(MAKE_DIRECTORY "${_root}")
        trust_manifest_parse("${PROJECT_INCLUDE_DIR}/${_component}/CMakeLists.txt" _M)
        foreach(_h IN LISTS _M_PUBLIC_HEADERS)
            file(REMOVE "${_root}/${_h}")
            file(CREATE_LINK "${PROJECT_INCLUDE_DIR}/${_component}/${_h}" "${_root}/${_h}" SYMBOLIC)
        endforeach()
        foreach(_d IN LISTS _M_PUBLIC_DIRS)
            file(REMOVE "${_root}/${_d}")
            file(CREATE_LINK "${PROJECT_INCLUDE_DIR}/${_component}/${_d}" "${_root}/${_d}" SYMBOLIC)
        endforeach()
    endif()
    set(${_out} "${_dir}" PARENT_SCOPE)
endfunction()

# trust_component_view(<component> <out_var> [<dep_component>...]): <build>/view/<component>.
# Своё дерево — полностью; депы — только их ПУБЛИЧНЫЙ вид (вложенный подкаталог имени).
function(trust_component_view _component _out)
    set(_dir "${CMAKE_BINARY_DIR}/view/${_component}")
    file(MAKE_DIRECTORY "${_dir}")
    file(REMOVE "${_dir}/${_component}")
    file(CREATE_LINK "${PROJECT_INCLUDE_DIR}/${_component}" "${_dir}/${_component}" SYMBOLIC)
    foreach(_dep IN LISTS ARGN)
        trust_public_view("${_dep}" _dep_view)
        file(REMOVE "${_dir}/${_dep}")
        file(CREATE_LINK "${_dep_view}/${_dep}" "${_dir}/${_dep}" SYMBOLIC)
    endforeach()
    set(${_out} "${_dir}" PARENT_SCOPE)
endfunction()

# trust_component_attach_views(<component> <target> <interface_flag> <deps...>)
# Ставит include-каталоги физической видимости на цель компонента:
#   INTERFACE <public/<c>>            — то, что наследует потребитель;
#   PRIVATE   <view/<c>>              — компиляция компонента (только для не-INTERFACE цели).
function(trust_component_attach_views _component _target _is_interface)
    trust_dep_components(_deps ${ARGN})
    trust_public_view("${_component}" _public_view)
    if(_is_interface)
        target_include_directories("${_target}" INTERFACE "${_public_view}")
        return()
    endif()
    trust_component_view("${_component}" _self_view ${_deps})
    target_include_directories("${_target}" PRIVATE "${_self_view}")
    target_include_directories("${_target}" INTERFACE "${_public_view}")
endfunction()