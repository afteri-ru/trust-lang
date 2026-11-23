# cmake/fetch_archive.cmake
# Script-mode helper (run via `cmake -P`): download (unless already cached) and extract ONE archive
# into a vendored dependency directory. Idempotent: a tree already extracted (its SENTINEL present)
# is left untouched. Used by cmake/vendor_deps.cmake.
#
# Invocation: cmake -DURL=<url> -DARCHIVE=<path> -DDEST=<dir> [-DSTRIP=<n>]
#                   -DSENTINEL=<rel-path> -P cmake/fetch_archive.cmake
#   ARCHIVE   — local path to the (cached) archive; downloaded from URL when absent.
#   DEST      — extraction directory (recreated fresh on each extract).
#   STRIP     — leading path components to drop (the archives carry one root dir: `libtorch/`,
#               `stdexec-<ver>/`); file(ARCHIVE_EXTRACT) has no such option, so it is flattened here.
#   SENTINEL  — path relative to DEST that proves the tree is extracted (idempotency check).
# Heavy vendored trees live under contrib/ (git-ignored) — NOT in the build directory.

if(NOT DEFINED DEST OR DEST STREQUAL "")
    message(FATAL_ERROR "fetch_archive: DEST is required")
endif()
if(NOT DEFINED SENTINEL OR SENTINEL STREQUAL "")
    set(SENTINEL ".")
endif()
if(NOT DEFINED STRIP)
    set(STRIP 0)
endif()

set(_marker "${DEST}/.trust-fetched")
if(EXISTS "${DEST}/${SENTINEL}")
    message(STATUS "fetch_archive: ${DEST} already present (skip)")
    file(TOUCH "${_marker}")
    return()
endif()

if(NOT EXISTS "${ARCHIVE}")
    if(NOT DEFINED URL OR URL STREQUAL "")
        message(FATAL_ERROR "fetch_archive: archive ${ARCHIVE} missing and no URL given")
    endif()
    message(STATUS "fetch_archive: downloading ${URL}")
    file(DOWNLOAD "${URL}" "${ARCHIVE}" SHOW_PROGRESS INACTIVITY_TIMEOUT 120 STATUS _status)
    list(GET _status 0 _code)
    if(NOT _code EQUAL 0)
        list(GET _status 1 _msg)
        file(REMOVE "${ARCHIVE}")
        message(FATAL_ERROR "fetch_archive: download failed: ${_msg}")
    endif()
endif()

message(STATUS "fetch_archive: extracting ${ARCHIVE} -> ${DEST} (strip ${STRIP})")
# Fresh extraction (a previous partial extract under another layout may linger).
file(REMOVE_RECURSE "${DEST}")
file(MAKE_DIRECTORY "${DEST}")
file(ARCHIVE_EXTRACT INPUT "${ARCHIVE}" DESTINATION "${DEST}")
if(STRIP GREATER 0)
    # file(ARCHIVE_EXTRACT) has no strip option: flatten the single top-level directory
    # (stdexec tarballs and libtorch zips carry one root dir). STRIP>1 is not needed here.
    file(GLOB _top "${DEST}/*")
    foreach(_t IN LISTS _top)
        if(IS_DIRECTORY "${_t}")
            file(GLOB _children "${_t}/*")
            foreach(_c IN LISTS _children)
                get_filename_component(_cname "${_c}" NAME)
                file(RENAME "${_c}" "${DEST}/${_cname}")
            endforeach()
            file(REMOVE_RECURSE "${_t}")
        endif()
    endforeach()
endif()
if(NOT EXISTS "${DEST}/${SENTINEL}")
    message(FATAL_ERROR "fetch_archive: extraction did not produce ${DEST}/${SENTINEL}")
endif()
file(TOUCH "${_marker}")
