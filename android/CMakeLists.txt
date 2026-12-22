cmake_minimum_required(VERSION 3.13)
project(SkiaImageResize)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# The Skia headers and the prebuilt libskia.a ship with
# @shopify/react-native-skia and the binary package it depends on. This library
# links that same libskia.a; it does not call into react-native-skia's JS or JNI
# module. react-native-skia keeps its own copy inside librnskia.so, so the two
# do not share one Skia image.
#
# Finds a package with Node's own lookup, starting from the directory `from`.
function(resolve_node_package name from out)
  execute_process(
    COMMAND node -e "process.stdout.write(require('path').dirname(require.resolve('${name}/package.json')))"
    WORKING_DIRECTORY "${from}"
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

resolve_node_package(
  "@shopify/react-native-skia" "${CMAKE_CURRENT_SOURCE_DIR}" SKIA_PACKAGE)
if(NOT EXISTS "${SKIA_PACKAGE}/cpp/skia/include/core/SkBitmap.h")
  message(FATAL_ERROR
    "react-native-skia-image-resize: @shopify/react-native-skia is not installed. "
    "Its package ships the Skia headers this library compiles against.")
endif()

if(EXISTS "${SKIA_PACKAGE}/libs/.graphite")
  set(USE_GRAPHITE ON)
  set(SKIA_BIN_NAME "react-native-skia-graphite-android")
else()
  set(USE_GRAPHITE OFF)
  set(SKIA_BIN_NAME "react-native-skia-android")
endif()

# Looked up from react-native-skia, whose dependency it is: that finds the
# version matching the headers, whether it is hoisted, nested or in pnpm's store.
resolve_node_package("${SKIA_BIN_NAME}" "${SKIA_PACKAGE}" SKIA_BIN_PACKAGE)
set(SKIA_LIB "${SKIA_BIN_PACKAGE}/libs/${ANDROID_ABI}/libskia.a")
if(NOT EXISTS "${SKIA_LIB}")
  message(FATAL_ERROR
    "react-native-skia-image-resize: libskia.a for ${ANDROID_ABI} not found in ${SKIA_BIN_NAME}. "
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
