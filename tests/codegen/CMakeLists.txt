add_executable(lpg_codegen_test smoke.cpp)
target_link_libraries(lpg_codegen_test PRIVATE lpg_engine)
# registers its own types the way a game or a plugin would
lpg_generate_reflection(lpg_codegen_test BASE_DIR "${CMAKE_CURRENT_SOURCE_DIR}" HEADERS "*.hpp")

# as in demo/CMakeLists.txt
get_directory_property(alia_mingw_runtime_dlls
    DIRECTORY "${PROJECT_SOURCE_DIR}/deps/alia" DEFINITION alia_mingw_runtime_dlls)
alia_add_runtime_dll_target(lpg_codegen_test_runtime_files lpg_engine alia freetype assimp)
add_dependencies(lpg_codegen_test lpg_codegen_test_runtime_files)

add_test(NAME codegen_smoke COMMAND lpg_codegen_test)
