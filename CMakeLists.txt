cmake_minimum_required(VERSION 3.21)
project(QuirewiseIr VERSION 0.1.0 LANGUAGES C)

# Quirewise IR: a standalone C11 object/operation graph prototype.  It has no
# dependency on the older Quirewise Types/Core/PDF packages or on any codec.

include(GNUInstallDirs)
include(CMakePackageConfigHelpers)
include(CTest)

option(QUIREWISE_IR_BUILD_SHARED "Build quirewise_ir as a shared library" OFF)
option(QUIREWISE_IR_BUILD_TEXT "Compile the QWIR text codec prototype" ON)
option(QUIREWISE_IR_BUILD_BINARY "Compile the QWB binary codec prototype" ON)
option(QUIREWISE_IR_BUILD_PAGED "Compile the on-demand QWP paged package" ON)
option(QUIREWISE_IR_WARNINGS_AS_ERRORS "Treat compiler warnings as errors" OFF)
option(QUIREWISE_IR_BUILD_EXAMPLES "Build example programs" OFF)

if(QUIREWISE_IR_BUILD_SHARED)
    set(QWIR_LIBRARY_TYPE SHARED)
else()
    set(QWIR_LIBRARY_TYPE STATIC)
endif()

set(QWIR_SOURCES
    src/context.c
    src/registry.c
    src/snapshot.c
    src/transaction.c
    src/validate.c)
if(QUIREWISE_IR_BUILD_TEXT)
    list(APPEND QWIR_SOURCES src/text.c src/text_lexer.c src/text_writer.c)
endif()
if(QUIREWISE_IR_BUILD_BINARY)
    list(APPEND QWIR_SOURCES src/binary.c)
endif()
if(QUIREWISE_IR_BUILD_PAGED)
    list(APPEND QWIR_SOURCES src/paged.c)
endif()

add_library(quirewise_ir ${QWIR_LIBRARY_TYPE} ${QWIR_SOURCES})
add_library(Quirewise::Ir ALIAS quirewise_ir)
set_target_properties(quirewise_ir PROPERTIES
    EXPORT_NAME Ir
    OUTPUT_NAME quirewise_ir
    POSITION_INDEPENDENT_CODE ON
    C_STANDARD 11
    C_STANDARD_REQUIRED ON
    C_EXTENSIONS OFF)
target_compile_features(quirewise_ir PUBLIC c_std_11)
target_include_directories(quirewise_ir
    PUBLIC
        "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>"
        "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>")

if(QUIREWISE_IR_BUILD_SHARED)
    target_compile_definitions(quirewise_ir
        PRIVATE QUIREWISE_IR_EXPORTS
        PUBLIC QUIREWISE_IR_SHARED)
    if(NOT WIN32)
        set_target_properties(quirewise_ir PROPERTIES
            C_VISIBILITY_PRESET hidden
            VISIBILITY_INLINES_HIDDEN ON)
    endif()
endif()

function(qwir_apply_warnings target)
    if(MSVC)
        target_compile_options(${target} PRIVATE /W4)
        if(QUIREWISE_IR_WARNINGS_AS_ERRORS)
            target_compile_options(${target} PRIVATE /WX)
        endif()
    else()
        target_compile_options(${target} PRIVATE
            -Wall -Wextra -Wpedantic -Wshadow
            -Wstrict-prototypes -Wmissing-prototypes)
        if(QUIREWISE_IR_WARNINGS_AS_ERRORS)
            target_compile_options(${target} PRIVATE -Werror)
        endif()
    endif()
endfunction()

# The core is held to strict conversion diagnostics.  Codec prototypes and
# tests use the same warning set without conversion noise for portability.
if(NOT MSVC)
    target_compile_options(quirewise_ir PRIVATE -Wconversion -Wsign-conversion)
endif()
qwir_apply_warnings(quirewise_ir)

install(TARGETS quirewise_ir EXPORT QuirewiseIrTargets
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
    INCLUDES DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
install(FILES include/quirewise/ir/ir.h DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/quirewise/ir)
if(QUIREWISE_IR_BUILD_TEXT)
    install(FILES include/quirewise/ir/text.h DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/quirewise/ir)
endif()
if(QUIREWISE_IR_BUILD_BINARY)
    install(FILES include/quirewise/ir/binary.h DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/quirewise/ir)
endif()
if(QUIREWISE_IR_BUILD_PAGED)
    install(FILES include/quirewise/ir/paged.h DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/quirewise/ir)
endif()
install(EXPORT QuirewiseIrTargets
    NAMESPACE Quirewise::
    FILE QuirewiseIrTargets.cmake
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/QuirewiseIr)

configure_package_config_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/QuirewiseIrConfig.cmake.in"
    "${CMAKE_CURRENT_BINARY_DIR}/QuirewiseIrConfig.cmake"
    INSTALL_DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/QuirewiseIr)
write_basic_package_version_file(
    "${CMAKE_CURRENT_BINARY_DIR}/QuirewiseIrConfigVersion.cmake"
    VERSION ${PROJECT_VERSION}
    COMPATIBILITY SameMajorVersion)
