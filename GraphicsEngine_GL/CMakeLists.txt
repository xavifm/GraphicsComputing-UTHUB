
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

set(STB_IMAGE_CPP
        "${GENERATED_DIR}/stb_image_impl.cpp"
)

file(MAKE_DIRECTORY "${GENERATED_DIR}")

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
# Engine Mode (PLAY / EDITOR)
# --------------------------------------------------

option(GE_PLAY "Build game" OFF)

if(GE_PLAY)

    target_compile_definitions(GraphicsEngine_GL PRIVATE GE_PLAY_BUILD=1)

    message(STATUS "Engine Mode: PLAY_MODE")

else()

    target_compile_definitions(GraphicsEngine_GL PRIVATE GE_PLAY_BUILD=0)

    message(STATUS "Engine Mode: EDITOR_MODE")

endif()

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

# Linux distribution. Editor never looks for packaging tools or assets.
if(GE_PLAY AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
    option(GE_AUTO_PACKAGE "Package the game after linking Play" ON)
    set(GE_EDITOR_DIR "${PROJECT_DIR}/cmake-build-editor" CACHE PATH
        "Directory containing the editor's runtime resources")
    set(GE_PLAY_FILES "Assets;fragment.glsl;vertex.glsl;Lato-Regular.ttf;forest_nature_set_all_in.obj;testScene.sav"
        CACHE STRING "Game resources relative to GE_EDITOR_DIR")
    if("${GE_PLAY_FILES}" STREQUAL "")
        message(FATAL_ERROR "GE_PLAY_FILES és buit")
    endif()
    find_program(LINUXDEPLOY NAMES linuxdeploy linuxdeploy-x86_64.AppImage
                 linuxdeploy-aarch64.AppImage HINTS "${PROJECT_DIR}/tools")
    set(GE_PACKER "${PROJECT_DIR}/package_game.py")
    set(GE_IMAGE "${CMAKE_CURRENT_BINARY_DIR}/GraphicsEngine_GL.AppImage")
    set(GE_COMMAND "${Python3_EXECUTABLE}" "${GE_PACKER}"
        "${GE_EDITOR_DIR}" "$<TARGET_FILE:GraphicsEngine_GL>"
        "${LINUXDEPLOY}" "${CMAKE_CURRENT_BINARY_DIR}" ${GE_PLAY_FILES})

    add_custom_target(PreparePlayAssets
        COMMAND "${Python3_EXECUTABLE}" "${GE_PACKER}" --stage
            "${GE_EDITOR_DIR}" "${CMAKE_CURRENT_BINARY_DIR}" ${GE_PLAY_FILES}
        COMMENT "Preparant recursos per executar Play a CLion"
        VERBATIM)
    add_dependencies(GraphicsEngine_GL PreparePlayAssets)

    add_custom_target(CheckPlayAssets
        COMMAND "${Python3_EXECUTABLE}" "${GE_PACKER}" --check
            "${GE_EDITOR_DIR}" ${GE_PLAY_FILES}
        VERBATIM USES_TERMINAL)

    # Explicit rebuild also works if only data changed or the image was deleted.
    add_custom_target(PlayPackage
        COMMAND ${GE_COMMAND}
        DEPENDS GraphicsEngine_GL
        COMMENT "Empaquetant GraphicsEngine_GL.AppImage"
        VERBATIM USES_TERMINAL)

    set(GE_READY TRUE)
    if(NOT LINUXDEPLOY OR NOT EXISTS "${LINUXDEPLOY}")
        set(GE_READY FALSE)
        message(WARNING "Cal linuxdeploy per crear l'AppImage. Defineix -DLINUXDEPLOY=/ruta/absoluta/linuxdeploy")
    endif()
    foreach(item IN LISTS GE_PLAY_FILES)
        if(NOT EXISTS "${GE_EDITOR_DIR}/${item}")
            set(GE_READY FALSE)
            message(WARNING "Falta el recurs ${item}. Revisa GE_PLAY_FILES.")
        endif()
    endforeach()
    if(GE_AUTO_PACKAGE AND GE_READY)
        # With Makefiles/Ninja, refresh the package even on asset-only edits.
        set(GE_INPUTS "${GE_PACKER}" "${LINUXDEPLOY}")
        foreach(item IN LISTS GE_PLAY_FILES)
            if(IS_DIRECTORY "${GE_EDITOR_DIR}/${item}")
                file(GLOB_RECURSE files CONFIGURE_DEPENDS "${GE_EDITOR_DIR}/${item}/*")
                list(APPEND GE_INPUTS ${files})
            else()
                list(APPEND GE_INPUTS "${GE_EDITOR_DIR}/${item}")
            endif()
        endforeach()
        list(REMOVE_DUPLICATES GE_INPUTS)
        list(SORT GE_INPUTS)
        set(GE_MANIFEST "${GENERATED_DIR}/package-inputs.txt")
        file(CONFIGURE OUTPUT "${GE_MANIFEST}" CONTENT "@GE_INPUTS@\n@GE_PLAY_FILES@\n" @ONLY)
        set_property(TARGET GraphicsEngine_GL APPEND PROPERTY LINK_DEPENDS
            "${GE_MANIFEST}" ${GE_INPUTS})
        add_custom_command(TARGET GraphicsEngine_GL POST_BUILD
            COMMAND ${GE_COMMAND}
            COMMENT "Creant ${GE_IMAGE}"
            VERBATIM)
        message(STATUS "Play: AppImage després de l'enllaç")
    else()
        message(STATUS "Play: només binari automàtic. PlayPackage disponible manualment.")
    endif()
endif()
