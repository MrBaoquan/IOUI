cmake_minimum_required(VERSION 3.18)

project(IOUI_SIMULATOR LANGUAGES CXX)

add_library(ioui-android-simulator SHARED
    Source/Private/IOUI.cpp
)

target_compile_features(ioui-android-simulator PRIVATE cxx_std_17)

target_include_directories(ioui-android-simulator
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/Source/Private
        ${CMAKE_CURRENT_SOURCE_DIR}/../vendor/includes
)

target_compile_definitions(ioui-android-simulator
    PRIVATE
        IOUI_EXPORTS
)

set_target_properties(ioui-android-simulator PROPERTIES
    OUTPUT_NAME IOUI-ANDROID-SIMULATOR
    PREFIX ""
    POSITION_INDEPENDENT_CODE ON
)

if(ANDROID)
    find_library(ANDROID_LOG_LIB log)
    if(ANDROID_LOG_LIB)
        target_link_libraries(ioui-android-simulator PRIVATE ${ANDROID_LOG_LIB})
    endif()
endif()

if(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
    target_compile_options(ioui-android-simulator PRIVATE -fvisibility=hidden)
endif()

if(MSVC)
    target_compile_options(ioui-android-simulator PRIVATE /bigobj /utf-8)
endif()