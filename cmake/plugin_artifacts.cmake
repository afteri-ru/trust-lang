# cmake/plugin_artifacts.cmake
# Prunes ORPHANED plugin artifacts from the build tree: files left over from a previous release
# series (e.g. libtrust-cpp-2.so after the series moved to 0) or from a backend/variant that is no
# longer built. The loaders enumerate plugins by the current series suffix, so an orphan is never
# loaded — but it WOULD be picked up by packaging (glob libtrust-*) and shipped. Keeping the build
# tree free of orphans makes the packaged plugin set exact.
#
# Rationale (unified numbering): a plugin interface change within one series is possible only during
# development; the build must then drop the previously built incompatible artifacts. This target is
# that cleanup — it holds ONLY the current plugin names (single source: the labels registered by
# trust_add_backend_plugin + TRUST_TORCH_VARIANTS) and deletes every other file matching the plugin
# patterns.
#
# Included from the root CMakeLists.txt AFTER components (all plugin targets are then known).

get_property(_trust_backend_labels GLOBAL PROPERTY TRUST_BACKEND_PLUGIN_LABELS)

# Current backend plugin names: the versioned artifact + its versionless dlopen symlink.
set(_trust_keep_backends "")
foreach(_label IN LISTS _trust_backend_labels)
    list(APPEND _trust_keep_backends
        "libtrust-${_label}-${TRUST_VERSION_MAJOR}.so"
        "libtrust-${_label}.so")
endforeach()

# Current tensor provider plugin names (variant set: single owner cmake/vendor_deps.cmake).
set(_trust_keep_providers "")
foreach(_entry IN LISTS TRUST_TORCH_VARIANTS)
    string(REPLACE "|" ";" _parts "${_entry}")
    list(GET _parts 0 _suffix)
    list(APPEND _trust_keep_providers
        "libtrust-tensor-torch-${_suffix}-${TRUST_VERSION_MAJOR}.so"
        "libtrust-tensor-torch-${_suffix}.so")
endforeach()

set(TRUST_PRUNE_BACKENDS_DIR "${CMAKE_BINARY_DIR}/backends")
set(TRUST_PRUNE_PROVIDERS_DIR "${CMAKE_BINARY_DIR}")
set(TRUST_PRUNE_KEEP_BACKENDS "${_trust_keep_backends}")
set(TRUST_PRUNE_KEEP_PROVIDERS "${_trust_keep_providers}")

configure_file(
    ${CMAKE_CURRENT_SOURCE_DIR}/cmake/prune_plugin_artifacts.cmake.in
    ${CMAKE_BINARY_DIR}/cmake/prune_plugin_artifacts.cmake
    @ONLY
)

add_custom_target(prune_plugin_artifacts ALL
    COMMAND ${CMAKE_COMMAND} -P ${CMAKE_BINARY_DIR}/cmake/prune_plugin_artifacts.cmake
    COMMENT "Pruning orphaned plugin artifacts"
)