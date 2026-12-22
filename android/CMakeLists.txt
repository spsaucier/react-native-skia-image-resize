cmake_minimum_required(VERSION 3.13)
project(SkiaImageResize)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Walk up to the app's node_modules. The Skia headers and the prebuilt
# libskia.a ship with @shopify/react-native-skia and the binary package it
# depends on. This library links that same libskia.a; it does not call into
# react-native-skia's JS or JNI module. react-native-skia keeps its own copy
# inside librnskia.so, so the two do not share one Skia image.
function(find_node_modules start out)
  set(dir "${start}")
  while(dir)
    if(EXISTS "${dir}/node_modules/react-native")
      set(${out} "${dir}/node_modules" PARENT_SCOPE)
      return()
    endif()
    get_filename_component(parent "${dir}" DIRECTORY)
    if(parent STREQUAL dir)
      break()
    endif()
    set(dir "${parent}")
  endwhile()
  message(FATAL_ERROR "react-native-skia-image-resize: could not find node_modules")
endfunction()

find_node_modules("${CMAKE_CURRENT_SOURCE_DIR}" NODE_MODULES)

# Node's resolver follows the same lookup an app uses, including a package
# nested under @shopify/react-native-skia.
function(resolve_node_package name out)
  execute_process(
    COMMAND node -e "process.stdout.write(require('path').dirname(require.resolve('${name}/package.json')))"
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
    OUTPUT_VARIABLE resolved
    ERROR_QUIET
    RESULT_VARIABLE status
  )
  if(status EQUAL 0 AND EXISTS "${resolved}")
    set(${out} "${resolved}" PARENT_SCOPE)
  else()
    set(${out} "" PARENT_SCOPE)
  endif()
endfunction()

resolve_node_package("@shopify/react-native-skia" SKIA_PACKAGE)
if(SKIA_PACKAGE STREQUAL "")
  set(SKIA_PACKAGE "${NODE_MODULES}/@shopify/react-native-skia")
endif()
if(NOT EXISTS "${SKIA_PACKAGE}/cpp/skia/include/core/SkBitmap.h")
  message(FATAL_ERROR
    "react-native-skia-image-resize: @shopify/react-native-skia is not installed. "
    "Its package ships the Skia headers this library compiles against.")
endif()

set(USE_GRAPHITE OFF)
if(EXISTS "${SKIA_PACKAGE}/libs/.graphite")
  set(USE_GRAPHITE ON)
endif()

if(USE_GRAPHITE)
  resolve_node_package("react-native-skia-graphite-android" SKIA_BIN_PACKAGE)
  if(SKIA_BIN_PACKAGE STREQUAL "")
    set(SKIA_BIN_PACKAGE "${NODE_MODULES}/react-native-skia-graphite-android")
  endif()
else()
  resolve_node_package("react-native-skia-android" SKIA_BIN_PACKAGE)
  if(SKIA_BIN_PACKAGE STREQUAL "")
    set(SKIA_BIN_PACKAGE "${NODE_MODULES}/react-native-skia-android")
  endif()
endif()

# Yarn and npm may nest the binary package under the Skia package.
if(NOT EXISTS "${SKIA_BIN_PACKAGE}/libs/${ANDROID_ABI}/libskia.a")
  if(USE_GRAPHITE)
    set(SKIA_BIN_PACKAGE "${SKIA_PACKAGE}/node_modules/react-native-skia-graphite-android")
  else()
    set(SKIA_BIN_PACKAGE "${SKIA_PACKAGE}/node_modules/react-native-skia-android")
  endif()
endif()

set(SKIA_LIB "${SKIA_BIN_PACKAGE}/libs/${ANDROID_ABI}/libskia.a")
if(NOT EXISTS "${SKIA_LIB}")
  message(FATAL_ERROR
    "react-native-skia-image-resize: libskia.a not found at ${SKIA_LIB}. "
    "Install @shopify/react-native-skia so its Skia binaries are present.")
endif()

add_library(skia STATIC IMPORTED)
set_property(TARGET skia PROPERTY IMPORTED_LOCATION "${SKIA_LIB}")

add_library(
  react-native-skia-image-resize
  STATIC
  ../cpp/SkiaImageResizeImpl.cpp
  ../cpp/resize/ImageResize.cpp
  ../cpp/resize/CacheDirectory.cpp
)

target_include_directories(
  react-native-skia-image-resize
  PUBLIC
  ../cpp
  ../cpp/resize
  "${SKIA_PACKAGE}/cpp/skia"
)

target_compile_definitions(
  react-native-skia-image-resize
  PRIVATE
  SK_RELEASE=1
  SK_BUILD_FOR_ANDROID=1
)
if(USE_GRAPHITE)
  target_compile_definitions(react-native-skia-image-resize PRIVATE SK_GRAPHITE=1)
else()
  target_compile_definitions(react-native-skia-image-resize PRIVATE SK_GANESH=1)
endif()

find_library(log-lib log)
find_library(android-lib android)

target_link_libraries(
  react-native-skia-image-resize
  jsi
  reactnative
  react_codegen_SkiaImageResizeSpec
  skia
  ${log-lib}
  ${android-lib}
  z
)
