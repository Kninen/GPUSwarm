cmake_minimum_required(VERSION 3.22)
project(GPUSwarm LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_C_STANDARD 11)

# Short FetchContent paths — Windows still has a 260-char default limit.
set(FETCHCONTENT_BASE_DIR "${CMAKE_BINARY_DIR}/d")

include(FetchContent)

# ---------------------------------------------------------------------------
# WebGPU (wgpu-native on desktop, emdawnwebgpu in the browser)
# ---------------------------------------------------------------------------
set(WEBGPU_BUILD_FROM_SOURCE OFF CACHE BOOL "" FORCE)
FetchContent_Declare(webgpu
    GIT_REPOSITORY https://github.com/eliemichel/WebGPU-distribution.git
    GIT_TAG        v0.3.0-gamma
    GIT_SHALLOW    TRUE
)
FetchContent_MakeAvailable(webgpu)

# ---------------------------------------------------------------------------
# GLFW
# ---------------------------------------------------------------------------
if(EMSCRIPTEN)
    add_library(glfw INTERFACE)
    target_link_options(glfw INTERFACE -sUSE_GLFW=3)
else()
    set(GLFW_BUILD_DOCS OFF CACHE BOOL "" FORCE)
    set(GLFW_BUILD_TESTS OFF CACHE BOOL "" FORCE)
    set(GLFW_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
    set(GLFW_INSTALL OFF CACHE BOOL "" FORCE)
    FetchContent_Declare(glfw
        GIT_REPOSITORY https://github.com/glfw/glfw.git
        GIT_TAG        3.4
        GIT_SHALLOW    TRUE
    )
    FetchContent_MakeAvailable(glfw)
endif()

# ---------------------------------------------------------------------------
# Game
# ---------------------------------------------------------------------------
add_executable(swarm
    src/main.cpp
    src/gpu.cpp
    src/game.cpp
    src/stb_impl.cpp
)

target_include_directories(swarm PRIVATE src ${CMAKE_SOURCE_DIR}/third_party)
target_link_libraries(swarm PRIVATE webgpu glfw)

file(TO_CMAKE_PATH "${CMAKE_SOURCE_DIR}/assets" CHUNK_ASSET_DIR_NORM)
if(NOT EMSCRIPTEN)
    target_compile_definitions(swarm PRIVATE "CHUNK_ASSET_DIR=\"${CHUNK_ASSET_DIR_NORM}\"")
endif()

if(MSVC)
    target_compile_definitions(swarm PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS)
    target_compile_options(swarm PRIVATE /W3 /utf-8 /MP)
    set_property(DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR} PROPERTY VS_STARTUP_PROJECT swarm)
elseif(NOT EMSCRIPTEN)
    target_compile_options(swarm PRIVATE -Wall -Wextra)
endif()

if(WIN32)
    target_compile_definitions(swarm PRIVATE GLFW_EXPOSE_NATIVE_WIN32)
endif()

if(UNIX AND NOT APPLE AND NOT EMSCRIPTEN)
    target_compile_definitions(swarm PRIVATE GLFW_EXPOSE_NATIVE_X11)
endif()

if(EMSCRIPTEN)
    set_target_properties(swarm PROPERTIES SUFFIX ".html")
    target_compile_options(swarm PRIVATE -O3 -sUSE_GLFW=3)
    target_link_options(swarm PRIVATE
        -sUSE_GLFW=3
        -sASYNCIFY=1
        -sASYNCIFY_STACK_SIZE=65536
        -sALLOW_MEMORY_GROWTH=1
        -sINITIAL_MEMORY=134217728
        -sSTACK_SIZE=1048576
        -sENVIRONMENT=web
        -sNO_EXIT_RUNTIME=1
        -sASSERTIONS=1
        --shell-file=${CMAKE_SOURCE_DIR}/web/shell.html
        --preload-file=${CMAKE_SOURCE_DIR}/assets/atlas.png@/assets/atlas.png
    )
else()
    target_copy_webgpu_binaries(swarm)
    add_custom_command(TARGET swarm POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory $<TARGET_FILE_DIR:swarm>/assets
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            ${CMAKE_SOURCE_DIR}/assets/atlas.png
            $<TARGET_FILE_DIR:swarm>/assets/atlas.png
    )
endif()

message(STATUS "GPU Swarm: native Release exe, or emcmake for web")

enable_testing()
add_executable(test_sim tests/test_sim.cpp)
target_include_directories(test_sim PRIVATE src)
if(MSVC)
    target_compile_definitions(test_sim PRIVATE _CRT_SECURE_NO_WARNINGS)
endif()
add_test(NAME sim COMMAND test_sim)
if(NOT EMSCRIPTEN)
    add_test(NAME gpu_combat COMMAND swarm --self-test)
endif()
