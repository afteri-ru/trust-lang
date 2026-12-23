# cmake/backend_targets.cmake
# Helper for building an OPTIONAL backend as a runtime plugin (dlopen) shared library.
#
# A backend plugin contains ONLY its own translation units (compiled PIC). It does NOT link the
# project static libraries: those references stay UNDEFINED and are resolved at load time from the
# host executable (trustc is linked -rdynamic). This keeps a single owner of process-global state
# (e.g. the diagnostics registry) — see .tasklog/1797355441200.md.
#
# Plugins are emitted into <build>/backends/ so the host loader (pipeline/backend/backend_plugin.cpp)
# can find them next to the executable, and a distribution can simply omit one to drop a backend.

# Public views of components whose headers a backend plugin may include (compile-time contract; [component.physical-boundary]).
# The plugin target gets its own component's full tree + these public views — not the whole include root.
set(TRUST_BACKEND_VIEW_COMPONENTS
    analysis ast attrs diag driver ir location module_api pipeline
    representation session sourcemap solver syntax target types utils
)

function(trust_add_backend_plugin _target)
    cmake_parse_arguments(P "" "OUTPUT_NAME;COMPONENT" "SOURCES;INCLUDE;SYSTEM_INCLUDE;LINK;COMPILE_DEFINITIONS;HOST;VIEW_COMPONENTS" ${ARGN})
    if(NOT P_OUTPUT_NAME)
        set(P_OUTPUT_NAME "${_target}")
    endif()
    if(NOT P_COMPONENT)
        message(FATAL_ERROR "trust_add_backend_plugin(${_target}): COMPONENT is required")
    endif()

    add_library(${_target} SHARED ${P_SOURCES})
    # SHARED implies POSITION_INDEPENDENT_CODE ON (only the plugin's own TUs need PIC).
    # Physical header visibility: own component (full tree) + public views of dependencies.
    trust_component_view(${P_COMPONENT} _trust_plugin_view ${TRUST_BACKEND_VIEW_COMPONENTS} ${P_VIEW_COMPONENTS})
    target_include_directories(${_target} PRIVATE
        ${_trust_plugin_view}
        ${PROJECT_INCLUDE_DIR}/runtime
        ${CMAKE_BINARY_DIR}/include
        ${P_INCLUDE}
    )
    if(P_SYSTEM_INCLUDE)
        target_include_directories(${_target} SYSTEM PRIVATE ${P_SYSTEM_INCLUDE})
    endif()
    if(P_COMPILE_DEFINITIONS)
        target_compile_definitions(${_target} PRIVATE ${P_COMPILE_DEFINITIONS})
    endif()
    # External dependencies (e.g. LLVM/Clang, Z3) are linked INTO the plugin. Project static
    # libraries are deliberately NOT linked: their symbols stay undefined and resolve from the host
    # (single owner of state). A plugin thus loads ONLY with the matching host.
    if(P_LINK)
        target_link_libraries(${_target} PRIVATE ${P_LINK})
    endif()

    set_target_properties(${_target} PROPERTIES
        OUTPUT_NAME "trust-${P_OUTPUT_NAME}-${TRUST_VERSION_MAJOR}"
        LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/backends"
    )
    # Versionless entry name for dlopen: libtrust-<label>.so -> libtrust-<label>-<major>.so
    # (clang/llvm convention: the versioned file is the real artifact, the unversioned name a symlink).
    add_custom_command(TARGET ${_target} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E rm -f "${CMAKE_BINARY_DIR}/backends/libtrust-${P_OUTPUT_NAME}.so"
        COMMAND ${CMAKE_COMMAND} -E create_symlink
                "libtrust-${P_OUTPUT_NAME}-${TRUST_VERSION_MAJOR}.so"
                "${CMAKE_BINARY_DIR}/backends/libtrust-${P_OUTPUT_NAME}.so"
        COMMENT "Creating versionless backend plugin symlink libtrust-${P_OUTPUT_NAME}.so"
    )
    # Label of a CURRENT backend plugin; cmake/plugin_artifacts.cmake uses this to prune orphaned
    # artifacts (stale series / removed backends) from the build tree.
    set_property(GLOBAL APPEND PROPERTY TRUST_BACKEND_PLUGIN_LABELS "${P_OUTPUT_NAME}")
    # Hosts that load the plugin at runtime must build it alongside themselves (runtime discovery
    # is not a build dependency otherwise).
    foreach(_host IN LISTS P_HOST)
        add_dependencies(${_host} ${_target})
    endforeach()
endfunction()

# Remove a previously built plugin whose backend is disabled in this configuration (stale artifacts
# from a previous ON build would otherwise be discovered by the runtime loader).
function(trust_disable_backend_plugin _output_name)
    file(REMOVE
        "${CMAKE_BINARY_DIR}/backends/libtrust-${_output_name}.so"
        "${CMAKE_BINARY_DIR}/backends/libtrust-${_output_name}-${TRUST_VERSION_MAJOR}.so"
    )
endfunction()
