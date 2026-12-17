cmake_minimum_required(VERSION 4.1)

project(ogfx)

add_library(ogfx-core STATIC
        src/VkContext.cpp
        src/resources/Image.cpp
        src/resources/Buffer.cpp
        src/VkCommon.cpp
        src/Window.cpp
        src/Gui.cpp
        src/shaders/Shader.cpp
        src/resources/BindlessDescriptors.cpp
        src/text/MsdfFont.cpp
        src/canvas/Canvas.cpp
)

# Built-in shaders, compiled to SPIR-V arrays in generated headers
find_program(OGFX_GLSLANG_VALIDATOR glslangValidator HINTS $ENV{VULKAN_SDK}/Bin REQUIRED)
set(OGFX_SHADER_HEADER_DIR ${CMAKE_CURRENT_BINARY_DIR}/generated)

function(ogfx_embed_shader source stage define name)
    set(output ${OGFX_SHADER_HEADER_DIR}/ogfx/shaders/${name}.h)
    add_custom_command(
            OUTPUT ${output}
            COMMAND ${CMAKE_COMMAND} -E make_directory ${OGFX_SHADER_HEADER_DIR}/ogfx/shaders
            COMMAND ${OGFX_GLSLANG_VALIDATOR} -V --target-env vulkan1.3 -S ${stage} -D${define}
                    --vn ${name} -o ${output} ${CMAKE_CURRENT_SOURCE_DIR}/${source}
            DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/${source}
            VERBATIM
    )
    target_sources(ogfx-core PRIVATE ${output})
endfunction()

ogfx_embed_shader(shaders/Canvas.glsl vert CANVAS_VERTEX k_canvas_vertex)
ogfx_embed_shader(shaders/Canvas.glsl frag CANVAS_FRAGMENT k_canvas_fragment)

add_library(imgui STATIC
        ../extern/imgui/imgui.cpp
        ../extern/imgui/imgui_draw.cpp
        ../extern/imgui/imgui_demo.cpp
        ../extern/imgui/imgui_tables.cpp
        ../extern/imgui/imgui_widgets.cpp
        ../extern/imgui/backends/imgui_impl_vulkan.cpp
        ../extern/imgui/backends/imgui_impl_glfw.cpp
        ../extern/imgui/misc/cpp/imgui_stdlib.cpp
)

target_include_directories(imgui PRIVATE
        ${ogfx-core_include_dirs}
)

target_compile_options(ogfx-core PRIVATE ${ogfx-core-compile-options})

target_compile_definitions(imgui PRIVATE IMGUI_IMPL_VULKAN_USE_VOLK)

target_include_directories(ogfx-core PRIVATE
        ${ogfx-core_include_dirs}
        ${OGFX_SHADER_HEADER_DIR}
)

target_link_libraries(ogfx-core PUBLIC
        ${ogfx-core-libs}
        imgui
)

target_precompile_headers(ogfx-core PRIVATE include/ogfx/pch.h)
