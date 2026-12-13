string(RANDOM LENGTH 16 run)
set(out "${CMAKE_CURRENT_BINARY_DIR}/studio-${run}")
file(MAKE_DIRECTORY "${out}")
if(PLAY)
    set(mode studio_cycles)
    set(frames 42)
    set(expected "10 isolated simulations verified, child reopened")
else()
    set(mode studio_check)
    set(frames 8)
    set(expected "lens edit, undo, redo and reload verified")
endif()
execute_process(COMMAND "${SANDBOX}" --modules window_null,rhi_null,renderer_forward,audio_null
    --frames ${frames} --set jobs.threads=2 --set engine.forced_delta=0.0167
    --set sandbox.studio=true --set sandbox.${mode}=true
    WORKING_DIRECTORY "${out}" RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE errors TIMEOUT 60)
if(NOT status STREQUAL "0" OR NOT "${output}${errors}" MATCHES "${expected}"
    OR "${output}${errors}" MATCHES "ERROR: AddressSanitizer|ERROR: LeakSanitizer|runtime error:"
    OR NOT EXISTS "${out}/studio_scene.ini")
    message(FATAL_ERROR "Studio check failed in ${out} (${status})\n${output}${errors}")
endif()
file(REMOVE_RECURSE "${out}")
