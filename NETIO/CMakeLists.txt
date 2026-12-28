cmake_minimum_required(VERSION 3.18)

project(IOUI_NETIO LANGUAGES CXX)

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

add_library(ioui-android-netio SHARED
    Source/Private/IOUI.cpp
    Source/Private/NetIO.cpp
    Source/Private/Volume.cpp
)

target_compile_features(ioui-android-netio PRIVATE cxx_std_17)

target_include_directories(ioui-android-netio
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/Source/Public
        ${CMAKE_CURRENT_SOURCE_DIR}/Source/Private
        ${CMAKE_CURRENT_SOURCE_DIR}/../vendor/includes
        ${IOUI_BOOST_INCLUDE_DIR}
)

target_compile_definitions(ioui-android-netio
    PRIVATE
        IOUI_EXPORTS
        NETIO_EXPORTS
        BOOST_ERROR_CODE_HEADER_ONLY
        BOOST_SYSTEM_NO_LIB
)

set_target_properties(ioui-android-netio PROPERTIES
    OUTPUT_NAME IOUI-ANDROID-NETIO
    PREFIX ""
    POSITION_INDEPENDENT_CODE ON
)

if(ANDROID)
    find_library(ANDROID_LOG_LIB log)
    if(ANDROID_LOG_LIB)
        target_link_libraries(ioui-android-netio PRIVATE ${ANDROID_LOG_LIB})
    endif()
endif()

if(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
    target_compile_options(ioui-android-netio PRIVATE -fvisibility=hidden)
endif()

if(MSVC)
    target_compile_options(ioui-android-netio PRIVATE /bigobj /utf-8)
endif()
option(IOUI_BUILD_TESTS "Build NetIO host tests" OFF)
if(IOUI_BUILD_TESTS AND NOT ANDROID)
    add_executable(ioui-netio-hub-tests Tests/HubRelayTests.cpp)
    target_compile_features(ioui-netio-hub-tests PRIVATE cxx_std_17)
    target_include_directories(ioui-netio-hub-tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/Source/Private)
    if(MSVC)
        target_compile_options(ioui-netio-hub-tests PRIVATE /EHsc /utf-8)
    endif()
endif()