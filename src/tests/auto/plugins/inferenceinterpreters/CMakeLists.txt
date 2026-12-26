# The tests of single plugins, one directory per plugin. A test covers one header of the plugin and
# links the objects of the plugin, <target>_objects, as the test of a class of a library links the
# library.
#
# The test of an interpreter registers the interpreter it links as a static plugin, with a copy of
# the plugin class that main.cpp of the plugin declares and with the plugin.json of the plugin. A
# unit adds the static plugins of a category when the category is registered, before it scans any
# plugin directory, so discovery selects the class under test and no library of the plugin tree is
# loaded.

# The plugin that the analysis tests use in place of a model, one directory per plugin
add_subdirectory(stub)

# otter_add_interpreter_test(<source> <directory> [MODEL_CASE <suite>/<case>] [<libraries>...])
#
# Adds the test of the interpreter of inferenceinterpreters/<directory>, which links <libraries>,
# the objects of that plugin among them, and reads the plugin.json of that directory through
# OTTER_TEST_PLUGIN_MANIFEST. The test reports with OTTER_TEST_SKIP_EXIT_CODE that it did not run.
#
# A suite whose real-model case needs packages from OTTER_TEST_MODELS_DIR names that case in
# MODEL_CASE. The ordinary test then excludes only that case, so a missing model directory cannot
# hide the suite's offline cases behind a skip. The case gets its own test registration whose skip
# return code is still 77.
function(otter_add_interpreter_test _source _directory)
    get_filename_component(_name ${_source} NAME_WE)
    set(options)
    set(oneValueArgs MODEL_CASE)
    set(multiValueArgs)
    cmake_parse_arguments(FUNC "${options}" "${oneValueArgs}" "${multiValueArgs}" ${ARGN})
    if(FUNC_MODEL_CASE)
        if(NOT TARGET Boost::unit_test_framework)
            return()
        endif()
        add_executable(${_name} ${_source})
        target_link_libraries(${_name} PRIVATE Boost::unit_test_framework ${FUNC_UNPARSED_ARGUMENTS})
        add_test(NAME ${_name} COMMAND $<TARGET_FILE:${_name}> --run_test=!${FUNC_MODEL_CASE})
        add_test(NAME ${_name}_RealModels
            COMMAND $<TARGET_FILE:${_name}> --run_test=${FUNC_MODEL_CASE})
        set_tests_properties(${_name}_RealModels PROPERTIES
            SKIP_RETURN_CODE ${OTTER_TEST_SKIP_EXIT_CODE})
    else()
        add_auto_test(${_source} ${ARGN})
    endif()
    if(NOT TARGET ${_name})
        return()
    endif()
    set(_manifest "${OTTER_SOURCE_DIR}/src/plugins/inferenceinterpreters/${_directory}/plugin.json")
    target_compile_definitions(${_name} PRIVATE
        OTTER_TEST_SKIP_EXIT_CODE=${OTTER_TEST_SKIP_EXIT_CODE}
        OTTER_TEST_PLUGIN_MANIFEST="${_manifest}"
    )
    set_tests_properties(${_name} PROPERTIES SKIP_RETURN_CODE ${OTTER_TEST_SKIP_EXIT_CODE})
endfunction()

# The frame decode of tifa and the pronunciation dictionary of hfa need no model, and these tests
# are not disabled in a build that cannot generate the model fixtures.
set(_otter_plugin_tests)
if(TARGET ottertifa_objects)
    add_auto_test(tifa/test_Decode.cpp ottertifa_objects)
    list(APPEND _otter_plugin_tests test_Decode)
endif()
if(TARGET otterhfa_objects)
    add_auto_test(hfa/test_G2p.cpp otterhfa_objects)
    list(APPEND _otter_plugin_tests test_G2p)
endif()

