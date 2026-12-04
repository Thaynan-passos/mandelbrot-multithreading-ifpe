cmake_minimum_required(VERSION 3.16)

project(mandelbrot_multithreading_ifpe
    VERSION 1.0.0
    DESCRIPTION "Analise comparativa de desempenho entre execucao sequencial e multithreading no conjunto de Mandelbrot"
    LANGUAGES CXX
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

add_executable(mandelbrot
    src/mandelbrot.cpp
    src/mandelbrot.hpp
    src/image_export.hpp
)

target_include_directories(mandelbrot PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
)

target_link_libraries(mandelbrot
    PRIVATE
        Threads::Threads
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
)

target_include_directories(mandelbrot_tests PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
)

target_link_libraries(mandelbrot_tests
    PRIVATE
        Threads::Threads
)

if(MSVC)
    target_compile_options(mandelbrot_tests PRIVATE /W4)
else()
    target_compile_options(mandelbrot_tests PRIVATE -Wall -Wextra -Wpedantic)
endif()

add_test(NAME mandelbrot_unit_tests COMMAND mandelbrot_tests)
