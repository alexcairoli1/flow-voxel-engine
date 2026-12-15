cmake_minimum_required(VERSION 3.25)
project(FlowVoxelEngine LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(Vulkan REQUIRED)
find_package(SDL3 CONFIG REQUIRED)
find_package(Tracy CONFIG QUIET)

find_program(GLSLC glslc HINTS "$ENV{VULKAN_SDK}/bin" "$ENV{VULKAN_SDK}/Bin" REQUIRED)

# Off by default: with no profiler attached, the vcpkg Tracy client froze
# fve.exe (every thread suspended) after 6-20 s on Windows. Turn on only
# to profile with the Tracy server connected.
option(FVE_PROFILE "Enable Tracy profiling when Tracy is available" OFF)

add_executable(fve
    src/main.cpp
    src/gpu.cpp
    src/swapchain.cpp
    src/engine.cpp
    src/frame_timer.cpp
    src/tools.cpp
    src/breath.cpp
    src/audio.cpp
    src/soundscape.cpp
    src/crash_report.cpp
    src/physics.cpp
    src/voxel_model.cpp
    src/model_gpu.cpp
    src/creatures.cpp
    src/loading_screen.cpp
    src/editor/cloud_import.cpp
    src/editor/edit_model.cpp
    src/editor/editor.cpp
    src/editor/editor_app.cpp
    src/editor/mesh_import.cpp
    src/editor/model_viewer.cpp
    third_party/pl_mpeg/pl_mpeg.c
    third_party/imgui/imgui.cpp
    third_party/imgui/imgui_draw.cpp
    third_party/imgui/imgui_tables.cpp
    third_party/imgui/imgui_widgets.cpp
    third_party/imgui/backends/imgui_impl_sdl3.cpp
    third_party/imgui/backends/imgui_impl_vulkan.cpp
    third_party/cgltf/cgltf.c
    third_party/stb/stb_image.c
)

target_include_directories(fve PRIVATE src third_party/pl_mpeg third_party/imgui third_party/imgui/backends
                                       third_party/cgltf third_party/stb)
# pl_mpeg (MPEG-1 decoder for the loading screen's video), Dear ImGui (the
# asset editor's panels, v1.91.9b), cgltf and stb_image (its mesh import) are
# someone else's code: no warnings from them.
set(FVE_THIRD_PARTY_SOURCES
    third_party/pl_mpeg/pl_mpeg.c
    third_party/imgui/imgui.cpp
    third_party/imgui/imgui_draw.cpp
    third_party/imgui/imgui_tables.cpp
    third_party/imgui/imgui_widgets.cpp
    third_party/imgui/backends/imgui_impl_sdl3.cpp
    third_party/imgui/backends/imgui_impl_vulkan.cpp
    third_party/cgltf/cgltf.c
    third_party/stb/stb_image.c)
if(MSVC)
    set_source_files_properties(${FVE_THIRD_PARTY_SOURCES} PROPERTIES COMPILE_OPTIONS "/W0")
else()
    set_source_files_properties(${FVE_THIRD_PARTY_SOURCES} PROPERTIES COMPILE_OPTIONS "-w")
endif()
target_link_libraries(fve PRIVATE Vulkan::Vulkan SDL3::SDL3)

if(FVE_PROFILE AND Tracy_FOUND)
    target_link_libraries(fve PRIVATE Tracy::TracyClient)
    target_compile_definitions(fve PRIVATE FVE_TRACY TRACY_ENABLE)
endif()

if(MSVC)
    target_compile_options(fve PRIVATE /W4 /permissive- /Zi)
    # Symbols in Release too, so a crash report can name functions and lines.
    target_link_options(fve PRIVATE /DEBUG /OPT:REF /OPT:ICF)
    target_link_libraries(fve PRIVATE dbghelp)
else()
    target_compile_options(fve PRIVATE -Wall -Wextra -Wpedantic -Wno-missing-field-initializers)
endif()

# Compile every compute shader to SPIR-V.
file(GLOB SHADER_SOURCES CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/shaders/*.comp")
file(GLOB SHADER_INCLUDES CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/shaders/*.glsl")
set(SHADER_OUTPUTS "")
foreach(SHADER ${SHADER_SOURCES})
    get_filename_component(NAME ${SHADER} NAME)
    set(OUT "${CMAKE_BINARY_DIR}/shaders/${NAME}.spv")
    add_custom_command(
        OUTPUT ${OUT}
        COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_BINARY_DIR}/shaders"
        COMMAND ${GLSLC} -O --target-env=vulkan1.3 -I "${CMAKE_SOURCE_DIR}/shaders" ${SHADER} -o ${OUT}
        DEPENDS ${SHADER} ${SHADER_INCLUDES}
        COMMENT "Compiling shader ${NAME}"
        VERBATIM)
    list(APPEND SHADER_OUTPUTS ${OUT})
endforeach()
# The ray march's A/B variant (F4 flips between the two): the same source with
# AB_B defined; see the top of shaders/march.comp.
set(MARCH_B_OUT "${CMAKE_BINARY_DIR}/shaders/march_b.comp.spv")
add_custom_command(
    OUTPUT ${MARCH_B_OUT}
    COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_BINARY_DIR}/shaders"
    COMMAND ${GLSLC} -O --target-env=vulkan1.3 -DAB_B -I "${CMAKE_SOURCE_DIR}/shaders"
            "${CMAKE_SOURCE_DIR}/shaders/march.comp" -o ${MARCH_B_OUT}
    DEPENDS "${CMAKE_SOURCE_DIR}/shaders/march.comp" ${SHADER_INCLUDES}
    COMMENT "Compiling shader march.comp (A/B variant B)"
    VERBATIM)
list(APPEND SHADER_OUTPUTS ${MARCH_B_OUT})
add_custom_target(fve_shaders DEPENDS ${SHADER_OUTPUTS})
add_dependencies(fve fve_shaders)

# Multi-config generators (Visual Studio) put the exe in a Release/ subfolder:
# copy the compiled shaders next to it.
add_custom_command(TARGET fve POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory "${CMAKE_BINARY_DIR}/shaders" "$<TARGET_FILE_DIR:fve>/shaders")
# Assets next to the exe too: the loading screen's video, the test voxel
# models (tools/make_test_models.py).
add_custom_command(TARGET fve POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory "${CMAKE_SOURCE_DIR}/assets" "$<TARGET_FILE_DIR:fve>/assets")
