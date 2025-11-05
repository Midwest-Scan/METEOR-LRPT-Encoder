cmake_minimum_required(VERSION 3.20)

project(lrpt_encoder
  VERSION 0.1.0
  LANGUAGES C CXX
)

option(USE_STATIC_MSVC_RUNTIME "Link /MT on MSVC (static runtime)" ON)

if (NOT DEFINED VCPKG_TARGET_TRIPLET)
  if (MSVC)
    set(VCPKG_TARGET_TRIPLET "x64-windows-static" CACHE STRING "vcpkg triplet" FORCE)
  elseif (CMAKE_SYSTEM_NAME STREQUAL "Linux")
    if (CMAKE_SYSTEM_PROCESSOR MATCHES "aarch64|arm64")
      set(VCPKG_TARGET_TRIPLET "arm64-linux" CACHE STRING "vcpkg triplet" FORCE)
    else()
      set(VCPKG_TARGET_TRIPLET "x64-linux" CACHE STRING "vcpkg triplet" FORCE)
    endif()
  endif()
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(CMAKE_C_STANDARD 99)
set(CMAKE_C_STANDARD_REQUIRED ON)

if (MSVC AND USE_STATIC_MSVC_RUNTIME)
  cmake_policy(SET CMP0091 NEW)
  set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

if (MSVC)
  add_compile_options(/W4 /permissive- /Zc:__cplusplus /utf-8 $<$<COMPILE_LANGUAGE:CXX>:/EHsc>)
else()
  add_compile_options(-Wall -Wextra -Wpedantic -ffunction-sections -fdata-sections)
  add_link_options(-Wl,--gc-sections)
endif()

find_package(JPEG REQUIRED)

add_library(correct STATIC
  correct/reed-solomon/reed-solomon.c
  correct/reed-solomon/encode.c
  correct/reed-solomon/polynomial.c
)

target_include_directories(correct PUBLIC
  ${CMAKE_CURRENT_SOURCE_DIR}/correct
  ${CMAKE_CURRENT_SOURCE_DIR}/correct/reed-solomon
)

target_compile_options(correct PRIVATE
  $<$<C_COMPILER_ID:MSVC>:/wd4018 /wd4100 /wd4244 /wd4267>
  $<$<C_COMPILER_ID:GNU>:-Wno-sign-compare -Wno-unused-parameter -Wno-conversion>
  $<$<C_COMPILER_ID:Clang>:-Wno-sign-compare -Wno-unused-parameter -Wno-conversion -Wno-shorten-64-to-32>
)

add_executable(lrpt_encoder
  lrpt_encoder.cpp
)

target_link_libraries(lrpt_encoder PRIVATE
  correct
  JPEG::JPEG
)

if (MSVC)
  target_compile_definitions(lrpt_encoder PRIVATE _CRT_SECURE_NO_WARNINGS)
  target_compile_definitions(correct PRIVATE _CRT_SECURE_NO_WARNINGS)
endif()

set_source_files_properties(lrpt_encoder.cpp PROPERTIES COMPILE_OPTIONS
  $<$<CXX_COMPILER_ID:MSVC>:/wd4100>
  $<$<CXX_COMPILER_ID:GNU>:-Wno-unused-parameter>
  $<$<CXX_COMPILER_ID:Clang>:-Wno-unused-parameter>
)

if (WIN32)
  set(CMAKE_INSTALL_BINDIR "." CACHE PATH "Binary install dir" FORCE)
endif()

include(GNUInstallDirs)

target_compile_definitions(lrpt_encoder PRIVATE
  LRPT_ENCODER_VERSION_STRING="${PROJECT_VERSION}"
)

set_target_properties(lrpt_encoder PROPERTIES
  RUNTIME_OUTPUT_DIRECTORY          ${CMAKE_BINARY_DIR}/bin
  RUNTIME_OUTPUT_DIRECTORY_RELEASE  ${CMAKE_BINARY_DIR}/bin/Release
  RUNTIME_OUTPUT_DIRECTORY_DEBUG    ${CMAKE_BINARY_DIR}/bin/Debug
)

if (WIN32)
  set(LRPT_DOC_DIR     ${CMAKE_INSTALL_BINDIR})
  set(LRPT_LICENSE_DIR ${CMAKE_INSTALL_BINDIR}/licenses)
  set(LRPT_TOOLS_DIR   ${CMAKE_INSTALL_BINDIR}/tools)
else()
  set(LRPT_DOC_DIR     ${CMAKE_INSTALL_DATAROOTDIR}/lrpt-encoder)
  set(LRPT_LICENSE_DIR ${LRPT_DOC_DIR}/licenses)
  set(LRPT_TOOLS_DIR   ${LRPT_DOC_DIR}/tools)
endif()

install(TARGETS lrpt_encoder RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})

if (EXISTS "${CMAKE_SOURCE_DIR}/LICENSE")
  install(FILES LICENSE DESTINATION ${LRPT_DOC_DIR})
endif()
if (EXISTS "${CMAKE_SOURCE_DIR}/THIRD_PARTY_NOTICES.md")
  install(FILES THIRD_PARTY_NOTICES.md DESTINATION ${LRPT_DOC_DIR})
endif()
if (EXISTS "${CMAKE_SOURCE_DIR}/licenses")
  install(DIRECTORY licenses/ DESTINATION ${LRPT_LICENSE_DIR})
endif()
if (EXISTS "${CMAKE_SOURCE_DIR}/tools")
  install(DIRECTORY tools/ DESTINATION ${LRPT_TOOLS_DIR})
endif()
