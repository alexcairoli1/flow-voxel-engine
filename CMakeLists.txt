cmake_minimum_required(VERSION 3.25)
project(FlowVoxelEngine LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(Vulkan REQUIRED)
find_package(SDL3 CONFIG REQUIRED)
find_package(glm CONFIG REQUIRED)
find_package(Tracy CONFIG REQUIRED)

option(FVE_PROFILE "Enable Tracy profiling" ON)

add_executable(fve
    src/main.cpp
    src/frame_timer.cpp
)

target_include_directories(fve PRIVATE src)
target_link_libraries(fve PRIVATE Vulkan::Vulkan SDL3::SDL3 glm::glm Tracy::TracyClient)

if(FVE_PROFILE)
    target_compile_definitions(fve PRIVATE TRACY_ENABLE)
endif()

if(MSVC)
    target_compile_options(fve PRIVATE /W4 /permissive-)
else()
    target_compile_options(fve PRIVATE -Wall -Wextra -Wpedantic)
endif()
