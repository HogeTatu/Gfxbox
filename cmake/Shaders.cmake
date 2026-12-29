# Locates Windows 10/11 SDK DXC tools and provides shader validation & runtime DLL copy helpers.

function(gfxbox_find_dxc_tools)
    set(_candidates "")
    file(GLOB _sdk_bins LIST_DIRECTORIES TRUE "C:/Program Files (x86)/Windows Kits/10/bin/10.*/x64")
    if(_sdk_bins)
        list(SORT _sdk_bins COMPARE NATURAL ORDER DESCENDING)
        list(APPEND _candidates ${_sdk_bins})
    endif()
    list(APPEND _candidates "C:/Program Files (x86)/Windows Kits/10/bin/x64")

    set(_dxc_exe "")
    set(_dxc_bin_dir "")
    foreach(_dir IN LISTS _candidates)
        if(EXISTS "${_dir}/dxc.exe" AND EXISTS "${_dir}/dxcompiler.dll" AND EXISTS "${_dir}/dxil.dll")
            set(_dxc_exe "${_dir}/dxc.exe")
            set(_dxc_bin_dir "${_dir}")
            break()
        endif()
    endforeach()

    if(NOT _dxc_exe)
        find_program(_dxc_exe NAMES dxc)
        if(_dxc_exe)
            get_filename_component(_dxc_bin_dir "${_dxc_exe}" DIRECTORY)
        endif()
    endif()

    if(NOT _dxc_exe)
        message(FATAL_ERROR "Could not find Windows SDK dxc.exe. Ensure Windows 10/11 SDK is installed.")
    endif()

    set(GFXBOX_DXC_EXE "${_dxc_exe}" PARENT_SCOPE)
    set(GFXBOX_DXC_BIN_DIR "${_dxc_bin_dir}" PARENT_SCOPE)
    message(STATUS "Found DXC: ${_dxc_exe}")
endfunction()

gfxbox_find_dxc_tools()

add_custom_target(gfxbox_shaders ALL)
set_property(GLOBAL PROPERTY GFXBOX_SHADER_OUTPUTS "")

function(gfxbox_copy_dxc_runtime target_name)
    if(EXISTS "${GFXBOX_DXC_BIN_DIR}/dxcompiler.dll")
        add_custom_command(TARGET ${target_name} POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${GFXBOX_DXC_BIN_DIR}/dxcompiler.dll"
                "$<TARGET_FILE_DIR:${target_name}>/dxcompiler.dll"
            COMMENT "Copying dxcompiler.dll for ${target_name}"
        )
    endif()
    if(EXISTS "${GFXBOX_DXC_BIN_DIR}/dxil.dll")
        add_custom_command(TARGET ${target_name} POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${GFXBOX_DXC_BIN_DIR}/dxil.dll"
                "$<TARGET_FILE_DIR:${target_name}>/dxil.dll"
            COMMENT "Copying dxil.dll for ${target_name}"
        )
    endif()
endfunction()

function(gfxbox_register_shader)
    cmake_parse_arguments(ARG "" "SOURCE;DEST_REL;ENTRY;PROFILE" "" ${ARGN})
    if(NOT ARG_SOURCE OR NOT ARG_DEST_REL OR NOT ARG_ENTRY OR NOT ARG_PROFILE)
        message(FATAL_ERROR "gfxbox_register_shader requires SOURCE, DEST_REL, ENTRY, PROFILE")
    endif()

    get_filename_component(_abs_source "${ARG_SOURCE}" ABSOLUTE)
    string(REPLACE "/" "_" _safe_id "${ARG_DEST_REL}_${ARG_ENTRY}_${ARG_PROFILE}")
    string(REPLACE "." "_" _safe_id "${_safe_id}")
    set(_stamp_dxil "${CMAKE_CURRENT_BINARY_DIR}/shader_stamps/${_safe_id}.dxil")
    set(_runtime_copy "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/$<CONFIG>/shaders/${ARG_DEST_REL}")

    get_filename_component(_stamp_dir "${_stamp_dxil}" DIRECTORY)

    add_custom_command(
        OUTPUT "${_stamp_dxil}"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${_stamp_dir}"
        COMMAND "${GFXBOX_DXC_EXE}" -nologo -HV 2021 -T "${ARG_PROFILE}" -E "${ARG_ENTRY}"
            -I "${CMAKE_SOURCE_DIR}/shaders/common"
            -Fo "${_stamp_dxil}" "${_abs_source}"
        DEPENDS "${_abs_source}"
        COMMENT "Validating HLSL ${ARG_DEST_REL} (${ARG_ENTRY} / ${ARG_PROFILE})"
        VERBATIM
    )

    set(_copy_target "gfxbox_shader_copy_${_safe_id}")
    if(NOT TARGET "${_copy_target}")
        add_custom_target("${_copy_target}"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_abs_source}" "${_runtime_copy}"
            DEPENDS "${_stamp_dxil}" "${_abs_source}"
            COMMENT "Staging shader ${ARG_DEST_REL}"
            VERBATIM
        )
        add_dependencies(gfxbox_shaders "${_copy_target}")
    endif()
endfunction()

function(gfxbox_stage_shader_file)
    cmake_parse_arguments(ARG "" "SOURCE;DEST_REL" "" ${ARGN})
    if(NOT ARG_SOURCE OR NOT ARG_DEST_REL)
        message(FATAL_ERROR "gfxbox_stage_shader_file requires SOURCE and DEST_REL")
    endif()

    get_filename_component(_abs_source "${ARG_SOURCE}" ABSOLUTE)
    string(REPLACE "/" "_" _safe_id "${ARG_DEST_REL}")
    string(REPLACE "." "_" _safe_id "${_safe_id}")
    set(_runtime_copy "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/$<CONFIG>/shaders/${ARG_DEST_REL}")

    set(_copy_target "gfxbox_shader_stage_${_safe_id}")
    if(NOT TARGET "${_copy_target}")
        add_custom_target("${_copy_target}"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_abs_source}" "${_runtime_copy}"
            DEPENDS "${_abs_source}"
            COMMENT "Staging shader include ${ARG_DEST_REL}"
            VERBATIM
        )
        add_dependencies(gfxbox_shaders "${_copy_target}")
    endif()
endfunction()
