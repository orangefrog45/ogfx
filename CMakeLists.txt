cmake_minimum_required(VERSION 4.1)
project(ogfx-core)

set(CMAKE_CXX_STANDARD 23)

set(VK_BOOTSTRAP_VULKAN_HEADER_DIR $ENV{VULKAN_SDK}/Include)
add_subdirectory(extern/vk-bootstrap)
add_subdirectory(extern/otl)

find_package(Vulkan REQUIRED)
add_subdirectory(extern/VulkanMemoryAllocator)
add_subdirectory(extern/volk)
if (WIN32)
    target_compile_definitions(volk PRIVATE VK_USE_PLATFORM_WIN32_KHR)
endif ()
add_subdirectory(extern/glfw)
add_subdirectory(extern/spirv-cross)

set(MSDFGEN_CORE_ONLY ON CACHE BOOL "" FORCE)
set(MSDFGEN_BUILD_STANDALONE OFF CACHE BOOL "" FORCE)
set(MSDFGEN_USE_VCPKG OFF CACHE BOOL "" FORCE)
set(MSDFGEN_USE_SKIA OFF CACHE BOOL "" FORCE)
set(MSDFGEN_INSTALL OFF CACHE BOOL "" FORCE)
set(MSDFGEN_DYNAMIC_RUNTIME ON CACHE BOOL "" FORCE)
add_subdirectory(extern/msdfgen)

set(ogfx-core_include_dirs
        ${CMAKE_CURRENT_LIST_DIR}/core/include
        ${CMAKE_CURRENT_LIST_DIR}/extern/vk-bootstrap/src
        ${CMAKE_CURRENT_LIST_DIR}/extern/VulkanMemoryAllocator/include
        ${CMAKE_CURRENT_LIST_DIR}/extern/glfw/include
        ${CMAKE_CURRENT_LIST_DIR}/extern/lml/include
        ${CMAKE_CURRENT_LIST_DIR}/extern/imgui
        ${CMAKE_CURRENT_LIST_DIR}/extern
        ${CMAKE_CURRENT_LIST_DIR}/extern/volk
        ${CMAKE_CURRENT_LIST_DIR}/../../extern/entt/src
        $ENV{VULKAN_SDK}/Include
        ${otl_include_dirs}
        CACHE STRING "" FORCE
)
set(ogfx_include_dirs ${ogfx-core_include_dirs} CACHE STRING "" FORCE)

set(ogfx-core-libs
        vk-bootstrap::vk-bootstrap
        VulkanMemoryAllocator
        volk
        glfw
        otl
        ${Vulkan_LIBRARIES}
        spirv-cross-cpp
        msdfgen::msdfgen-core
        CACHE STRING "" FORCE
)

set(ogfx-core-compile-options
        $<$<AND:$<CXX_COMPILER_ID:MSVC>,$<COMPILE_LANGUAGE:CXX>>:
        /Zc:preprocessor
        /W4
        >
        $<$<AND:$<CXX_COMPILER_ID:MSVC>,$<COMPILE_LANGUAGE:CUDA>>:
        -Xcompiler=/Zc:preprocessor
        -Xcompiler=/W4
        >
        $<$<OR:$<CXX_COMPILER_ID:Clang>,$<CXX_COMPILER_ID:AppleClang>>:
        -Wall
        -Wextra
        -Wno-documentation-deprecated-sync
        -Wno-c++98-compat-pedantic
        -Wno-c++98-compat
        -Wno-gnu-anonymous-struct
        -Wno-documentation
        -Wno-nested-anon-types
        -Wno-switch-default
        -Wno-old-style-cast
        -Wno-unsafe-buffer-usage
        -Wno-c++20-compat
        -Wno-missing-designated-field-initializers
        -Wno-missing-field-initializers
        -Wno-exit-time-destructors
        -Wno-sign-conversion
        -Wno-unused-template
        >
        CACHE STRING "" FORCE
)

add_subdirectory(core)
add_subdirectory(demo)

