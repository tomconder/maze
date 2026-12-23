find_package(glfw3 CONFIG REQUIRED)
find_package(spdlog CONFIG REQUIRED)
find_package(Vulkan REQUIRED)
find_package(imgui CONFIG REQUIRED)
find_package(vk-bootstrap CONFIG REQUIRED)

# spirv-reflect has no CMake config in vcpkg: find the static library.
find_library(SPIRV_REFLECT_LIBRARY spirv-reflect-static REQUIRED)
find_path(SPIRV_REFLECT_INCLUDE_DIR spirv_reflect.h REQUIRED)

# The shader pack reader is the one the game uses.
add_executable(vulkan_skeleton main.cpp shadermodules.cpp gpumemory.cpp
        uploadcheck.cpp pipeline.cpp drawscene.cpp samples.cpp
        pipelinecache.cpp pipelinecheck.cpp
        rendercheck.cpp formatcheck.cpp
        shadowcheck.cpp prepasscheck.cpp taacheck.cpp pointshadowcheck.cpp framecheck.cpp querycheck.cpp
        imguilayer.cpp imguicheck.cpp
        ${CMAKE_SOURCE_DIR}/sponge/src/asset/format/shaderpack.cpp)
target_include_directories(vulkan_skeleton PRIVATE
        ${CMAKE_SOURCE_DIR}/sponge/src ${SPIRV_REFLECT_INCLUDE_DIR})
set_target_properties(vulkan_skeleton PROPERTIES CXX_STANDARD 23)
target_compile_definitions(vulkan_skeleton PRIVATE GLFW_INCLUDE_NONE)
find_package(fmt CONFIG REQUIRED)
target_link_libraries(vulkan_skeleton PRIVATE glfw spdlog::spdlog fmt::fmt
        ${SPIRV_REFLECT_LIBRARY} Vulkan::Vulkan imgui::imgui
        vk-bootstrap::vk-bootstrap)

# The validation layer is a vcpkg package, not an installed SDK. Use the
# release build of the layer: the debug build warns that it is slow.
target_compile_definitions(vulkan_skeleton PRIVATE
        $<$<CONFIG:Debug>:VULKAN_LAYER_PATH="${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/bin">)