# The ONNX providers against the generated model fixtures. They need the driver framework, so they
# exist only in a build that includes dsinfer, and they load the ONNX driver from the plugin tree of
# synthrt-dsinfer as a host does.
if(OTTER_HAS_DSINFER)
    set(_onnx_test_links synthrt-otter onnxutil synthrt::dsinfer)
    otter_add_interpreter_test(astraf0/test_AstraF0Interpreter.cpp astraf0
        otterastraf0_objects ${_onnx_test_links}
        MODEL_CASE test_AstraF0Interpreter/test_AstraF0Interpreter_EstimatesWithTheTrainedModel)
    otter_add_interpreter_test(rmvpe/test_RmvpeInterpreter.cpp rmvpe
        otterrmvpe_objects ${_onnx_test_links}
        MODEL_CASE test_RmvpeInterpreter/test_RmvpeInterpreter_EstimatesWithTheTrainedModel)
    otter_add_interpreter_test(game/test_GameInterpreter.cpp game
        ottergame_objects ${_onnx_test_links}
        MODEL_CASE test_GameInterpreter/test_GameInterpreter_TranscribesWithTheTrainedModel)
    otter_add_interpreter_test(hfa/test_HfaInterpreter.cpp hfa
        otterhfa_objects ${_onnx_test_links}
        MODEL_CASE test_HfaInterpreter/test_HfaInterpreter_AlignsWithTheTrainedModel)
    otter_add_interpreter_test(tifa/test_TifaInterpreter.cpp tifa
        ottertifa_objects ${_onnx_test_links}
        MODEL_CASE test_TifaInterpreter/test_TifaInterpreter_AlignsWithTheTrainedModel)
    otter_add_interpreter_test(beatthis/test_BeatThisInterpreter.cpp beatthis
        otterbeatthis_objects ${_onnx_test_links}
        MODEL_CASE test_BeatThisInterpreter/test_BeatThisInterpreter_DetectsTheTempoOfARealModel)
    otter_add_interpreter_test(k10/test_KeyInterpreter.cpp k10
        otterk10_objects ${_onnx_test_links}
        MODEL_CASE test_KeyInterpreter/test_KeyInterpreter_ReadsTheKeyOfARealModel)
    list(APPEND _otter_plugin_tests test_AstraF0Interpreter test_RmvpeInterpreter
                                    test_GameInterpreter test_HfaInterpreter
                                    test_TifaInterpreter test_BeatThisInterpreter test_KeyInterpreter
                                    test_AstraF0Interpreter_RealModels
                                    test_RmvpeInterpreter_RealModels test_GameInterpreter_RealModels
                                    test_HfaInterpreter_RealModels test_TifaInterpreter_RealModels
                                    test_BeatThisInterpreter_RealModels
                                    test_KeyInterpreter_RealModels)
endif()

# The ggml providers exist only in a build that named their engines, so their tests exist only
# beside them. Without a model the tests still cover the declaration surface, and a run with no
# model named in the environment reports itself as a skip.
if(TARGET ottergameggml_objects)
    otter_add_interpreter_test(game-ggml/test_GameGgmlInterpreter.cpp game-ggml
        ottergameggml_objects synthrt-otter)
    otter_add_interpreter_test(game-ggml/test_GameGgmlInterpreter_RealEngine.cpp game-ggml
        ottergameggml_objects synthrt-otter)
    list(APPEND _otter_plugin_tests test_GameGgmlInterpreter test_GameGgmlInterpreter_RealEngine)
endif()
if(TARGET ottertifaggml_objects)
    otter_add_interpreter_test(tifa-ggml/test_TifaGgmlInterpreter.cpp tifa-ggml
        ottertifaggml_objects synthrt-otter)
    otter_add_interpreter_test(tifa-ggml/test_TifaGgmlInterpreter_RealEngine.cpp tifa-ggml
        ottertifaggml_objects synthrt-otter)
    list(APPEND _otter_plugin_tests test_TifaGgmlInterpreter test_TifaGgmlInterpreter_RealEngine)
endif()

# The model fixtures are real ONNX graphs generated by a script, so they reside in the build tree
# and are generated by the build. Generation requires a Python interpreter with the onnx and numpy
# modules. Without such an interpreter, the model tests that need the fixtures are registered as
# disabled, which ctest reports, rather than detecting the missing fixtures at run time and
# passing.
find_package(Python3 COMPONENTS Interpreter QUIET)
set(_otter_can_make_fixtures OFF)
if(Python3_Interpreter_FOUND)
    execute_process(
        COMMAND "${Python3_EXECUTABLE}" -c "import onnx, numpy"
        RESULT_VARIABLE _otter_onnx_missing
        OUTPUT_QUIET ERROR_QUIET
    )
    if(_otter_onnx_missing EQUAL 0)
        set(_otter_can_make_fixtures ON)
    endif()
endif()

