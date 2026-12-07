cmake_minimum_required(VERSION 3.24)

project(winssh VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(WINSSH_BUILD_APP "Build the Qt 6 desktop application" ON)
option(WINSSH_BUILD_TESTS "Build unit tests" ON)

if(MSVC)
    add_compile_options(/W4 /permissive- /utf-8)
    add_compile_definitions(NOMINMAX WIN32_LEAN_AND_MEAN UNICODE _UNICODE)
else()
    add_compile_options(-Wall -Wextra -Wpedantic)
endif()

add_subdirectory(core)

if(WINSSH_BUILD_APP)
    add_subdirectory(app)
endif()

if(WINSSH_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()