install(FILES
    "${CMAKE_CURRENT_BINARY_DIR}/QuirewiseIrConfig.cmake"
    "${CMAKE_CURRENT_BINARY_DIR}/QuirewiseIrConfigVersion.cmake"
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/QuirewiseIr)

if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/README.md")
    install(FILES README.md CHANGELOG.md VERSION LICENSE
        DESTINATION ${CMAKE_INSTALL_DATAROOTDIR}/doc/quirewise-ir)
endif()
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/docs")
    install(DIRECTORY docs/ DESTINATION ${CMAKE_INSTALL_DATAROOTDIR}/doc/quirewise-ir)
endif()

if(BUILD_TESTING)
    function(qwir_test name source)
        add_executable(${name} ${source})
        target_compile_features(${name} PRIVATE c_std_11)
        target_link_libraries(${name} PRIVATE Quirewise::Ir)
        qwir_apply_warnings(${name})
        add_test(NAME ${name} COMMAND ${name})
    endfunction()

    qwir_test(quirewise_ir_core_test tests/core_test.c)
    qwir_test(quirewise_ir_transaction_test tests/transaction_test.c)
    qwir_test(quirewise_ir_memory_test tests/memory_test.c)
    if(QUIREWISE_IR_BUILD_TEXT)
        qwir_test(quirewise_ir_text_test tests/text_test.c)
    endif()
    if(QUIREWISE_IR_BUILD_BINARY)
        qwir_test(quirewise_ir_binary_test tests/binary_test.c)
    endif()
    if(QUIREWISE_IR_BUILD_TEXT AND QUIREWISE_IR_BUILD_BINARY)
        qwir_test(quirewise_ir_interchange_test tests/interchange_test.c)
        qwir_test(quirewise_ir_io_memory_test tests/io_memory_test.c)
        qwir_test(quirewise_ir_vector_test tests/vector_test.c)
        set_tests_properties(quirewise_ir_vector_test PROPERTIES
            WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/tests/vectors")
    endif()
    if(QUIREWISE_IR_BUILD_PAGED)
        qwir_test(quirewise_ir_paged_test tests/paged_test.c)
    endif()

    include(CheckLanguage)
    check_language(CXX)
    if(CMAKE_CXX_COMPILER)
        enable_language(CXX)
        add_executable(quirewise_ir_cpp_test tests/cpp_test.cpp)
        target_compile_features(quirewise_ir_cpp_test PRIVATE cxx_std_11)
        target_link_libraries(quirewise_ir_cpp_test PRIVATE Quirewise::Ir)
        add_test(NAME quirewise_ir_cpp_test COMMAND quirewise_ir_cpp_test)
    endif()

    if(CMAKE_CXX_COMPILER)
        if(CMAKE_BUILD_TYPE)
            set(QWIR_CTEST_BUILD_TYPE "${CMAKE_BUILD_TYPE}")
        else()
            set(QWIR_CTEST_BUILD_TYPE "Debug")
        endif()
        add_test(NAME quirewise_ir_install_consumer
            COMMAND ${CMAKE_COMMAND}
                "-DQUIREWISE_IR_SOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}"
                "-DQUIREWISE_IR_BINARY_DIR=${CMAKE_CURRENT_BINARY_DIR}"
                "-DQUIREWISE_IR_BUILD_TYPE=${QWIR_CTEST_BUILD_TYPE}"
                "-DQUIREWISE_IR_GENERATOR=${CMAKE_GENERATOR}"
                "-DQUIREWISE_IR_C_COMPILER=${CMAKE_C_COMPILER}"
                "-DQUIREWISE_IR_CXX_COMPILER=${CMAKE_CXX_COMPILER}"
                "-DQUIREWISE_IR_EXPECT_TEXT=${QUIREWISE_IR_BUILD_TEXT}"
                "-DQUIREWISE_IR_EXPECT_BINARY=${QUIREWISE_IR_BUILD_BINARY}"
                "-DQUIREWISE_IR_EXPECT_SHARED=${QUIREWISE_IR_BUILD_SHARED}"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/install_consumer.cmake")
        set_tests_properties(quirewise_ir_install_consumer PROPERTIES RUN_SERIAL TRUE)
    endif()
endif()

if(QUIREWISE_IR_BUILD_EXAMPLES)
    add_executable(quirewise_ir_quickstart examples/quickstart.c)
    target_link_libraries(quirewise_ir_quickstart PRIVATE Quirewise::Ir)
    target_compile_features(quirewise_ir_quickstart PRIVATE c_std_11)
    qwir_apply_warnings(quirewise_ir_quickstart)
    if(QUIREWISE_IR_BUILD_TEXT AND QUIREWISE_IR_BUILD_BINARY)
        add_executable(quirewise_ir_text_to_binary examples/text_to_binary.c)
        target_link_libraries(quirewise_ir_text_to_binary PRIVATE Quirewise::Ir)
        target_compile_features(quirewise_ir_text_to_binary PRIVATE c_std_11)
        qwir_apply_warnings(quirewise_ir_text_to_binary)
    endif()
endif()
