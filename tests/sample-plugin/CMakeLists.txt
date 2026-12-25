# A plugin with types of its own, built the way a plugin outside the engine would be.
add_library(sample_plugin MODULE plugin.cpp)
target_link_libraries(sample_plugin PRIVATE lpg_engine)
lpg_generate_reflection(sample_plugin BASE_DIR "${CMAKE_CURRENT_SOURCE_DIR}" HEADERS "sample/*.hpp")

add_executable(lpg_plugin_test host.cpp)
target_link_libraries(lpg_plugin_test PRIVATE lpg_engine)
# The host does not link the plugin; it only shares the declarations of its types. It has to see them with the
# same definitions, or the two would disagree about their layout.
target_include_directories(lpg_plugin_test PRIVATE "$<TARGET_PROPERTY:sample_plugin,INCLUDE_DIRECTORIES>")
target_compile_definitions(lpg_plugin_test PRIVATE "$<TARGET_PROPERTY:sample_plugin,COMPILE_DEFINITIONS>")
add_dependencies(lpg_plugin_test sample_plugin)

# as in demo/CMakeLists.txt
get_directory_property(alia_mingw_runtime_dlls
    DIRECTORY "${PROJECT_SOURCE_DIR}/deps/alia" DEFINITION alia_mingw_runtime_dlls)
alia_add_runtime_dll_target(lpg_plugin_test_runtime_files lpg_engine alia freetype assimp)
add_dependencies(lpg_plugin_test lpg_plugin_test_runtime_files)

add_test(NAME sample_plugin COMMAND lpg_plugin_test "$<TARGET_FILE:sample_plugin>")
