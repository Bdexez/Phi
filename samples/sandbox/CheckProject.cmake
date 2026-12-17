string(RANDOM LENGTH 16 run)
set(out "${CMAKE_CURRENT_BINARY_DIR}/project-${run}")
file(MAKE_DIRECTORY "${out}")
set(root "${out}/Original")

function(studio expected)
    execute_process(COMMAND "${SANDBOX}" --modules window_null,rhi_null,renderer_forward,audio_null
        --frames 6 --set jobs.threads=2 --set engine.forced_delta=0.0167
        --set "studio.project=${root}" ${ARGN}
        WORKING_DIRECTORY "${out}" RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE errors TIMEOUT 60)
    if(NOT status STREQUAL "0" OR NOT "${output}${errors}" MATCHES "${expected}"
        OR "${output}${errors}" MATCHES "ERROR: AddressSanitizer|ERROR: LeakSanitizer|runtime error:")
        message(FATAL_ERROR "Project check failed in ${root} (${status}), expected ${expected}\n${output}${errors}")
    endif()
    set(log "${output}${errors}" PARENT_SCOPE)
endfunction()

studio("opened Main with 0 animated models" --set studio.new=true)
studio("opened Main with 1 animated models" --set studio.import=lamp --set studio.place=true)
studio("opened Main with 2 animated models" --set studio.select=Lamp --set studio.duplicate=true
       --set studio.rename=Twin --set "studio.position=1.5 0 0" --set studio.roughness=0.82
       --set studio.move=Props/lantern.gltf)
if(NOT EXISTS "${root}/Assets/Props/lantern.gltf")
    message(FATAL_ERROR "Move did not publish the new model")
endif()
file(RENAME "${root}" "${out}/Moved")
set(root "${out}/Moved")
file(SHA256 "${root}/Scenes/Main.ini" before)
studio("opened Main with 2 animated models" --set studio.play=true)
if(NOT log MATCHES "Pole Lamp/material/0 roughness 0[.]45" OR NOT log MATCHES "Pole local/v[0-9]+ roughness 0[.]82"
    OR NOT log MATCHES "playing 2 animated models")
    message(FATAL_ERROR "Shared or local materials or animation lost\n${log}")
endif()
file(WRITE "${out}/broken.gltf" "{")
file(SHA256 "${root}/project.ini" original)
studio("reimport rejected" --set "studio.reimport=${out}/broken.gltf")
file(SHA256 "${root}/project.ini" after)
if(NOT original STREQUAL after OR NOT log MATCHES "Pole local/v[0-9]+ roughness 0[.]82")
    message(FATAL_ERROR "Invalid reimport changed the previous version")
endif()
studio("opened Main with 2 animated models" --set studio.reimport=lamp)
studio("opened Gallery with 2 animated models" --set studio.save_as=Gallery)
studio("opened Gallery with 2 animated models")
file(SHA256 "${root}/Scenes/Main.ini" reopened)
if(NOT before STREQUAL reopened OR NOT log MATCHES "Pole local/v[0-9]+ roughness 0[.]82")
    message(FATAL_ERROR "Reimport or Save As lost authored data")
endif()
set(root "${out}/Migrated")
execute_process(COMMAND "${SANDBOX}" --modules window_null,rhi_null,renderer_forward,audio_null
    --frames 8 --set jobs.threads=2 --set sandbox.studio=true --set sandbox.studio_check=true
    WORKING_DIRECTORY "${out}" COMMAND_ERROR_IS_FATAL ANY TIMEOUT 60)
file(SHA256 "${out}/studio_scene.ini" legacy)
studio("opened Main" --set studio.new=true --set "studio.migrate=${out}/studio_scene.ini")
studio("opened Main" --set studio.play=true)
file(SHA256 "${out}/studio_scene.ini" unchanged)
if(NOT legacy STREQUAL unchanged)
    message(FATAL_ERROR "Migration overwrote source scene")
endif()
file(REMOVE_RECURSE "${out}")
