cmake_minimum_required(VERSION 3.20)
project(ActivityTrackerNativeCore LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(unofficial-sqlite3 CONFIG REQUIRED)

add_library(activity_core
    core/ActivityCore.cpp
    core/Categorizer.cpp
    core/CsvExporter.cpp
    core/ActivityDatabase.cpp
    core/Analytics.cpp
)
target_include_directories(activity_core PUBLIC core)
target_link_libraries(activity_core PUBLIC unofficial::sqlite3::sqlite3)

if(WIN32)
    find_package(nlohmann_json CONFIG REQUIRED)
    target_sources(activity_core PRIVATE platform/windows/WindowsActivityCollector.cpp)
    target_link_libraries(activity_core PRIVATE user32)
    target_compile_definitions(activity_core PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)

    set(WEBVIEW2_SDK_DIR "" CACHE PATH "Path to Microsoft.Web.WebView2 NuGet package build/native directory")
    if(NOT WEBVIEW2_SDK_DIR)
        message(FATAL_ERROR "WEBVIEW2_SDK_DIR is required to build the Windows desktop host")
    endif()
    if(NOT EXISTS "${WEBVIEW2_SDK_DIR}/include/WebView2.h")
        message(FATAL_ERROR "WebView2.h was not found under WEBVIEW2_SDK_DIR")
    endif()
    if(NOT EXISTS "${WEBVIEW2_SDK_DIR}/x64/WebView2LoaderStatic.lib")
        message(FATAL_ERROR "WebView2LoaderStatic.lib was not found for x64")
    endif()

    add_executable(activity_tracker WIN32
        app/WinMain.cpp
        app/WebViewHost.cpp
    )
    target_include_directories(activity_tracker PRIVATE
        "${WEBVIEW2_SDK_DIR}/include"
        "${CMAKE_CURRENT_SOURCE_DIR}/app"
        "${CMAKE_CURRENT_SOURCE_DIR}/platform/windows"
    )
    target_link_libraries(activity_tracker PRIVATE
        activity_core
        nlohmann_json::nlohmann_json
        "${WEBVIEW2_SDK_DIR}/x64/WebView2LoaderStatic.lib"
        user32
        wtsapi32
        ole32
        shell32
        advapi32
    )
    target_compile_definitions(activity_tracker PRIVATE
        WIN32_LEAN_AND_MEAN
        NOMINMAX
        UNICODE
        _UNICODE
    )
    add_custom_command(TARGET activity_tracker POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_directory
            "${CMAKE_CURRENT_SOURCE_DIR}/../ui"
            "$<TARGET_FILE_DIR:activity_tracker>/ui"
        VERBATIM
    )

    # Deploy runtime DLLs from the selected vcpkg triplet beside the executable.
    set(VCPKG_RUNTIME_BIN "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/bin")
    if(EXISTS "${VCPKG_RUNTIME_BIN}")
        file(GLOB VCPKG_RUNTIME_DLLS "${VCPKG_RUNTIME_BIN}/*.dll")
        if(VCPKG_RUNTIME_DLLS)
            add_custom_command(TARGET activity_tracker POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    ${VCPKG_RUNTIME_DLLS}
                    "$<TARGET_FILE_DIR:activity_tracker>"
                VERBATIM
            )
        endif()
    endif()
endif()

add_executable(activity_core_tests
    tests/core_tests.cpp
)
target_link_libraries(activity_core_tests PRIVATE activity_core unofficial::sqlite3::sqlite3)

enable_testing()
add_test(NAME activity_core_tests COMMAND activity_core_tests)
