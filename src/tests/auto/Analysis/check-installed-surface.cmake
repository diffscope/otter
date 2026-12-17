# Installs the build into a scratch prefix and asserts the shape of what lands there.
#
# The installed tree is what a host builds against, so its contents are part of the interface. Part of
# that promise is a promise of absence: analysisutil, onnxutil and ggmlutil under src/util are
# private static libraries, and a header or an archive of one of them becomes public by accident as
# soon as it is installed. The expectations name the paths that have to be there rather than every
# file, so a new public header does not fail the check while a private one does.
#
# The check also holds the promise that one version serves the library, the packages and the release
# to the artifact a host actually reads: the CMake package version file advertises the version the
# project declares.
#
# Usage:
#     cmake -DOTTER_BUILD_DIR=<build> -DOTTER_TEST_PREFIX=<scratch> -DOTTER_VERSION=<version>
#           -DOTTER_EXPECT_PLUGINS=<ON|OFF> -P check-installed-surface.cmake

cmake_minimum_required(VERSION 3.19)

foreach(_var IN ITEMS OTTER_BUILD_DIR OTTER_TEST_PREFIX OTTER_VERSION OTTER_EXPECT_PLUGINS)
    if(NOT DEFINED ${_var} OR "${${_var}}" STREQUAL "")
        message(FATAL_ERROR "the check needs ${_var}, and it is not set")
    endif()
endforeach()

file(REMOVE_RECURSE "${OTTER_TEST_PREFIX}")
execute_process(
    COMMAND "${CMAKE_COMMAND}" --install "${OTTER_BUILD_DIR}" --prefix "${OTTER_TEST_PREFIX}"
    RESULT_VARIABLE _install_result
    OUTPUT_VARIABLE _install_output
    ERROR_VARIABLE _install_error
)
if(NOT _install_result EQUAL 0)
    message(FATAL_ERROR "cmake --install failed (${_install_result}):\n"
                        "${_install_output}${_install_error}")
endif()

file(GLOB_RECURSE _installed RELATIVE "${OTTER_TEST_PREFIX}" "${OTTER_TEST_PREFIX}/*")

set(_problems "")

# The contract surface a host includes.
foreach(_required IN ITEMS
        "include/otter/otter_global.h"
        "include/otter/Analysis/AnalysisError.h"
        "include/otter/Analysis/AnalysisExecutive.h"
        "include/otter/Analysis/Provider/AnalysisInput.h"
        "include/otter/Analysis/Provider/AnalysisInterpreter.h"
        "include/otter/Analysis/Provider/AnalysisTask.h"
        "include/otter/Api/Common/1/CommonApiL1.h"
        "include/otter/Api/Align/1/AlignApiL1.h"
        "include/otter/Api/F0/1/F0ApiL1.h"
        "include/otter/Api/Note/1/NoteApiL1.h")
    if(NOT _required IN_LIST _installed)
        list(APPEND _problems "the contract header ${_required} is not installed")
    endif()
endforeach()

# The private libraries, which a host must not be able to include or link.
foreach(_installed_path IN LISTS _installed)
    if(_installed_path MATCHES "(^|/)(lib)?(analysisutil|onnxutil|ggmlutil)(/|[^/]*\\.(lib|a)$)")
        list(APPEND _problems
            "the private library ${CMAKE_MATCH_3} is installed: ${_installed_path}")
    endif()
    if(_installed_path MATCHES "\\.(cpp|cc|hpp|py)$")
        list(APPEND _problems "the source file ${_installed_path} is installed")
    endif()
endforeach()

# The library and the plugins beside it. The install name is the one the ecosystem uses for a
# library layered on synthrt, which prefixes the project name, so the check accepts any prefix and
# looks for the project name itself followed by the debug postfix the generators may add.
set(_library_regex "(^|/)[a-z0-9-]*otterd?\\.(dll|so|dylib)(\\.[0-9.]+)?$")
set(_found_library FALSE)
foreach(_installed_path IN LISTS _installed)
    if(_installed_path MATCHES "${_library_regex}")
        set(_found_library TRUE)
    endif()
endforeach()
if(NOT _found_library)
    list(APPEND _problems "no otter library is installed")
endif()

if(OTTER_EXPECT_PLUGINS)
    set(_plugin_count 0)
    foreach(_installed_path IN LISTS _installed)
        if(_installed_path MATCHES "^lib/synthrt-otter/plugins/inferenceinterpreters/.+\\.(dll|so|dylib)$")
            math(EXPR _plugin_count "${_plugin_count} + 1")
        endif()
    endforeach()
    if(_plugin_count EQUAL 0)
        list(APPEND _problems
             "no inference interpreter is installed under lib/synthrt-otter/plugins, and a build "
             "with dsinfer is expected to install them")
    endif()
endif()

# The plugins enter the CMake package as imported targets, so a CMake project reads the plugin
# tree from the package.
if(OTTER_EXPECT_PLUGINS)
    set(_exported_plugin FALSE)
    foreach(_installed_path IN LISTS _installed)
        if(_installed_path MATCHES "synthrt-otter-targets-[a-z]+\\.cmake$")
            file(READ "${OTTER_TEST_PREFIX}/${_installed_path}" _targets_file)
            if(_targets_file MATCHES "/lib/synthrt-otter/plugins/inferenceinterpreters/")
                set(_exported_plugin TRUE)
            endif()
        endif()
    endforeach()
    if(NOT _exported_plugin)
        list(APPEND _problems "the CMake package exports no installed plugin as a target")
    endif()
