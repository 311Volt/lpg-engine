cmake_minimum_required(VERSION 3.16)
project(lpg_engine VERSION 0.1.0)

if (NOT DEFINED LPG_ENGINE_MASTER_PROJECT)
    set(LPG_ENGINE_MASTER_PROJECT OFF)
    if (CMAKE_CURRENT_SOURCE_DIR STREQUAL CMAKE_SOURCE_DIR)
        set(LPG_ENGINE_MASTER_PROJECT ON)
    endif ()
endif ()

option(LPG_ENGINE_BUILD_DEMO "Build the demo program" ON)
option(LPG_ENGINE_BUILD_TESTS "Build the tests" ${LPG_ENGINE_MASTER_PROJECT})

# the static dependencies end up inside the lpg_engine shared library
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

add_subdirectory("deps")

# Set after the dependencies, so it does not apply to their sources.
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/LpgCodegen.cmake")

file(GLOB_RECURSE LPG_ENGINE_SOURCES CONFIGURE_DEPENDS "src/*.cpp" "src/*.hpp")
# Shared so that the executable and all plugins see the same type registries.
add_library(lpg_engine SHARED ${LPG_ENGINE_SOURCES})
target_compile_definitions(lpg_engine PRIVATE LPG_ENGINE_BUILDING)
if(MSVC)
    target_compile_options(lpg_engine PUBLIC /wd4251)
elseif(CMAKE_CXX_COMPILER_ID STREQUAL "GNU" AND NOT WIN32)
    # GNU unique symbols would make plugins impossible to unload
    target_compile_options(lpg_engine PUBLIC -fno-gnu-unique)
endif()
target_include_directories(lpg_engine PUBLIC "src")

foreach(dependency ALIA ASSIMP BULLET3 MPH)
    if(NOT LPG_ENGINE_DEP_${dependency}_ENABLE)
        message(FATAL_ERROR "LPG Engine requires ${dependency}; set LPG_ENGINE_DEP_${dependency}_ENABLE=ON")
    endif()
endforeach()

target_link_libraries(lpg_engine
        PUBLIC
            alia
            lpg_engine_dep_bullet3
            lpg_engine_dep_mph
        PRIVATE
            assimp::assimp
            ${CMAKE_DL_LIBS}
)

# the messages in message.hpp are registered by MessageRegistry itself
lpg_generate_reflection(lpg_engine
        BASE_DIR src
        HEADERS "src/lpg/entities/*.hpp" "src/lpg/core/message.hpp" "src/lpg/example_config.hpp"
        NO_REGISTER "src/lpg/core/message.hpp"
)

if(LPG_ENGINE_BUILD_TESTS)
    enable_testing()
    add_subdirectory("tests/codegen")
    add_subdirectory("tests/sample-plugin")
endif ()

if(LPG_ENGINE_BUILD_DEMO)
    add_subdirectory("demo")
endif ()
