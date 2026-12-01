cmake_minimum_required(VERSION 3.16)

project(mandelbrot_multithreading_ifpe
    VERSION 1.0.0
    DESCRIPTION "Analise comparativa de desempenho entre execucao sequencial e multithreading no conjunto de Mandelbrot"
    LANGUAGES C CXX
)

# Define Release como padrao para geradores single-config caso nao informado,
# garantindo otimizacoes adequadas para o benchmark.
if(NOT CMAKE_CONFIGURATION_TYPES AND NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Tipo de build (Debug, Release, RelWithDebInfo, MinSizeRel)" FORCE)
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(Threads REQUIRED)
find_package(SQLite3 QUIET)

if(SQLite3_FOUND)
    if(TARGET SQLite3::SQLite3)
        set(MANDELBROT_SQLITE_TARGET SQLite3::SQLite3)
    else()
        set(MANDELBROT_SQLITE_TARGET SQLite::SQLite3)
    endif()
else()
    message(STATUS "SQLite3 nao encontrado no sistema; baixando amalgamacao oficial via FetchContent.")
    include(FetchContent)
    set(_sqlite_tls_args TLS_VERIFY TRUE)
    if(DEFINED CMAKE_TLS_CAINFO AND NOT "${CMAKE_TLS_CAINFO}" STREQUAL "")
        list(APPEND _sqlite_tls_args TLS_CAINFO "${CMAKE_TLS_CAINFO}")
    endif()
    FetchContent_Declare(
        sqlite3_amalgamation
        URL https://www.sqlite.org/2026/sqlite-amalgamation-3540100.zip
        URL_HASH SHA3_256=92281c86e2957f9b9305890f9ac04204caa7b677cc868dc326d942689df28e30
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE
        ${_sqlite_tls_args}
    )
    FetchContent_MakeAvailable(sqlite3_amalgamation)

    add_library(sqlite3_embedded STATIC
        "${sqlite3_amalgamation_SOURCE_DIR}/sqlite3.c"
    )
    target_include_directories(sqlite3_embedded SYSTEM PUBLIC
        "${sqlite3_amalgamation_SOURCE_DIR}"
    )
    target_compile_definitions(sqlite3_embedded PRIVATE
        SQLITE_THREADSAFE=1
        SQLITE_OMIT_LOAD_EXTENSION=1
    )
    target_link_libraries(sqlite3_embedded PRIVATE Threads::Threads)

    add_library(SQLite3::SQLite3 ALIAS sqlite3_embedded)
    set(MANDELBROT_SQLITE_TARGET SQLite3::SQLite3)
endif()

add_executable(mandelbrot
    src/mandelbrot.cpp
    src/mandelbrot.hpp
    src/image_export.hpp
    src/database.hpp
)

target_link_libraries(mandelbrot
    PRIVATE
        Threads::Threads
        ${MANDELBROT_SQLITE_TARGET}
)

if(MSVC)
    target_compile_options(mandelbrot PRIVATE /W4)
else()
    target_compile_options(mandelbrot PRIVATE -Wall -Wextra -Wpedantic)
endif()

enable_testing()

add_executable(mandelbrot_tests
    tests/mandelbrot_tests.cpp
    src/mandelbrot.hpp
    src/image_export.hpp
    src/database.hpp
)

target_include_directories(mandelbrot_tests PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
)

target_link_libraries(mandelbrot_tests
    PRIVATE
        Threads::Threads
        ${MANDELBROT_SQLITE_TARGET}
)

if(MSVC)
    target_compile_options(mandelbrot_tests PRIVATE /W4)
else()
    target_compile_options(mandelbrot_tests PRIVATE -Wall -Wextra -Wpedantic)
endif()

add_test(NAME mandelbrot_unit_tests COMMAND mandelbrot_tests)