endif()

# The CMake package, and the versions it accepts. The installed version file is run instead of
# read: a textual assertion measures CMake's template rather than what a host asks the package.
# A host built against one version must not load another, because otter promises no ABI stability
# before 1.0.
if(CMAKE_CURRENT_BINARY_DIR)
    set(_otter_probe_dir "${CMAKE_CURRENT_BINARY_DIR}")
else()
    set(_otter_probe_dir "${CMAKE_CURRENT_LIST_DIR}")
endif()
set(_otter_probe_files "")
function(_otter_version_file_behaviour _version_file _requested _out_compatible _out_exact)
    set(_probe "${_otter_probe_dir}/otter-version-probe-${_requested}.cmake")
    file(WRITE "${_probe}"
        "set(PACKAGE_FIND_VERSION \"${_requested}\")\n"
        "include(\"${_version_file}\")\n"
        "message(STATUS \"otter-version-probe COMPATIBLE=\${PACKAGE_VERSION_COMPATIBLE} EXACT=\${PACKAGE_VERSION_EXACT}\")\n"
    )
    list(APPEND _otter_probe_files "${_probe}")
    set(_otter_probe_files "${_otter_probe_files}" PARENT_SCOPE)
    execute_process(
        COMMAND "${CMAKE_COMMAND}" -P "${_probe}"
        RESULT_VARIABLE _result
        OUTPUT_VARIABLE _output
        ERROR_VARIABLE _error
    )
    if(_output MATCHES "COMPATIBLE=([A-Za-z]*) EXACT=([A-Za-z]*)")
        set(${_out_compatible} "${CMAKE_MATCH_1}" PARENT_SCOPE)
        set(${_out_exact} "${CMAKE_MATCH_2}" PARENT_SCOPE)
    else()
        # No verdict is a problem of this check, not of the installed tree, and it must not be
        # reported as a passing version policy.
        message(FATAL_ERROR
            "the version probe of ${_version_file} (requested ${_requested}) printed no verdict "
            "(exit ${_result}); the installed package's version policy is therefore not covered:\n"
            "${_output}${_error}")
    endif()
endfunction()

set(_configs "")
foreach(_installed_path IN LISTS _installed)
    if(_installed_path MATCHES "synthrt-otter-config\\.cmake$")
        list(APPEND _configs "${_installed_path}")
    endif()
    if(_installed_path MATCHES "synthrt-otter-config-version\\.cmake$")
        file(READ "${OTTER_TEST_PREFIX}/${_installed_path}" _version_file)
        if(NOT _version_file MATCHES "PACKAGE_VERSION \"${OTTER_VERSION}\"")
            list(APPEND _problems
                 "the installed CMake package does not advertise version ${OTTER_VERSION}: "
                 "${_installed_path}")
        endif()

        _otter_version_file_behaviour("${OTTER_TEST_PREFIX}/${_installed_path}"
                                      "${OTTER_VERSION}" _compatible _exact)
        if(NOT _compatible STREQUAL "TRUE" OR NOT _exact STREQUAL "TRUE")
            list(APPEND _problems
                 "the installed CMake package does not accept the exact version ${OTTER_VERSION} "
                 "(compatible=${_compatible}, exact=${_exact}): ${_installed_path}")
        endif()

        # A request that differs in the last component: ExactVersion compares three components and
        # would accept it, so this probe covers the component the template compares.
        _otter_version_file_behaviour("${OTTER_TEST_PREFIX}/${_installed_path}"
                                      "${OTTER_VERSION}.1" _compatible _exact)
        if(_compatible STREQUAL "TRUE")
            list(APPEND _problems
                 "the installed CMake package accepts version ${OTTER_VERSION}.1, which differs "
                 "from the version it was built from: ${_installed_path}")
        endif()

        # An older request: the default AnyNewerVersion strategy accepts every older version, so
        # this probe covers the downgrade a host must not take.
        _otter_version_file_behaviour("${OTTER_TEST_PREFIX}/${_installed_path}"
                                      "0.0.0" _compatible _exact)
        if(_compatible STREQUAL "TRUE")
            list(APPEND _problems
                 "the installed CMake package accepts the older version 0.0.0 although otter "
                 "promises no ABI stability before 1.0: ${_installed_path}")
        endif()
    endif()
endforeach()
if(NOT _configs)
    list(APPEND _problems "the CMake package is not installed")
endif()

if(_problems)
    string(REPLACE ";" "\n  " _problems_text "${_problems}")
    message(FATAL_ERROR "the installed tree is not the surface a host expects:\n  ${_problems_text}")
endif()

foreach(_probe_file IN LISTS _otter_probe_files)
    file(REMOVE "${_probe_file}")
endforeach()

list(LENGTH _installed _installed_count)
message(STATUS "the installed tree holds ${_installed_count} files, and they are the expected "
               "surface (version ${OTTER_VERSION})")
