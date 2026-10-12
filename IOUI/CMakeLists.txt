cmake_minimum_required(VERSION 3.18)

project(IOUI_ANDROID_BASE LANGUAGES CXX)

set(IOUI_BOOST_INCLUDE_DIR "" CACHE PATH "Path containing boost/asio.hpp")
set(IOUI_VCPKG_ROOT "")
if(DEFINED ENV{VCPKG_ROOT})
    file(TO_CMAKE_PATH "$ENV{VCPKG_ROOT}" IOUI_VCPKG_ROOT)
endif()

if(NOT IOUI_BOOST_INCLUDE_DIR AND IOUI_VCPKG_ROOT)
    set(IOUI_BOOST_INCLUDE_CANDIDATES
        "${IOUI_VCPKG_ROOT}/installed/${VCPKG_TARGET_TRIPLET}/include"
        "${IOUI_VCPKG_ROOT}/installed/x64-windows/include"
    )
    foreach(IOUI_BOOST_CANDIDATE IN LISTS IOUI_BOOST_INCLUDE_CANDIDATES)
        if(EXISTS "${IOUI_BOOST_CANDIDATE}/boost/asio.hpp")
            set(IOUI_BOOST_INCLUDE_DIR "${IOUI_BOOST_CANDIDATE}" CACHE PATH "Path containing boost/asio.hpp" FORCE)
            break()
        endif()
    endforeach()
endif()

if(NOT IOUI_BOOST_INCLUDE_DIR)
    find_path(IOUI_BOOST_INCLUDE_DIR
        NAMES boost/asio.hpp
        HINTS
            "${IOUI_VCPKG_ROOT}/installed/${VCPKG_TARGET_TRIPLET}/include"
            "${IOUI_VCPKG_ROOT}/installed/x64-windows/include"
        NO_CMAKE_FIND_ROOT_PATH
    )
endif()

if(NOT IOUI_BOOST_INCLUDE_DIR)
    message(FATAL_ERROR "boost/asio.hpp not found. Set IOUI_BOOST_INCLUDE_DIR to the Boost include directory.")
endif()

# 基座 IOUI 中间件（设备层 DllName="IOUI"，对应 Windows 的 IOUI-Win64-IOUI.dll）。
# Android 产物名 IOUI-ANDROID-IOUI.so，供 IOToolkit 以 <DllName> 规则按平台加载。
add_library(ioui-android-ioui SHARED
    Source/Private/IOUI.cpp
)

target_compile_features(ioui-android-ioui PRIVATE cxx_std_17)

target_include_directories(ioui-android-ioui
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/Source/Public
        ${CMAKE_CURRENT_SOURCE_DIR}/Source/Private
        ${CMAKE_CURRENT_SOURCE_DIR}/../vendor/includes
        ${IOUI_BOOST_INCLUDE_DIR}
)

target_compile_definitions(ioui-android-ioui
    PRIVATE
        IOUI_EXPORTS
        BOOST_ERROR_CODE_HEADER_ONLY
        BOOST_SYSTEM_NO_LIB
)

set_target_properties(ioui-android-ioui PROPERTIES
    OUTPUT_NAME IOUI-ANDROID-IOUI
    PREFIX ""
    POSITION_INDEPENDENT_CODE ON
)

if(ANDROID)
    find_library(ANDROID_LOG_LIB log)
    if(ANDROID_LOG_LIB)
        target_link_libraries(ioui-android-ioui PRIVATE ${ANDROID_LOG_LIB})
    endif()
endif()

if(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
    target_compile_options(ioui-android-ioui PRIVATE -fvisibility=hidden)
endif()

if(MSVC)
    target_compile_options(ioui-android-ioui PRIVATE /bigobj /utf-8)
endif()
