# Runs tools/codegen/lpg_codegen.py, which generates the reflection metadata of annotated types.
#
#   lpg_generate_reflection(<target> BASE_DIR <dir> HEADERS <glob>... [NO_REGISTER <glob>...])
#
# For each header, <header path relative to BASE_DIR>.gen.hpp is generated, and
# lpg_generated/<target>.types.hpp includes all of them and defines lpg::generated::register_<target>().
#
# To regenerate on every change while editing, run the generator with --watch <build directory>. That is
# deliberately not a build target: a running ninja would keep the directory from being configured.

include_guard(GLOBAL)

if(POLICY CMP0116) # paths in depfiles
    cmake_policy(SET CMP0116 NEW)
endif()

get_filename_component(lpg_codegen_script "${CMAKE_CURRENT_LIST_DIR}/../tools/codegen/lpg_codegen.py" ABSOLUTE)
set(LPG_CODEGEN_SCRIPT "${lpg_codegen_script}" CACHE INTERNAL "")

get_filename_component(lpg_compiler_dir "${CMAKE_CXX_COMPILER}" DIRECTORY)
find_program(LPG_UV uv DOC "runs the code generator")
find_program(LPG_CLANG clang HINTS "${lpg_compiler_dir}" DOC "locates clang's builtin headers")
find_file(LPG_LIBCLANG NAMES libclang.dll libclang.so libclang.dylib
    HINTS "${lpg_compiler_dir}" "${lpg_compiler_dir}/../lib"
    DOC "libclang used by the code generator; must be LLVM 19")
if(NOT LPG_UV OR NOT LPG_CLANG OR NOT LPG_LIBCLANG)
    message(FATAL_ERROR "The code generator needs uv, clang and libclang: "
        "set LPG_UV, LPG_CLANG and LPG_LIBCLANG")
endif()
execute_process(COMMAND "${LPG_CLANG}" -print-resource-dir
    OUTPUT_VARIABLE lpg_resource_dir OUTPUT_STRIP_TRAILING_WHITESPACE COMMAND_ERROR_IS_FATAL ANY)
set(LPG_CLANG_RESOURCE_DIR "${lpg_resource_dir}" CACHE INTERNAL "")

# The list of targets for --watch. It is written once all directories have been processed.
add_library(lpg_codegen_targets INTERFACE)
file(GENERATE OUTPUT "${CMAKE_BINARY_DIR}/CMakeFiles/lpg_codegen/targets.txt"
    CONTENT "$<JOIN:$<TARGET_PROPERTY:lpg_codegen_targets,LPG_ARGS_FILES>,\n>\n")
message(STATUS "To regenerate reflection metadata while editing: "
    "uv run --script ${LPG_CODEGEN_SCRIPT} --watch ${CMAKE_BINARY_DIR}")

function(lpg_generate_reflection target)
    cmake_parse_arguments(PARSE_ARGV 1 ARG "" "BASE_DIR" "HEADERS;NO_REGISTER")
    get_filename_component(base_dir "${ARG_BASE_DIR}" ABSOLUTE)
    set(out_dir "${CMAKE_CURRENT_BINARY_DIR}/lpg_generated/${target}")
    # not beside the output: only configuring recreates the arguments, so deleting the output must keep them
    set(work_dir "${CMAKE_CURRENT_BINARY_DIR}/CMakeFiles/lpg_codegen")
    set(args_file "${work_dir}/${target}.args")
    set(depfile "${work_dir}/${target}.d")
    set(index "${out_dir}/lpg_generated/${target}.types.hpp")

    set(standard 23)
    if(CMAKE_CXX_STANDARD)
        set(standard "${CMAKE_CXX_STANDARD}")
    endif()

    set(content "--name=${target}\n--base-dir=${base_dir}\n--out-dir=${out_dir}\n")
    string(APPEND content "--compiler=${CMAKE_CXX_COMPILER}\n--std=c++${standard}\n")
    string(APPEND content "--libclang=${LPG_LIBCLANG}\n--resource-dir=${LPG_CLANG_RESOURCE_DIR}\n")

    set(header_globs "")
    foreach(pattern IN LISTS ARG_HEADERS)
        get_filename_component(pattern "${pattern}" ABSOLUTE)
        list(APPEND header_globs "${pattern}")
        string(APPEND content "--header=${pattern}\n")
    endforeach()
    foreach(pattern IN LISTS ARG_NO_REGISTER)
        get_filename_component(pattern "${pattern}" ABSOLUTE)
        string(APPEND content "--no-register=${pattern}\n")
    endforeach()

    # the include directories and definitions of the target, including inherited ones
    set(includes "$<TARGET_PROPERTY:${target},INCLUDE_DIRECTORIES>")
    set(definitions "$<TARGET_PROPERTY:${target},COMPILE_DEFINITIONS>")
    string(APPEND content "$<$<BOOL:${includes}>:--flag=-I$<JOIN:${includes},\n--flag=-I>\n>")
    string(APPEND content "$<$<BOOL:${definitions}>:--flag=-D$<JOIN:${definitions},\n--flag=-D>\n>")
    file(GENERATE OUTPUT "${args_file}" CONTENT "${content}")
    set_property(TARGET lpg_codegen_targets APPEND PROPERTY LPG_ARGS_FILES "${args_file}")

    # The outputs must be known now, so there is one per header, not one per type.
    file(GLOB headers CONFIGURE_DEPENDS ${header_globs})
    set(outputs "${index}")
    foreach(header IN LISTS headers)
        file(RELATIVE_PATH relative "${base_dir}" "${header}")
        string(REGEX REPLACE "\\.[^./]*$" ".gen.hpp" relative "${relative}")
        list(APPEND outputs "${out_dir}/${relative}")
    endforeach()

    target_include_directories(${target} PUBLIC
        "$<BUILD_INTERFACE:${out_dir}>"
        "$<BUILD_INTERFACE:${base_dir}>")

    set(command "${LPG_UV}" run --quiet --script "${LPG_CODEGEN_SCRIPT}" "@${args_file}")
    add_custom_command(
        OUTPUT ${outputs}
        COMMAND ${command} "--depfile=${depfile}"
        DEPENDS ${headers} "${LPG_CODEGEN_SCRIPT}" "${args_file}"
        DEPFILE "${depfile}"
        COMMENT "Generating reflection metadata for ${target}"
        VERBATIM)
    target_sources(${target} PRIVATE ${outputs})
endfunction()
