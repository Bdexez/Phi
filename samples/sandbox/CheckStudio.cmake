string(RANDOM LENGTH 16 run)
set(out "${CMAKE_CURRENT_BINARY_DIR}/studio-${run}")
file(MAKE_DIRECTORY "${out}")
execute_process(COMMAND "${SANDBOX}" --modules window_null,rhi_null,renderer_forward,audio_null
    --frames 8 --set jobs.threads=2 --set engine.forced_delta=0.0167
    --set sandbox.studio=true --set sandbox.studio_check=true
    WORKING_DIRECTORY "${out}" RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE errors TIMEOUT 60)
if(NOT status STREQUAL "0" OR NOT "${output}${errors}" MATCHES "lens edit, undo, redo and reload verified"
    OR NOT EXISTS "${out}/studio_scene.ini")
    message(FATAL_ERROR "Studio check failed in ${out} (${status})\n${output}${errors}")
endif()
file(REMOVE_RECURSE "${out}")
