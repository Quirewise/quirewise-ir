cmake_minimum_required(VERSION 3.21)
project(QuirewiseIrExternalConsumer LANGUAGES C CXX)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)
set(CMAKE_CXX_STANDARD 11)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(QuirewiseIr CONFIG REQUIRED)

add_executable(consumer_c consumer.c)
target_link_libraries(consumer_c PRIVATE Quirewise::Ir)
target_compile_features(consumer_c PRIVATE c_std_11)

add_executable(consumer_cpp consumer.cpp)
target_link_libraries(consumer_cpp PRIVATE Quirewise::Ir)
target_compile_features(consumer_cpp PRIVATE cxx_std_11)

if(QUIREWISE_IR_PREFIX)
    if(EXISTS "${QUIREWISE_IR_PREFIX}/include/quirewise/ir/text.h")
        target_compile_definitions(consumer_c PRIVATE QWIR_INSTALLED_TEXT=1)
        target_compile_definitions(consumer_cpp PRIVATE QWIR_INSTALLED_TEXT=1)
    endif()
    if(EXISTS "${QUIREWISE_IR_PREFIX}/include/quirewise/ir/binary.h")
        target_compile_definitions(consumer_c PRIVATE QWIR_INSTALLED_BINARY=1)
        target_compile_definitions(consumer_cpp PRIVATE QWIR_INSTALLED_BINARY=1)
    endif()
endif()
