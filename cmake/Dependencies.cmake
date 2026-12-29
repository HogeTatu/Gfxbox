include(FetchContent)

FetchContent_Declare(
    imgui
    GIT_REPOSITORY https://github.com/ocornut/imgui.git
    GIT_TAG v1.91.9
    GIT_SHALLOW TRUE
)

FetchContent_MakeAvailable(imgui)

add_library(imgui STATIC
    "${imgui_SOURCE_DIR}/imgui.cpp"
    "${imgui_SOURCE_DIR}/imgui_draw.cpp"
    "${imgui_SOURCE_DIR}/imgui_tables.cpp"
    "${imgui_SOURCE_DIR}/imgui_widgets.cpp"
    "${imgui_SOURCE_DIR}/imgui_demo.cpp"
    "${imgui_SOURCE_DIR}/backends/imgui_impl_win32.cpp"
    "${imgui_SOURCE_DIR}/backends/imgui_impl_dx12.cpp"
)

target_include_directories(imgui SYSTEM PUBLIC
    "${imgui_SOURCE_DIR}"
    "${imgui_SOURCE_DIR}/backends"
)

target_compile_definitions(imgui PUBLIC
    UNICODE
    _UNICODE
    WIN32_LEAN_AND_MEAN
    NOMINMAX
)

target_link_libraries(imgui PUBLIC
    d3d12
    dxgi
)

# --- Optional Research Utilities Dependencies ---

set(MESHOPT_BUILD_DEMO OFF CACHE BOOL "" FORCE)
set(MESHOPT_BUILD_GLTFPACK OFF CACHE BOOL "" FORCE)
set(MESHOPT_BUILD_TOOLS OFF CACHE BOOL "" FORCE)
set(MESHOPT_BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)

FetchContent_Declare(
    meshoptimizer
    GIT_REPOSITORY https://github.com/zeux/meshoptimizer.git
    GIT_TAG v0.22
    GIT_SHALLOW TRUE
)

FetchContent_Declare(
    cgltf
    GIT_REPOSITORY https://github.com/jkuhlmann/cgltf.git
    GIT_TAG v1.14
    GIT_SHALLOW TRUE
    SOURCE_SUBDIR __gfxbox_header_only__
)

FetchContent_Declare(
    fast_obj
    GIT_REPOSITORY https://github.com/thisistherk/fast_obj.git
    GIT_TAG v1.3
    GIT_SHALLOW TRUE
    SOURCE_SUBDIR __gfxbox_header_only__
)

FetchContent_MakeAvailable(meshoptimizer cgltf fast_obj)

if(TARGET meshoptimizer)
    get_target_property(_meshopt_includes meshoptimizer INTERFACE_INCLUDE_DIRECTORIES)
    if(_meshopt_includes)
        set_target_properties(meshoptimizer PROPERTIES INTERFACE_SYSTEM_INCLUDE_DIRECTORIES "${_meshopt_includes}")
    endif()
endif()

if(NOT TARGET cgltf)
    add_library(cgltf INTERFACE)
    target_include_directories(cgltf SYSTEM INTERFACE "${cgltf_SOURCE_DIR}")
endif()

if(NOT TARGET fast_obj)
    add_library(fast_obj INTERFACE)
    target_include_directories(fast_obj SYSTEM INTERFACE "${fast_obj_SOURCE_DIR}")
endif()
