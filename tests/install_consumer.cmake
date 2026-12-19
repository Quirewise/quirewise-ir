# Runs as a CTest script: installs the just-built package into a fresh prefix,
# builds two external consumers against that prefix, runs them and checks
# that no legacy Quirewise libraries are pulled into the installation.

foreach(required_var
        QUIREWISE_IR_SOURCE_DIR
        QUIREWISE_IR_BINARY_DIR
        QUIREWISE_IR_BUILD_TYPE
        QUIREWISE_IR_GENERATOR)
    if(NOT DEFINED ${required_var} OR "${${required_var}}" STREQUAL "")
        message(FATAL_ERROR "install_consumer.cmake: ${required_var} is required")
    endif()
endforeach()

function(qwir_run_checked)
    execute_process(
        COMMAND ${ARGN}
        RESULT_VARIABLE run_result
        OUTPUT_VARIABLE run_output
        ERROR_VARIABLE run_error)
    if(NOT run_result EQUAL 0)
        message(FATAL_ERROR "command failed (${run_result}): ${ARGN}\n${run_output}\n${run_error}")
    endif()
endfunction()

set(prefix "${QUIREWISE_IR_BINARY_DIR}/install-consumer/prefix")
set(consumer_build "${QUIREWISE_IR_BINARY_DIR}/install-consumer/build")
set(consumer_source "${QUIREWISE_IR_SOURCE_DIR}/tests/install")
file(REMOVE_RECURSE "${prefix}" "${consumer_build}")

set(install_command "${CMAKE_COMMAND}" --install "${QUIREWISE_IR_BINARY_DIR}" --prefix "${prefix}"
    --config "${QUIREWISE_IR_BUILD_TYPE}")
qwir_run_checked(${install_command})

if(NOT EXISTS "${prefix}/include/quirewise/ir/ir.h")
    message(FATAL_ERROR "installed core header is missing")
endif()
if(NOT EXISTS "${prefix}/include/quirewise/ir/text.h" AND QUIREWISE_IR_EXPECT_TEXT STREQUAL "ON")
    message(FATAL_ERROR "installed text codec header is missing")
endif()
if(EXISTS "${prefix}/include/quirewise/ir/text.h" AND QUIREWISE_IR_EXPECT_TEXT STREQUAL "OFF")
    message(FATAL_ERROR "disabled text codec header was installed")
endif()
if(NOT EXISTS "${prefix}/include/quirewise/ir/binary.h" AND QUIREWISE_IR_EXPECT_BINARY STREQUAL "ON")
    message(FATAL_ERROR "installed binary codec header is missing")
endif()
if(EXISTS "${prefix}/include/quirewise/ir/binary.h" AND QUIREWISE_IR_EXPECT_BINARY STREQUAL "OFF")
    message(FATAL_ERROR "disabled binary codec header was installed")
endif()
if(NOT EXISTS "${prefix}/lib/cmake/QuirewiseIr/QuirewiseIrConfig.cmake" AND
   NOT EXISTS "${prefix}/lib64/cmake/QuirewiseIr/QuirewiseIrConfig.cmake")
    message(FATAL_ERROR "installed CMake package config is missing")
endif()

file(GLOB_RECURSE installed_files "${prefix}/*")
set(found_library FALSE)
foreach(installed_file ${installed_files})
    get_filename_component(installed_name "${installed_file}" NAME)
    if(installed_name MATCHES "quirewise_ir")
        set(found_library TRUE)
    endif()
    if(installed_name MATCHES "^(lib)?quirewise_(types|core|pdf)")
        message(FATAL_ERROR "legacy Quirewise library leaked into IR installation: ${installed_file}")
    endif()
endforeach()
if(NOT found_library)
    message(FATAL_ERROR "installed quirewise_ir library is missing")
endif()

set(configure_command
    "${CMAKE_COMMAND}"
    -S "${consumer_source}"
    -B "${consumer_build}"
    -G "${QUIREWISE_IR_GENERATOR}"
    "-DCMAKE_BUILD_TYPE=${QUIREWISE_IR_BUILD_TYPE}"
    "-DCMAKE_PREFIX_PATH=${prefix}"
    "-DQUIREWISE_IR_PREFIX=${prefix}")
if(QUIREWISE_IR_C_COMPILER)
    list(APPEND configure_command "-DCMAKE_C_COMPILER=${QUIREWISE_IR_C_COMPILER}")
endif()
if(QUIREWISE_IR_CXX_COMPILER)
    list(APPEND configure_command "-DCMAKE_CXX_COMPILER=${QUIREWISE_IR_CXX_COMPILER}")
endif()
qwir_run_checked(${configure_command})
qwir_run_checked("${CMAKE_COMMAND}" --build "${consumer_build}" --config "${QUIREWISE_IR_BUILD_TYPE}")

find_program(consumer_c_exe NAMES consumer_c
    PATHS "${consumer_build}" "${consumer_build}/${QUIREWISE_IR_BUILD_TYPE}"
    NO_DEFAULT_PATH)
find_program(consumer_cpp_exe NAMES consumer_cpp
    PATHS "${consumer_build}" "${consumer_build}/${QUIREWISE_IR_BUILD_TYPE}"
    NO_DEFAULT_PATH)
if(NOT consumer_c_exe OR NOT consumer_cpp_exe)
    message(FATAL_ERROR "external consumer binaries were not produced")
endif()

# Windows loads DLLs from the executable directory, so copy the installed DLL
# beside each consumer instead of relying on a shell-specific PATH separator.
if(WIN32)
    file(GLOB installed_dlls "${prefix}/bin/*.dll")
    foreach(dll ${installed_dlls})
        foreach(exe "${consumer_c_exe}" "${consumer_cpp_exe}")
            get_filename_component(exe_dir "${exe}" DIRECTORY)
            file(COPY "${dll}" DESTINATION "${exe_dir}")
        endforeach()
    endforeach()
endif()
if(UNIX AND NOT APPLE AND QUIREWISE_IR_EXPECT_SHARED STREQUAL "ON")
    set(ENV{LD_LIBRARY_PATH} "${prefix}/lib:${prefix}/lib64:$ENV{LD_LIBRARY_PATH}")
endif()

execute_process(
    COMMAND "${consumer_c_exe}"
    RESULT_VARIABLE c_result
    OUTPUT_VARIABLE c_output
    ERROR_VARIABLE c_error
    OUTPUT_STRIP_TRAILING_WHITESPACE)
if(NOT c_result EQUAL 0)
    message(FATAL_ERROR "C consumer failed (${c_result}): ${c_output}\n${c_error}")
endif()
if(NOT c_output STREQUAL "consumer-c: ok ir 0.1.0 revision 2 objects 1")
    message(FATAL_ERROR "unexpected C consumer output: ${c_output}")
endif()

execute_process(
    COMMAND "${consumer_cpp_exe}"
    RESULT_VARIABLE cpp_result
    OUTPUT_VARIABLE cpp_output
    ERROR_VARIABLE cpp_error
    OUTPUT_STRIP_TRAILING_WHITESPACE)
if(NOT cpp_result EQUAL 0)
    message(FATAL_ERROR "C++ consumer failed (${cpp_result}): ${cpp_output}\n${cpp_error}")
endif()
if(NOT cpp_output STREQUAL "consumer-cpp: ok ir 0.1.0")
    message(FATAL_ERROR "unexpected C++ consumer output: ${cpp_output}")
endif()
message(STATUS "installed package consumers passed from ${prefix}")