set(OTTER_TEST_FIXTURE_DIR "${CMAKE_BINARY_DIR}/fixtures")
if(OTTER_HAS_DSINFER)
    if(_otter_can_make_fixtures)
        add_custom_command(
            OUTPUT "${OTTER_TEST_FIXTURE_DIR}/.stamp"
            COMMAND "${Python3_EXECUTABLE}" "${OTTER_SOURCE_DIR}/scripts/make-model-fixtures.py"
                    --output "${OTTER_TEST_FIXTURE_DIR}"
            COMMAND "${CMAKE_COMMAND}" -E touch "${OTTER_TEST_FIXTURE_DIR}/.stamp"
            DEPENDS "${OTTER_SOURCE_DIR}/scripts/make-model-fixtures.py"
            COMMENT "Generating the model fixtures"
            VERBATIM
        )
        add_custom_target(otter_model_fixtures DEPENDS "${OTTER_TEST_FIXTURE_DIR}/.stamp")
        message(STATUS "Model fixtures: generated into ${OTTER_TEST_FIXTURE_DIR}")
    else()
        message(STATUS "Model fixtures: no Python with onnx and numpy; the ONNX model tests "
                       "are disabled")
    endif()
endif()

# The drivers directory of the installed dsinfer, the parent of the bundle of the imported driver
# target. Without the driver it is empty, and the model tests report a skip.
set(_otter_driver_plugin_dir "")
if(TARGET synthrt::onnxdriver)
    set(_otter_driver_plugin_dir "$<TARGET_FILE_DIR:synthrt::onnxdriver>/..")
endif()

# Missing fixtures, driver or runtime at run time are reported with the skip status, which ctest
# shows as a skip rather than a pass.
foreach(_model_test IN ITEMS test_AstraF0Interpreter test_RmvpeInterpreter
                             test_GameInterpreter test_HfaInterpreter test_TifaInterpreter
                             test_BeatThisInterpreter test_KeyInterpreter)
    if(TARGET ${_model_test})
        if(_otter_can_make_fixtures)
            add_dependencies(${_model_test} otter_model_fixtures)
        else()
            set_tests_properties(${_model_test} PROPERTIES DISABLED TRUE)
            if(TEST ${_model_test}_RealModels)
                set_tests_properties(${_model_test}_RealModels PROPERTIES DISABLED TRUE)
            endif()
        endif()
        target_compile_definitions(${_model_test} PRIVATE
            OTTER_TEST_FIXTURE_DIR="${OTTER_TEST_FIXTURE_DIR}"
            OTTER_TEST_ONNXRUNTIME_DIR="${OTTER_ONNXRUNTIME_DIR}"
            OTTER_TEST_DRIVER_PLUGIN_DIR="${_otter_driver_plugin_dir}"
        )
    endif()
endforeach()

# The ggml tests load packages they write themselves and need no fixtures, packages directory or
# driver. Their execution cases run against a stand-in command line tool that answers the engines'
# protocols with canned output, which the build compiles beside the tests. The real-engine cases
# name the engine through the environment and report themselves as a skip without it.
add_executable(otterfakecli fakecli.cpp)
target_compile_features(otterfakecli PRIVATE cxx_std_17)
foreach(_ggml_test IN ITEMS test_GameGgmlInterpreter test_TifaGgmlInterpreter test_GameGgmlInterpreter_RealEngine test_TifaGgmlInterpreter_RealEngine)
    if(TARGET ${_ggml_test})
        add_dependencies(${_ggml_test} otterfakecli)
        target_compile_definitions(${_ggml_test} PRIVATE
            OTTER_TEST_FAKE_CLI="$<TARGET_FILE:otterfakecli>"
        )
    endif()
endforeach()


# Every test runs in the environment of the other tests, which the parent directory computes.
if(TARGET otterhfa_objects)
    add_auto_test(hfa/test_Aligner.cpp otterhfa_objects)
    add_auto_test(hfa/test_NonSpeech.cpp otterhfa_objects)
    list(APPEND _otter_plugin_tests test_Aligner test_NonSpeech)
endif()

if(TARGET ottertifa_objects)
    add_auto_test(tifa/test_Grid.cpp ottertifa_objects)
    add_auto_test(tifa/test_Scoring.cpp ottertifa_objects)
    list(APPEND _otter_plugin_tests test_Grid test_Scoring)
endif()

foreach(_test IN LISTS _otter_plugin_tests)
    if(TARGET ${_test})
        set_tests_properties(${_test} PROPERTIES ENVIRONMENT_MODIFICATION "${_otter_test_env}")
    elseif(TEST ${_test})
        # The real-model registrations share their target's test name prefix but have no target
        # of their own, so they need the same runtime path as the target they invoke.
        set_tests_properties(${_test} PROPERTIES ENVIRONMENT_MODIFICATION "${_otter_test_env}")
    endif()
endforeach()
