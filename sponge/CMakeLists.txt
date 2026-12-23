#Sponge Engine
include(GNUInstallDirs)

file(
        GLOB HEADER_FILES
        CONFIGURE_DEPENDS
        LIST_DIRECTORIES false
        src/*.hpp
        src/app/*.hpp
        src/asset/*.hpp
        src/asset/format/*.hpp
        src/audio/*.hpp
        src/core/*.hpp
        src/debug/*.hpp
        src/event/*.hpp
        src/imgui/*.hpp
        src/input/*.hpp
        src/layer/*.hpp
        src/logging/*.hpp
        src/math/*.hpp
        src/render/draw/*.hpp
        src/render/effect/*.hpp
        src/render/light/*.hpp
        src/render/mesh/*.hpp
        src/render/visibility/*.hpp
        src/thread/*.hpp)

file(
        GLOB SOURCE_FILES
        CONFIGURE_DEPENDS
        LIST_DIRECTORIES false
        src/app/*.cpp
        src/asset/*.cpp
        src/asset/format/*.cpp
        src/audio/*.cpp
        src/core/*.cpp
        src/input/*.cpp
        src/layer/*.cpp
        src/logging/*.cpp
        src/math/*.cpp
        src/render/draw/*.cpp
        src/render/effect/*.cpp
        src/render/light/*.cpp
        src/render/mesh/*.cpp
        src/render/visibility/*.cpp
        src/thread/*.cpp)

# GPU backend. The headers in src/gpu are shared. Each backend directory holds
# the implementation of those headers.
set(GPU_BACKEND "GL" CACHE STRING "GPU backend: GL or VULKAN")
set_property(CACHE GPU_BACKEND PROPERTY STRINGS GL VULKAN)
message(STATUS "Including GPU backend ${GPU_BACKEND}")
file(
        GLOB GPU_HEADERS
        CONFIGURE_DEPENDS
        LIST_DIRECTORIES false
        src/gpu/debug/*.hpp src/gpu/*.hpp)
list(APPEND HEADER_FILES ${GPU_HEADERS})
file(
        GLOB GPU_SOURCES
        CONFIGURE_DEPENDS
        LIST_DIRECTORIES false
        src/gpu/*.cpp)
list(APPEND SOURCE_FILES ${GPU_SOURCES})

if (GPU_BACKEND STREQUAL "GL")
    file(
            GLOB GL_HEADERS
            CONFIGURE_DEPENDS
            LIST_DIRECTORIES false
            src/gpu/gl/*.hpp)
    list(APPEND HEADER_FILES ${GL_HEADERS})
    file(
            GLOB GL_SOURCES
            CONFIGURE_DEPENDS
            LIST_DIRECTORIES false
            deps/glad2/src/gl.c src/gpu/gl/*.cpp)
    list(APPEND SOURCE_FILES ${GL_SOURCES})
elseif (GPU_BACKEND STREQUAL "VULKAN")
    file(
            GLOB VULKAN_HEADERS
            CONFIGURE_DEPENDS
            LIST_DIRECTORIES false
            src/gpu/vulkan/*.hpp)
    list(APPEND HEADER_FILES ${VULKAN_HEADERS})
    file(
            GLOB VULKAN_SOURCES
            CONFIGURE_DEPENDS
            LIST_DIRECTORIES false
            src/gpu/vulkan/*.cpp)
    list(APPEND SOURCE_FILES ${VULKAN_SOURCES})
else ()
    message(FATAL_ERROR "Unknown GPU_BACKEND ${GPU_BACKEND}")
endif ()

# glfw
message(STATUS "Including glfw platform files")
file(
        GLOB GLFW_HEADERS
        LIST_DIRECTORIES false
        src/platform/glfw/core/*.hpp)
list(APPEND HEADER_FILES ${GLFW_HEADERS})
file(
        GLOB GLFW_SOURCES
        LIST_DIRECTORIES false
        src/platform/glfw/core/*.cpp)
list(APPEND SOURCE_FILES ${GLFW_SOURCES})

if (ENABLE_IMGUI)
    message(STATUS "Including imgui files")
    file(
            GLOB IMGUI_SOURCES
            LIST_DIRECTORIES false
            src/imgui/*.cpp)
    list(APPEND SOURCE_FILES ${IMGUI_SOURCES})
endif ()

if (WIN32)
    message(STATUS "Including Windows platform files")
    file(GLOB WIN_HEADERS src/platform/windows/core/*.hpp)
    list(APPEND HEADER_FILES ${WIN_HEADERS})
    file(GLOB WIN_SOURCES src/platform/windows/core/*.cpp)
    list(APPEND SOURCE_FILES ${WIN_SOURCES})
endif ()

if (UNIX)
    message(STATUS "Including Linux platform files")
    file(GLOB LINUX_HEADERS src/platform/linux/core/*.hpp)
    list(APPEND HEADER_FILES ${LINUX_HEADERS})
    file(GLOB LINUX_SOURCES src/platform/linux/core/*.cpp)
    list(APPEND SOURCE_FILES ${LINUX_SOURCES})
endif ()

find_package(glfw3 CONFIG REQUIRED)
find_package(glm CONFIG REQUIRED)
find_package(fkYAML CONFIG REQUIRED)
find_package(spdlog CONFIG REQUIRED)
if (WIN32)
    # The installed spdlog config adds /Zc:__cplusplus whenever CMake sets MSVC,
    # which plain clang on Windows does too, and the GNU-style driver rejects it.
    set_property(TARGET spdlog::spdlog_header_only PROPERTY INTERFACE_COMPILE_OPTIONS "")
endif ()
find_path(MINIAUDIO_INCLUDE_DIR miniaudio.h REQUIRED)

find_package(OpenGL REQUIRED)

if (ENABLE_IMGUI)
    find_package(imgui CONFIG REQUIRED)
endif ()

if (ENABLE_PROFILING)
    find_package(Tracy CONFIG REQUIRED)
endif ()

# Build options shared by the engine. Warnings are a
# separate target so vendored code can take the options without -Wall -Werror.
add_library(sponge_options INTERFACE)
add_library(sponge_warnings INTERFACE)
add_library(sponge::options ALIAS sponge_options)

find_package(fmt CONFIG REQUIRED)

add_library(sponge ${HEADER_FILES} ${SOURCE_FILES})
add_library(sponge::sponge ALIAS sponge)
target_link_libraries(sponge PUBLIC sponge_options sponge_warnings)
target_link_libraries(sponge PRIVATE fmt::fmt)

# leak checking comes with AddressSanitizer on Linux
if (ENABLE_SANITIZERS)
    if (WIN32)
        message(FATAL_ERROR "ENABLE_SANITIZERS is not supported on Windows")
    endif ()
    target_compile_options(sponge_options INTERFACE -fsanitize=address,undefined)
    target_link_options(sponge_options INTERFACE -fsanitize=address,undefined)
endif ()

# see the implications here: https://stackoverflow.com/q/45685487
target_compile_options(sponge_options INTERFACE $<$<CONFIG:RELEASE>:-ffast-math>)

# do not omit frame pointers for crash dumps
target_compile_options(sponge_options INTERFACE -fno-omit-frame-pointer)

# enable exception handling
target_compile_options(sponge_options INTERFACE -fexceptions)

# enable warnings as errors
target_compile_options(sponge_warnings INTERFACE -Wall -Werror)

# disable RTTI
target_compile_options(sponge_options INTERFACE $<$<COMPILE_LANGUAGE:CXX>:-fno-rtti>)

# enable separate sections per function and data item
target_compile_options(sponge_options
        INTERFACE $<$<CONFIG:RELEASE>:-ffunction-sections>)
target_compile_options(sponge_options INTERFACE $<$<CONFIG:RELEASE>:-fdata-sections>)

# discard unused sections; lld-link does this by default in a release link
if (NOT WIN32)
    target_link_options(
            sponge_options INTERFACE
            $<$<CONFIG:RELEASE>:$<$<CXX_COMPILER_ID:Clang,GNU>:-Wl,--gc-sections>>)
endif ()
target_link_options(
        sponge_options INTERFACE
        $<$<CONFIG:RELEASE>:$<$<CXX_COMPILER_ID:AppleClang>:-Wl,-dead_strip>>)

# control flow guard; the link needs the flag too, to emit the guard tables
if (WIN32)
    target_compile_options(sponge_options INTERFACE "$<$<NOT:$<CONFIG:DEBUG>>:SHELL:-Xclang -cfguard>")
    target_link_options(sponge_options INTERFACE $<$<NOT:$<CONFIG:DEBUG>>:-Wl,-guard:cf>)
endif ()

set_target_properties(sponge PROPERTIES CXX_STANDARD 23)

target_compile_definitions(sponge PUBLIC GLFW_INCLUDE_NONE)
target_compile_definitions(sponge PUBLIC
        SPDLOG_ACTIVE_LEVEL=$<IF:$<CONFIG:Debug>,0,4>)

target_include_directories(sponge PUBLIC src)
target_include_directories(sponge PUBLIC deps/glad2/include)
target_include_directories(sponge SYSTEM PRIVATE ${MINIAUDIO_INCLUDE_DIR})

target_link_libraries(sponge PUBLIC glfw)
target_link_libraries(sponge PUBLIC glm::glm-header-only)
target_link_libraries(sponge PRIVATE fkYAML::fkYAML)
if (GPU_BACKEND STREQUAL "GL")
    target_link_libraries(sponge PRIVATE OpenGL::GL)
else ()
    find_package(Vulkan REQUIRED)
    find_package(vk-bootstrap CONFIG REQUIRED)
    # spirv-reflect has no CMake config in vcpkg: find the static library.
    find_library(SPIRV_REFLECT_LIBRARY spirv-reflect-static REQUIRED)
    find_path(SPIRV_REFLECT_INCLUDE_DIR spirv_reflect.h REQUIRED)
    target_include_directories(sponge PRIVATE ${SPIRV_REFLECT_INCLUDE_DIR})
    target_link_libraries(sponge PRIVATE ${SPIRV_REFLECT_LIBRARY})
    target_link_libraries(sponge PUBLIC Vulkan::Vulkan)
    target_link_libraries(sponge PRIVATE vk-bootstrap::vk-bootstrap)
    target_compile_definitions(sponge PUBLIC SPONGE_GPU_VULKAN)
    # The validation layer is a vcpkg package, not an installed SDK.
    target_compile_definitions(sponge PRIVATE
            $<$<CONFIG:Debug>:VULKAN_LAYER_PATH="${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/bin">)
endif ()
target_link_libraries(sponge PUBLIC spdlog::spdlog spdlog::spdlog_header_only)
if (UNIX)
    find_package(Threads REQUIRED)
    target_link_libraries(sponge PRIVATE Threads::Threads ${CMAKE_DL_LIBS})
endif ()
if (ENABLE_IMGUI)
    target_link_libraries(sponge PUBLIC imgui::imgui)
endif ()
if (ENABLE_PROFILING)
    target_link_libraries(sponge PUBLIC Tracy::TracyClient)
endif ()
