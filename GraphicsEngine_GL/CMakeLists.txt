
cmake_minimum_required(VERSION 3.19)
project(GraphicsEngine_GL LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(Python3 REQUIRED COMPONENTS Interpreter)
find_package(OpenGL REQUIRED)

# --------------------------------------------------
# Engine directories
# --------------------------------------------------

set(ENGINE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/GraphicsEngine_GL")
set(PROJECT_FILE "${CMAKE_CURRENT_SOURCE_DIR}/Engine.projectFile")
set(GENERATOR_SCRIPT "${CMAKE_CURRENT_SOURCE_DIR}/generate_components.py")

set(GENERATED_DIR "${CMAKE_CURRENT_BINARY_DIR}/Generated")
set(GENERATED_CPP "${GENERATED_DIR}/RegisterComponents.cpp")
set(GENERATED_HEADER "${GENERATED_DIR}/RegisterComponents.h")

# --------------------------------------------------
# Bullet Physics
# --------------------------------------------------

set(BULLET_DIR "${ENGINE_DIR}/ThirdParty/include/bullet3")

if(NOT EXISTS "${BULLET_DIR}/CMakeLists.txt")
    message(FATAL_ERROR
            "Bullet Physics no existeix a: ${BULLET_DIR}"
    )
endif()

set(BUILD_BULLET2_DEMOS OFF CACHE BOOL "" FORCE)
set(BUILD_CPU_DEMOS OFF CACHE BOOL "" FORCE)
set(BUILD_OPENGL3_DEMOS OFF CACHE BOOL "" FORCE)
set(BUILD_UNIT_TESTS OFF CACHE BOOL "" FORCE)
set(BUILD_EXTRAS OFF CACHE BOOL "" FORCE)
set(BUILD_PYBULLET OFF CACHE BOOL "" FORCE)
set(BUILD_BULLET3 OFF CACHE BOOL "" FORCE)
set(BUILD_ENET OFF CACHE BOOL "" FORCE)
set(BUILD_CLSOCKET OFF CACHE BOOL "" FORCE)
set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)

add_subdirectory(
        "${BULLET_DIR}"
        "${CMAKE_CURRENT_BINARY_DIR}/bullet"
)

# --------------------------------------------------
# RmlUi
# --------------------------------------------------

set(RMLUI_DIR
        "${ENGINE_DIR}/ThirdParty/include/RmlUi"
)

set(RMLUI_SAMPLES OFF CACHE BOOL "" FORCE)
set(RMLUI_TESTS OFF CACHE BOOL "" FORCE)

add_subdirectory(
        "${RMLUI_DIR}"
        "${CMAKE_CURRENT_BINARY_DIR}/rmlui"
)

# --------------------------------------------------
# Assimp
# --------------------------------------------------

set(ASSIMP_DIR "${ENGINE_DIR}/ThirdParty/include/assimp")

if(NOT EXISTS "${ASSIMP_DIR}/CMakeLists.txt")
    message(FATAL_ERROR
            "Assimp no existeix a: ${ASSIMP_DIR}"
    )
endif()

set(ASSIMP_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(ASSIMP_BUILD_ASSIMP_TOOLS OFF CACHE BOOL "" FORCE)
set(ASSIMP_INSTALL OFF CACHE BOOL "" FORCE)
set(ASSIMP_BUILD_ZLIB ON CACHE BOOL "" FORCE)

add_subdirectory(
        "${ASSIMP_DIR}"
        "${CMAKE_CURRENT_BINARY_DIR}/assimp"
)

# --------------------------------------------------
# Read the projectFile components
# --------------------------------------------------

get_filename_component(PROJECT_DIR "${PROJECT_FILE}" DIRECTORY)

if(NOT EXISTS "${PROJECT_FILE}")
    message(FATAL_ERROR "No existeix: ${PROJECT_FILE}")
endif()

if(NOT EXISTS "${GENERATOR_SCRIPT}")
    message(FATAL_ERROR "No existeix: ${GENERATOR_SCRIPT}")
endif()

set_property(DIRECTORY APPEND PROPERTY
        CMAKE_CONFIGURE_DEPENDS "${PROJECT_FILE}"
)

file(READ "${PROJECT_FILE}" PROJECT_JSON)

string(JSON COMPONENT_COUNT LENGTH
        "${PROJECT_JSON}" components
)

set(COMPONENT_SOURCES "")
set(COMPONENT_HEADERS "")
set(COMPONENT_INCLUDE_DIRS "")

if(COMPONENT_COUNT GREATER 0)

    math(EXPR LAST_COMPONENT "${COMPONENT_COUNT} - 1")

    foreach(INDEX RANGE 0 ${LAST_COMPONENT})

        string(JSON COMPONENT_HEADER
                GET "${PROJECT_JSON}" components ${INDEX} header
        )

        string(JSON COMPONENT_SOURCE
                GET "${PROJECT_JSON}" components ${INDEX} source
        )

        get_filename_component(HEADER_PATH
                "${COMPONENT_HEADER}"
                ABSOLUTE
                BASE_DIR "${PROJECT_DIR}"
        )

        get_filename_component(SOURCE_PATH
                "${COMPONENT_SOURCE}"
                ABSOLUTE
                BASE_DIR "${PROJECT_DIR}"
        )

        if(NOT EXISTS "${HEADER_PATH}")
            message(FATAL_ERROR
                    "No existeix el header: ${HEADER_PATH}"
            )
        endif()

        if(NOT EXISTS "${SOURCE_PATH}")
            message(FATAL_ERROR
                    "No existeix el source: ${SOURCE_PATH}"
            )
        endif()

        get_filename_component(
                HEADER_DIR "${HEADER_PATH}" DIRECTORY
        )

        list(APPEND COMPONENT_HEADERS "${HEADER_PATH}")
        list(APPEND COMPONENT_SOURCES "${SOURCE_PATH}")
        list(APPEND COMPONENT_INCLUDE_DIRS "${HEADER_DIR}")

    endforeach()

endif()

list(REMOVE_DUPLICATES COMPONENT_INCLUDE_DIRS)

# --------------------------------------------------
# Generate RegisterComponents
# --------------------------------------------------

file(MAKE_DIRECTORY "${GENERATED_DIR}")

set(REGISTER_COMPONENTS_SOURCE_HEADER
        "${ENGINE_DIR}/Generated/RegisterComponents.h"
)

if(NOT EXISTS "${REGISTER_COMPONENTS_SOURCE_HEADER}")
    message(FATAL_ERROR
            "No existeix: ${REGISTER_COMPONENTS_SOURCE_HEADER}"
    )
endif()

set_property(DIRECTORY APPEND PROPERTY
        CMAKE_CONFIGURE_DEPENDS
        "${REGISTER_COMPONENTS_SOURCE_HEADER}"
)

file(READ
        "${REGISTER_COMPONENTS_SOURCE_HEADER}"
        REGISTER_HEADER_CONTENT
)

string(REGEX MATCH
        [[std::string[ \t]+LastLoadedWorld[ \t]*=[ \t]*("(\\.|[^"\\])*")[ \t]*;]]
        LAST_LOADED_WORLD_MATCH
        "${REGISTER_HEADER_CONTENT}"
)

if(LAST_LOADED_WORLD_MATCH STREQUAL "")
    message(FATAL_ERROR
            "No s'ha trobat un LastLoadedWorld inicialitzat a ${REGISTER_COMPONENTS_SOURCE_HEADER}"
    )
endif()

set(LAST_LOADED_WORLD_LITERAL "${CMAKE_MATCH_1}")

file(CONFIGURE
        OUTPUT "${GENERATED_HEADER}"
        CONTENT [=[
#pragma once

#include <string>

void RegisterProjectComponents();

inline std::string LastLoadedWorld = @LAST_LOADED_WORLD_LITERAL@;
]=]
        @ONLY
)

add_custom_command(
        OUTPUT "${GENERATED_CPP}"

        COMMAND "${Python3_EXECUTABLE}"
        "${GENERATOR_SCRIPT}"
        "${PROJECT_FILE}"
        "${GENERATED_CPP}"

        DEPENDS
        "${GENERATOR_SCRIPT}"
        "${PROJECT_FILE}"
        ${COMPONENT_HEADERS}

        COMMENT "Generant RegisterComponents.cpp..."
        VERBATIM
)

# --------------------------------------------------
# stb_image
# --------------------------------------------------

set(STB_IMAGE_HEADER
        "${ENGINE_DIR}/ThirdParty/include/Texture/stb_image.h"
)

if(NOT EXISTS "${STB_IMAGE_HEADER}")
    message(FATAL_ERROR
            "No existeix stb_image.h a: ${STB_IMAGE_HEADER}"
    )
endif()

# Only one implementation of stb_image.

set(STB_IMAGE_CPP
        "${GENERATED_DIR}/stb_image_impl.cpp"
        GraphicsEngine_GL/Controllers/Refactor/RefactorEngine.cpp
        GraphicsEngine_GL/Controllers/Refactor/RefactorEngine.h
        GraphicsEngine_GL/Animator/Animator.cpp
        GraphicsEngine_GL/Animator/Animator.h
        GraphicsEngine_GL/Engine/Engine.cpp
        GraphicsEngine_GL/Engine/Engine.h
)

file(WRITE "${STB_IMAGE_CPP}"
        "#define STB_IMAGE_IMPLEMENTATION\n"
        "#include \"ThirdParty/include/Texture/stb_image.h\"\n"
)

# --------------------------------------------------
# Miniaudio
# --------------------------------------------------

set(MINIAUDIO_DIR
        "${ENGINE_DIR}/ThirdParty/include/Audio"
)

set(MINIAUDIO_HEADER
        "${MINIAUDIO_DIR}/miniaudio.h"
)

set(MINIAUDIO_SOURCE
        "${MINIAUDIO_DIR}/miniaudio.c"
)

if(NOT EXISTS "${MINIAUDIO_HEADER}")
    message(FATAL_ERROR
            "No existeix miniaudio.h a: ${MINIAUDIO_HEADER}"
    )
endif()

if(NOT EXISTS "${MINIAUDIO_SOURCE}")
    message(FATAL_ERROR
            "No existeix miniaudio.c a: ${MINIAUDIO_SOURCE}"
    )
endif()

add_library(miniaudio STATIC
        "${MINIAUDIO_SOURCE}"
        "${MINIAUDIO_HEADER}"
)

target_include_directories(miniaudio PUBLIC
        "${MINIAUDIO_DIR}"
)

if(CMAKE_SYSTEM_NAME STREQUAL "Linux")

    find_package(Threads REQUIRED)

    target_link_libraries(miniaudio PUBLIC
            Threads::Threads
            ${CMAKE_DL_LIBS}
            m
    )

endif()

# --------------------------------------------------
# Engine sources
# --------------------------------------------------

file(GLOB_RECURSE SRC_FILES CONFIGURE_DEPENDS
        "${ENGINE_DIR}/*.cpp"
)

# Exclude external dependencies.

list(FILTER SRC_FILES EXCLUDE REGEX "/ThirdParty/")

# Avoid duplicated generated code.

list(FILTER SRC_FILES EXCLUDE REGEX
        "/RegisterComponents\\.cpp$"
)

# Components defined in the projectFile.

list(APPEND SRC_FILES ${COMPONENT_SOURCES})
list(REMOVE_DUPLICATES SRC_FILES)

# --------------------------------------------------
# ImGui
# --------------------------------------------------

set(IMGUI_DIR "${ENGINE_DIR}/ThirdParty/include/imgui")

add_library(imgui STATIC
        "${IMGUI_DIR}/imgui.cpp"
        "${IMGUI_DIR}/imgui_draw.cpp"
        "${IMGUI_DIR}/imgui_widgets.cpp"
        "${IMGUI_DIR}/imgui_tables.cpp"
        "${IMGUI_DIR}/imgui_impl_glfw.cpp"
        "${IMGUI_DIR}/imgui_impl_opengl3.cpp"
)

target_include_directories(imgui PUBLIC
        "${IMGUI_DIR}"
        "${ENGINE_DIR}/ThirdParty/include"
)

target_link_libraries(imgui PUBLIC
        glfw
        OpenGL::GL
        ${CMAKE_DL_LIBS}
)

# --------------------------------------------------
# Executable
# --------------------------------------------------

add_executable(GraphicsEngine_GL

        ${SRC_FILES}

        # OpenGL
        "${ENGINE_DIR}/glad.c"

        # stb_image implementation
        "${STB_IMAGE_CPP}"

        # Generated components
        "${GENERATED_CPP}"
        "${GENERATED_HEADER}"
)

# --------------------------------------------------
# RmlUi OpenGL 3 Backend
# --------------------------------------------------

set(RMLUI_BACKENDS_DIR
        "${RMLUI_DIR}/Backends"
)

set(RMLUI_GL3_SOURCE
        "${RMLUI_BACKENDS_DIR}/RmlUi_Renderer_GL3.cpp"
)

if(NOT EXISTS "${RMLUI_GL3_SOURCE}")
    message(FATAL_ERROR
            "No existeix el renderer GL3: ${RMLUI_GL3_SOURCE}"
    )
endif()

target_sources(GraphicsEngine_GL PRIVATE
        "${RMLUI_GL3_SOURCE}"
)

target_include_directories(GraphicsEngine_GL PRIVATE
        "${RMLUI_BACKENDS_DIR}"
)

target_compile_definitions(GraphicsEngine_GL PRIVATE
        RMLUI_GL3_CUSTOM_LOADER=<glad/glad.h>
)

# --------------------------------------------------
# Include directories
# --------------------------------------------------

target_include_directories(GraphicsEngine_GL BEFORE PRIVATE

        "${CMAKE_CURRENT_BINARY_DIR}"
        "${GENERATED_DIR}"
        "${PROJECT_DIR}"

        ${COMPONENT_INCLUDE_DIRS}

        "${ENGINE_DIR}"
        "${ENGINE_DIR}/Controllers"
        "${ENGINE_DIR}/Controllers/Camera"
        "${ENGINE_DIR}/Controllers/Input"
        "${ENGINE_DIR}/Controllers/OpenGL"
        "${ENGINE_DIR}/Controllers/UI"
        "${ENGINE_DIR}/Controllers/Window"
        "${ENGINE_DIR}/Controllers/Worlds"
        "${ENGINE_DIR}/Controllers/Audio"

        "${ENGINE_DIR}/Audio"
        "${ENGINE_DIR}/Mesh"
        "${ENGINE_DIR}/Parameters"
        "${ENGINE_DIR}/Shader"
        "${ENGINE_DIR}/Texture"
        "${ENGINE_DIR}/ThirdParty/include"

        # Bullet Physics
        "${BULLET_DIR}/src"

        # Assimp (source and generated headers)
        "${ASSIMP_DIR}/include"
        "${CMAKE_CURRENT_BINARY_DIR}/assimp/include"
)

# --------------------------------------------------
# Link libraries
# --------------------------------------------------

target_link_libraries(GraphicsEngine_GL PRIVATE

        # OpenGL
        OpenGL::GL
        glfw
        ${CMAKE_DL_LIBS}

        # Editor
        imgui

        # Audio
        miniaudio

        # Bullet Physics
        BulletDynamics
        BulletCollision
        LinearMath

        # RmlUi
        RmlUi::RmlUi

        # Assimp
        assimp
)

# --------------------------------------------------
# Build information
# --------------------------------------------------

message(STATUS "--------------------------------------")
message(STATUS "GraphicsEngine_GL")
message(STATUS "Platform: ${CMAKE_SYSTEM_NAME}")
message(STATUS "C++ Standard: ${CMAKE_CXX_STANDARD}")
message(STATUS "Miniaudio: ENABLED")
message(STATUS "Bullet Physics: ENABLED")
message(STATUS "RmlUi: ENABLED")
message(STATUS "ImGui: ENABLED")
message(STATUS "Assimp: ENABLED")
message(STATUS "--------------------------------------")
