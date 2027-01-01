cmake_minimum_required(VERSION 3.28)

project(Gfxbox LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib")
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib")

include(cmake/Dependencies.cmake)
include(cmake/Shaders.cmake)

add_library(gfxbox_core STATIC
    src/core/d3d12_diagnostics.h
    src/core/d3d12_diagnostics.cpp
    src/core/frame_timer.h
    src/core/gfx_context.h
    src/core/gfx_context.cpp
    src/core/imgui_layer.h
    src/core/imgui_layer.cpp
    src/core/sample.h
    src/core/screen_capture.h
    src/core/screen_capture.cpp
    src/core/shader_compiler.h
    src/core/shader_compiler.cpp
    src/core/window.h
    src/core/window.cpp

    src/app/app.h
    src/app/app.cpp
    src/app/boot_menu.h
    src/app/boot_menu.cpp
    src/app/cli_options.h
    src/app/cli_options.cpp
    src/app/sample_registry.h
    src/app/sample_registry.cpp

    src/samples/register_samples.h
    src/samples/register_samples.cpp
    src/samples/clear_color/clear_color_sample.h
    src/samples/clear_color/clear_color_sample.cpp
    src/samples/hello_triangle/hello_triangle_sample.h
    src/samples/hello_triangle/hello_triangle_sample.cpp
    src/samples/meshlet/meshlet_builder.h
    src/samples/meshlet/meshlet_builder.cpp
    src/samples/meshlet/meshlet_sample.h
    src/samples/meshlet/meshlet_sample.cpp
    src/samples/meshlet_lod/cluster_lod_builder.h
    src/samples/meshlet_lod/cluster_lod_builder.cpp
    src/samples/meshlet_lod/meshlet_lod_sample.h
    src/samples/meshlet_lod/meshlet_lod_sample.cpp
    src/samples/impostor/impostor_math.h
    src/samples/impostor/impostor_math.cpp
    src/samples/impostor/impostor_sample.h
    src/samples/impostor/impostor_sample.cpp
    src/samples/shadow_csm/shadow_csm_math.h
    src/samples/shadow_csm/shadow_csm_math.cpp
    src/samples/shadow_csm/shadow_csm_sample.h
    src/samples/shadow_csm/shadow_csm_sample.cpp
    src/samples/virtual_shadow_map/vsm_math.h
    src/samples/virtual_shadow_map/vsm_math.cpp
    src/samples/virtual_shadow_map/vsm_sample.h
    src/samples/virtual_shadow_map/vsm_sample.cpp
)

# Opt-in utilities for experiments that choose to use them (kept separate from thin core).
add_library(gfxbox_utils STATIC
    src/utils/camera.h
    src/utils/camera.cpp
    src/utils/gpu_profiler.h
    src/utils/gpu_profiler.cpp
    src/utils/gpu_timer.h
    src/utils/gpu_timer.cpp
    src/utils/grid_instances.h
    src/utils/grid_instances.cpp
    src/utils/mesh_loader.h
    src/utils/mesh_loader.cpp
)

target_include_directories(gfxbox_utils PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
)

target_compile_definitions(gfxbox_utils PUBLIC
    UNICODE
    _UNICODE
    WIN32_LEAN_AND_MEAN
    NOMINMAX
    GFXBOX_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
)

target_compile_definitions(gfxbox_utils PRIVATE
    _CRT_SECURE_NO_WARNINGS
)

if(MSVC)
    target_compile_options(gfxbox_utils PRIVATE
        /W4
        /permissive-
        /utf-8
        /EHsc
    )
endif()

target_link_libraries(gfxbox_utils PUBLIC
    imgui
    meshoptimizer
    cgltf
    fast_obj
    d3d12
)

target_include_directories(gfxbox_core PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
)

target_compile_definitions(gfxbox_core PUBLIC
    UNICODE
    _UNICODE
    WIN32_LEAN_AND_MEAN
    NOMINMAX
    GFXBOX_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
)

if(MSVC)
    target_compile_options(gfxbox_core PRIVATE
        /W4
        /permissive-
        /utf-8
        /EHsc
    )
endif()

target_link_libraries(gfxbox_core PUBLIC
    gfxbox_utils
    imgui
    d3d12
    dxgi
    dxguid
    dxcompiler
    windowscodecs
    ole32
    user32
)

# Register HLSL shaders for build-time validation and runtime staging
gfxbox_register_shader(
    SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/src/samples/hello_triangle/hello_triangle.hlsl"
    DEST_REL "hello_triangle/hello_triangle.hlsl"
    ENTRY "VSMain"
    PROFILE "vs_6_0"
)
gfxbox_register_shader(
    SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/src/samples/hello_triangle/hello_triangle.hlsl"
    DEST_REL "hello_triangle/hello_triangle.hlsl"
    ENTRY "PSMain"
    PROFILE "ps_6_0"
)

gfxbox_stage_shader_file(
    SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/src/samples/meshlet/meshlet_common.hlsli"
    DEST_REL "meshlet/meshlet_common.hlsli"
)
gfxbox_register_shader(
    SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/src/samples/meshlet/meshlet.hlsl"
    DEST_REL "meshlet/meshlet.hlsl"
    ENTRY "ASMain"
    PROFILE "as_6_5"
)
gfxbox_register_shader(
    SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/src/samples/meshlet/meshlet.hlsl"
    DEST_REL "meshlet/meshlet.hlsl"
    ENTRY "MSMain"
    PROFILE "ms_6_5"
)
gfxbox_register_shader(
    SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/src/samples/meshlet/meshlet.hlsl"
    DEST_REL "meshlet/meshlet.hlsl"
    ENTRY "PSMain"
    PROFILE "ps_6_5"
)
gfxbox_register_shader(
    SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/src/samples/meshlet/frustum_lines.hlsl"
    DEST_REL "meshlet/frustum_lines.hlsl"
    ENTRY "VSMain"
    PROFILE "vs_6_0"
)
gfxbox_register_shader(
    SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/src/samples/meshlet/frustum_lines.hlsl"
    DEST_REL "meshlet/frustum_lines.hlsl"
    ENTRY "PSMain"
    PROFILE "ps_6_0"
)

gfxbox_stage_shader_file(
    SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/src/samples/meshlet_lod/meshlet_lod_common.hlsli"
    DEST_REL "meshlet_lod/meshlet_lod_common.hlsli"
)
gfxbox_register_shader(
    SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/src/samples/meshlet_lod/meshlet_lod_cull.hlsl"
    DEST_REL "meshlet_lod/meshlet_lod_cull.hlsl"
    ENTRY "CSMain"
    PROFILE "cs_6_5"
)
gfxbox_register_shader(
    SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/src/samples/meshlet_lod/meshlet_lod_cull.hlsl"
    DEST_REL "meshlet_lod/meshlet_lod_cull.hlsl"
    ENTRY "CSFinalizeIndirectArgs"
    PROFILE "cs_6_5"
)
gfxbox_register_shader(
    SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/src/samples/meshlet_lod/meshlet_lod_render.hlsl"
    DEST_REL "meshlet_lod/meshlet_lod_render.hlsl"
    ENTRY "MSMain"
    PROFILE "ms_6_5"
)
gfxbox_register_shader(
    SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/src/samples/meshlet_lod/meshlet_lod_render.hlsl"
    DEST_REL "meshlet_lod/meshlet_lod_render.hlsl"
    ENTRY "PSMain"
    PROFILE "ps_6_5"
)
gfxbox_register_shader(
    SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/src/samples/meshlet_lod/frustum_lines.hlsl"
    DEST_REL "meshlet_lod/frustum_lines.hlsl"
    ENTRY "VSMain"
    PROFILE "vs_6_0"
)
gfxbox_register_shader(
    SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/src/samples/meshlet_lod/frustum_lines.hlsl"
    DEST_REL "meshlet_lod/frustum_lines.hlsl"
    ENTRY "PSMain"
    PROFILE "ps_6_0"
)
gfxbox_register_shader(
    SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/src/utils/shaders/traditional_mesh.hlsl"
    DEST_REL "utils/traditional_mesh.hlsl"
    ENTRY "VSMain"
    PROFILE "vs_6_0"
)
gfxbox_register_shader(
    SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/src/utils/shaders/traditional_mesh.hlsl"
    DEST_REL "utils/traditional_mesh.hlsl"
    ENTRY "PSMain"
    PROFILE "ps_6_0"
)

gfxbox_stage_shader_file(
    SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/src/samples/impostor/impostor_common.hlsli"
    DEST_REL "impostor/impostor_common.hlsli"
)
gfxbox_register_shader(
    SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/src/samples/impostor/impostor_bake.hlsl"
    DEST_REL "impostor/impostor_bake.hlsl"
    ENTRY "VSMain"
    PROFILE "vs_6_0"
)
gfxbox_register_shader(
    SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/src/samples/impostor/impostor_bake.hlsl"
    DEST_REL "impostor/impostor_bake.hlsl"
    ENTRY "PSMain"
    PROFILE "ps_6_0"
)
gfxbox_register_shader(
    SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/src/samples/impostor/impostor_preprocess.hlsl"
    DEST_REL "impostor/impostor_preprocess.hlsl"
    ENTRY "CSDilation"
    PROFILE "cs_6_0"
)
gfxbox_register_shader(
    SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/src/samples/impostor/impostor_preprocess.hlsl"
    DEST_REL "impostor/impostor_preprocess.hlsl"
    ENTRY "CSExtract8Strips"
    PROFILE "cs_6_0"
)
gfxbox_register_shader(
    SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/src/samples/impostor/impostor_mesh.hlsl"
    DEST_REL "impostor/impostor_mesh.hlsl"
    ENTRY "VSMain"
    PROFILE "vs_6_0"
)
gfxbox_register_shader(
    SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/src/samples/impostor/impostor_mesh.hlsl"
    DEST_REL "impostor/impostor_mesh.hlsl"
    ENTRY "PSMain"
    PROFILE "ps_6_0"
)
gfxbox_register_shader(
    SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/src/samples/impostor/impostor_mesh.hlsl"
    DEST_REL "impostor/impostor_mesh.hlsl"
    ENTRY "PSOverdraw"
    PROFILE "ps_6_0"
)
gfxbox_register_shader(
    SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/src/samples/impostor/impostor_card.hlsl"
    DEST_REL "impostor/impostor_card.hlsl"
    ENTRY "VSMain"
    PROFILE "vs_6_0"
)
gfxbox_register_shader(
    SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/src/samples/impostor/impostor_card.hlsl"
    DEST_REL "impostor/impostor_card.hlsl"
    ENTRY "PSMain"
    PROFILE "ps_6_0"
)
gfxbox_register_shader(
    SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/src/samples/impostor/impostor_card.hlsl"
    DEST_REL "impostor/impostor_card.hlsl"
    ENTRY "PSMainDepthOut"
    PROFILE "ps_6_0"
)
gfxbox_register_shader(
    SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/src/samples/impostor/impostor_card.hlsl"
    DEST_REL "impostor/impostor_card.hlsl"
    ENTRY "PSOverdraw"
    PROFILE "ps_6_0"
)
gfxbox_register_shader(
    SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/src/samples/impostor/impostor_card.hlsl"
    DEST_REL "impostor/impostor_card.hlsl"
    ENTRY "PSDepthOnly"
    PROFILE "ps_6_0"
)
gfxbox_register_shader(
    SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/src/samples/impostor/impostor_overlay.hlsl"
    DEST_REL "impostor/impostor_overlay.hlsl"
    ENTRY "VSMain"
    PROFILE "vs_6_0"
)
gfxbox_register_shader(
    SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/src/samples/impostor/impostor_overlay.hlsl"
    DEST_REL "impostor/impostor_overlay.hlsl"
    ENTRY "PSAtlasPreview"
    PROFILE "ps_6_0"
)
gfxbox_register_shader(
    SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/src/samples/impostor/impostor_overlay.hlsl"
    DEST_REL "impostor/impostor_overlay.hlsl"
    ENTRY "PSOverdrawResolve"
    PROFILE "ps_6_0"
)

gfxbox_stage_shader_file(
    SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/src/samples/shadow_csm/shadow_csm_common.hlsli"
    DEST_REL "shadow_csm/shadow_csm_common.hlsli"
)
gfxbox_register_shader(
    SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/src/samples/shadow_csm/shadow_csm_depth.hlsl"
    DEST_REL "shadow_csm/shadow_csm_depth.hlsl"
    ENTRY "VSMain"
    PROFILE "vs_6_0"
)
gfxbox_register_shader(
    SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/src/samples/shadow_csm/shadow_csm_main.hlsl"
    DEST_REL "shadow_csm/shadow_csm_main.hlsl"
    ENTRY "VSMain"
    PROFILE "vs_6_0"
)
gfxbox_register_shader(
    SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/src/samples/shadow_csm/shadow_csm_main.hlsl"
    DEST_REL "shadow_csm/shadow_csm_main.hlsl"
    ENTRY "PSMain"
    PROFILE "ps_6_0"
)
gfxbox_register_shader(
    SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/src/samples/shadow_csm/shadow_csm_overlay.hlsl"
    DEST_REL "shadow_csm/shadow_csm_overlay.hlsl"
    ENTRY "VSMain"
    PROFILE "vs_6_0"
)
gfxbox_register_shader(
    SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/src/samples/shadow_csm/shadow_csm_overlay.hlsl"
    DEST_REL "shadow_csm/shadow_csm_overlay.hlsl"
    ENTRY "PSCascadePreview"
    PROFILE "ps_6_0"
)
gfxbox_register_shader(
    SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/src/samples/shadow_csm/shadow_csm_evsm.hlsl"
    DEST_REL "shadow_csm/shadow_csm_evsm.hlsl"
    ENTRY "CSConvertAndBlurH"
    PROFILE "cs_6_0"
)
gfxbox_register_shader(
    SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/src/samples/shadow_csm/shadow_csm_evsm.hlsl"
    DEST_REL "shadow_csm/shadow_csm_evsm.hlsl"
    ENTRY "CSBlurV"
    PROFILE "cs_6_0"
)

gfxbox_stage_shader_file(
    SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/src/samples/virtual_shadow_map/vsm_common.hlsli"
    DEST_REL "virtual_shadow_map/vsm_common.hlsli"
)
gfxbox_register_shader(
    SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/src/samples/virtual_shadow_map/vsm_prepass.hlsl"
    DEST_REL "virtual_shadow_map/vsm_prepass.hlsl"
    ENTRY "VSMain"
    PROFILE "vs_6_0"
)
gfxbox_register_shader(
    SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/src/samples/virtual_shadow_map/vsm_page_manage.hlsl"
    DEST_REL "virtual_shadow_map/vsm_page_manage.hlsl"
    ENTRY "CSBeginFrameCache"
    PROFILE "cs_6_0"
)
gfxbox_register_shader(
    SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/src/samples/virtual_shadow_map/vsm_page_manage.hlsl"
    DEST_REL "virtual_shadow_map/vsm_page_manage.hlsl"
    ENTRY "CSInvalidateDynamicPages"
    PROFILE "cs_6_0"
)
gfxbox_register_shader(
    SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/src/samples/virtual_shadow_map/vsm_page_manage.hlsl"
    DEST_REL "virtual_shadow_map/vsm_page_manage.hlsl"
    ENTRY "CSMarkPages"
    PROFILE "cs_6_0"
)
gfxbox_register_shader(
    SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/src/samples/virtual_shadow_map/vsm_page_manage.hlsl"
    DEST_REL "virtual_shadow_map/vsm_page_manage.hlsl"
    ENTRY "CSProcessCacheHits"
    PROFILE "cs_6_0"
)
gfxbox_register_shader(
    SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/src/samples/virtual_shadow_map/vsm_page_manage.hlsl"
    DEST_REL "virtual_shadow_map/vsm_page_manage.hlsl"
    ENTRY "CSGatherAvailableSlots"
    PROFILE "cs_6_0"
)
gfxbox_register_shader(
    SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/src/samples/virtual_shadow_map/vsm_page_manage.hlsl"
    DEST_REL "virtual_shadow_map/vsm_page_manage.hlsl"
    ENTRY "CSAllocateNewPages"
    PROFILE "cs_6_0"
)
gfxbox_register_shader(
    SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/src/samples/virtual_shadow_map/vsm_page_manage.hlsl"
    DEST_REL "virtual_shadow_map/vsm_page_manage.hlsl"
    ENTRY "CSBuildShadowDraws"
    PROFILE "cs_6_0"
)
gfxbox_register_shader(
    SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/src/samples/virtual_shadow_map/vsm_shadow_raster.hlsl"
    DEST_REL "virtual_shadow_map/vsm_shadow_raster.hlsl"
    ENTRY "VSClearTile"
    PROFILE "vs_6_0"
)
gfxbox_register_shader(
    SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/src/samples/virtual_shadow_map/vsm_shadow_raster.hlsl"
    DEST_REL "virtual_shadow_map/vsm_shadow_raster.hlsl"
    ENTRY "VSShadow"
    PROFILE "vs_6_0"
)
gfxbox_register_shader(
    SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/src/samples/virtual_shadow_map/vsm_main.hlsl"
    DEST_REL "virtual_shadow_map/vsm_main.hlsl"
    ENTRY "VSMain"
    PROFILE "vs_6_0"
)
gfxbox_register_shader(
    SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/src/samples/virtual_shadow_map/vsm_main.hlsl"
    DEST_REL "virtual_shadow_map/vsm_main.hlsl"
    ENTRY "PSMain"
    PROFILE "ps_6_0"
)
gfxbox_register_shader(
    SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/src/samples/virtual_shadow_map/vsm_overlay.hlsl"
    DEST_REL "virtual_shadow_map/vsm_overlay.hlsl"
    ENTRY "VSMain"
    PROFILE "vs_6_0"
)
gfxbox_register_shader(
    SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/src/samples/virtual_shadow_map/vsm_overlay.hlsl"
    DEST_REL "virtual_shadow_map/vsm_overlay.hlsl"
    ENTRY "PSPoolPreview"
    PROFILE "ps_6_0"
)

add_executable(gfxbox WIN32
    src/main.cpp
)
target_link_libraries(gfxbox PRIVATE gfxbox_core)
if(MSVC)
    target_compile_options(gfxbox PRIVATE /W4 /permissive- /utf-8 /EHsc)
    target_link_options(gfxbox PRIVATE "/ENTRY:mainCRTStartup")
endif()
add_dependencies(gfxbox gfxbox_shaders)
gfxbox_copy_dxc_runtime(gfxbox)
set_target_properties(gfxbox PROPERTIES
    VS_DEBUGGER_WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
)

enable_testing()

add_executable(gfxbox_tests
    tests/test_main.cpp
)
target_link_libraries(gfxbox_tests PRIVATE gfxbox_core)
if(MSVC)
    target_compile_options(gfxbox_tests PRIVATE /W4 /permissive- /utf-8 /EHsc)
endif()
add_dependencies(gfxbox_tests gfxbox_shaders)
gfxbox_copy_dxc_runtime(gfxbox_tests)

# --- Automated Test Suite ---
add_test(NAME unit.core_and_cli COMMAND gfxbox_tests --suite unit)
add_test(NAME shader.compile_all COMMAND gfxbox_tests --suite shaders)
add_test(NAME d3d12.meshlet_subdiv_rebuild COMMAND gfxbox_tests --suite d3d12)

add_test(NAME cli.help COMMAND gfxbox --help)
set_tests_properties(cli.help PROPERTIES PASS_REGULAR_EXPRESSION "--sample")

add_test(NAME cli.list COMMAND gfxbox --list)
set_tests_properties(cli.list PROPERTIES PASS_REGULAR_EXPRESSION "clear_color")

add_test(NAME cli.list_hello_triangle COMMAND gfxbox --list)
set_tests_properties(cli.list_hello_triangle PROPERTIES PASS_REGULAR_EXPRESSION "hello_triangle")

add_test(NAME cli.list_meshlet COMMAND gfxbox --list)
set_tests_properties(cli.list_meshlet PROPERTIES PASS_REGULAR_EXPRESSION "meshlet")

add_test(NAME cli.list_meshlet_lod COMMAND gfxbox --list)
set_tests_properties(cli.list_meshlet_lod PROPERTIES PASS_REGULAR_EXPRESSION "meshlet_lod")

add_test(NAME cli.list_impostor COMMAND gfxbox --list)
set_tests_properties(cli.list_impostor PROPERTIES PASS_REGULAR_EXPRESSION "impostor")

add_test(NAME cli.list_shadow_csm COMMAND gfxbox --list)
set_tests_properties(cli.list_shadow_csm PROPERTIES PASS_REGULAR_EXPRESSION "shadow_csm")

add_test(NAME cli.list_virtual_shadow_map COMMAND gfxbox --list)
set_tests_properties(cli.list_virtual_shadow_map PROPERTIES PASS_REGULAR_EXPRESSION "virtual_shadow_map")

add_test(NAME cli.invalid_sample COMMAND gfxbox --sample does_not_exist)
set_tests_properties(cli.invalid_sample PROPERTIES WILL_FAIL TRUE)

add_test(NAME cli.invalid_flag COMMAND gfxbox --unknown-option)
set_tests_properties(cli.invalid_flag PROPERTIES WILL_FAIL TRUE)

add_test(NAME smoke.boot_menu COMMAND gfxbox --frames 5 --strict-d3d12)

function(gfxbox_add_sample_smoke_test)
    cmake_parse_arguments(ARG "" "ID;EXPECT_NON_UNIFORM" "" ${ARGN})
    if(NOT ARG_ID)
        message(FATAL_ERROR "gfxbox_add_sample_smoke_test requires ID")
    endif()
    if(NOT DEFINED ARG_EXPECT_NON_UNIFORM)
        set(ARG_EXPECT_NON_UNIFORM OFF)
    endif()

    set(_png_path "${CMAKE_BINARY_DIR}/artifacts/test_${ARG_ID}.png")
    add_test(
        NAME "smoke.${ARG_ID}"
        COMMAND "${CMAKE_COMMAND}"
            -DGFXBOX_EXE=$<TARGET_FILE:gfxbox>
            -DTESTS_EXE=$<TARGET_FILE:gfxbox_tests>
            -DSAMPLE_ID=${ARG_ID}
            -DSCREENSHOT_PATH=${_png_path}
            -DEXPECT_NON_UNIFORM=${ARG_EXPECT_NON_UNIFORM}
            -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/RunSmokeAndVerify.cmake"
    )
endfunction()

gfxbox_add_sample_smoke_test(ID clear_color EXPECT_NON_UNIFORM OFF)
gfxbox_add_sample_smoke_test(ID hello_triangle EXPECT_NON_UNIFORM ON)
gfxbox_add_sample_smoke_test(ID meshlet EXPECT_NON_UNIFORM ON)
gfxbox_add_sample_smoke_test(ID meshlet_lod EXPECT_NON_UNIFORM ON)
gfxbox_add_sample_smoke_test(ID impostor EXPECT_NON_UNIFORM ON)
gfxbox_add_sample_smoke_test(ID shadow_csm EXPECT_NON_UNIFORM ON)
gfxbox_add_sample_smoke_test(ID virtual_shadow_map EXPECT_NON_UNIFORM ON)
