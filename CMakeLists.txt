cmake_minimum_required(VERSION 3.29)

project(csv_zte_core_log_lib VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(spdlog REQUIRED)
find_package(yaml-cpp REQUIRED)
option(INGESTION_WITH_ORACLE_OCI "Build Oracle OCI state registry backend" OFF)
option(INGESTION_WITH_POSTGRES_LIBPQ "Build PostgreSQL/GreenPlum libpq state registry backend" OFF)
option(INGESTION_WITH_ODBC "Build ODBC state registry backend for MS SQL Server" OFF)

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

if (INGESTION_WITH_ORACLE_OCI)
    find_path(OCI_INCLUDE_DIR
        NAMES oci.h
        HINTS
            "$ENV{OCI_INCLUDE_DIR}"
            "$ENV{ORACLE_HOME}/rdbms/public"
            "$ENV{ORACLE_HOME}/sdk/include"
            "$ENV{ORACLE_HOME}/include"
    )

    find_library(OCI_LIBRARY
        NAMES clntsh libclntsh
        HINTS
            "$ENV{OCI_LIB_DIR}"
            "$ENV{ORACLE_HOME}/lib"
    )

    if (NOT OCI_INCLUDE_DIR OR NOT OCI_LIBRARY)
        message(FATAL_ERROR "Oracle OCI requested, but oci.h/libclntsh was not found. Set OCI_INCLUDE_DIR and OCI_LIBRARY or ORACLE_HOME.")
    endif()

    target_sources(csv_zte_core_log_lib PRIVATE src/oracle_state_registry.cpp)
    target_include_directories(csv_zte_core_log_lib PRIVATE ${OCI_INCLUDE_DIR})
    target_link_libraries(csv_zte_core_log_lib PUBLIC ${OCI_LIBRARY})
    target_compile_definitions(csv_zte_core_log_lib PUBLIC INGESTION_WITH_ORACLE_OCI=1)
endif()

if (INGESTION_WITH_POSTGRES_LIBPQ)
    find_package(PostgreSQL REQUIRED)

    target_sources(csv_zte_core_log_lib PRIVATE src/postgres_state_registry.cpp)
    target_include_directories(csv_zte_core_log_lib PRIVATE ${PostgreSQL_INCLUDE_DIRS})
    target_link_libraries(csv_zte_core_log_lib PUBLIC ${PostgreSQL_LIBRARIES})
    target_compile_definitions(csv_zte_core_log_lib PUBLIC INGESTION_WITH_POSTGRES_LIBPQ=1)
endif()

if (INGESTION_WITH_ODBC)
    find_package(ODBC REQUIRED)

    target_sources(csv_zte_core_log_lib PRIVATE src/odbc_state_registry.cpp)
    target_include_directories(csv_zte_core_log_lib PRIVATE ${ODBC_INCLUDE_DIRS})
    target_link_libraries(csv_zte_core_log_lib PUBLIC ${ODBC_LIBRARIES})
    target_compile_definitions(csv_zte_core_log_lib PUBLIC INGESTION_WITH_ODBC=1)
endif()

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
