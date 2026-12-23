cmake_minimum_required(VERSION 3.20)
project(ActivityTrackerNativeCore LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_library(activity_core
    core/ActivityCore.cpp
    core/Categorizer.cpp
    core/CsvExporter.cpp
)
target_include_directories(activity_core PUBLIC core)

add_executable(activity_core_tests
    tests/core_tests.cpp
)
target_link_libraries(activity_core_tests PRIVATE activity_core)

enable_testing()
add_test(NAME activity_core_tests COMMAND activity_core_tests)
