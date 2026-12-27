file(GLOB_RECURSE LPG_ENGINE_DEMO_SOURCES CONFIGURE_DEPENDS "src/*.cpp")


add_executable(lpg_engine_demo ${LPG_ENGINE_DEMO_SOURCES})
target_link_libraries(lpg_engine_demo lpg_engine)
lpg_generate_reflection(lpg_engine_demo BASE_DIR src HEADERS "src/entities/*.hpp")

# alia records the MinGW runtime DLLs in its own directory scope, but the function
# which copies them reads the variable from the caller's.
get_directory_property(alia_mingw_runtime_dlls
    DIRECTORY "${PROJECT_SOURCE_DIR}/deps/alia" DEFINITION alia_mingw_runtime_dlls)
alia_add_runtime_dll_target(lpg_engine_demo_runtime_files lpg_engine alia freetype assimp)
add_dependencies(lpg_engine_demo lpg_engine_demo_runtime_files)

set(demo_data_destination "${CMAKE_CURRENT_BINARY_DIR}")
get_property(multi_config GLOBAL PROPERTY GENERATOR_IS_MULTI_CONFIG)
if(multi_config)
    string(APPEND demo_data_destination "/$<CONFIG>")
endif()

add_custom_command(TARGET lpg_engine_demo POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        ${CMAKE_CURRENT_SOURCE_DIR}/data/ ${demo_data_destination}/data
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        ${PROJECT_SOURCE_DIR}/deps/alia/examples/resources/roboto.ttf ${demo_data_destination}/data
    VERBATIM
)
