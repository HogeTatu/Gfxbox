if(NOT DEFINED GFXBOX_EXE OR NOT DEFINED TESTS_EXE OR NOT DEFINED SAMPLE_ID OR NOT DEFINED SCREENSHOT_PATH)
    message(FATAL_ERROR "RunSmokeAndVerify.cmake requires GFXBOX_EXE, TESTS_EXE, SAMPLE_ID, and SCREENSHOT_PATH")
endif()

get_filename_component(_artifact_dir "${SCREENSHOT_PATH}" DIRECTORY)
file(MAKE_DIRECTORY "${_artifact_dir}")
file(REMOVE "${SCREENSHOT_PATH}")

execute_process(
    COMMAND "${GFXBOX_EXE}" --sample "${SAMPLE_ID}" --frames 5 --strict-d3d12 --no-ui --screenshot "${SCREENSHOT_PATH}"
    RESULT_VARIABLE _run_res
)

if(NOT _run_res EQUAL 0)
    message(FATAL_ERROR "gfxbox.exe failed for sample '${SAMPLE_ID}' with exit code ${_run_res}")
endif()

set(_verify_cmd "${TESTS_EXE}" --verify-png "${SCREENSHOT_PATH}")
if(EXPECT_NON_UNIFORM)
    list(APPEND _verify_cmd --expect-non-uniform)
endif()

execute_process(
    COMMAND ${_verify_cmd}
    RESULT_VARIABLE _verify_res
)

if(NOT _verify_res EQUAL 0)
    message(FATAL_ERROR "PNG verification failed for '${SCREENSHOT_PATH}' with exit code ${_verify_res}")
endif()
