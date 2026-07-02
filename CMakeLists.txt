cmake_minimum_required(VERSION 3.29)

project(csv_zte_core_log_lib VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(spdlog REQUIRED)
find_package(yaml-cpp REQUIRED)

if (TARGET yaml-cpp::yaml-cpp)
    set(YAML_CPP_TARGET yaml-cpp::yaml-cpp)
else()
    set(YAML_CPP_TARGET yaml-cpp)
endif()

add_library(csv_zte_core_log_lib
    src/config.cpp
    src/state_registry.cpp
    src/ingestion_service.cpp
    src/logger.cpp
    src/catalog_path_resolver.cpp
    src/file_processor.cpp
)

target_include_directories(csv_zte_core_log_lib PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>
)

target_link_libraries(csv_zte_core_log_lib PUBLIC
    spdlog::spdlog
    ${YAML_CPP_TARGET}
)

target_compile_features(csv_zte_core_log_lib PUBLIC cxx_std_20)

if (MSVC)
    target_compile_options(csv_zte_core_log_lib PRIVATE /W4 /permissive-)
else()
    target_compile_options(csv_zte_core_log_lib PRIVATE -Wall -Wextra -pedantic)
endif()

if (CMAKE_CXX_COMPILER_ID STREQUAL "GNU" AND CMAKE_CXX_COMPILER_VERSION VERSION_LESS 9)
    target_link_libraries(csv_zte_core_log_lib PUBLIC stdc++fs)
endif()

add_executable(example_run src/main.cpp)
target_link_libraries(example_run PRIVATE csv_zte_core_log_lib)
