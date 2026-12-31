cmake_minimum_required(VERSION 3.16)
project(PandaCo C)

# PandaCo LZMA CLI (libbamboozmr). Builds on Linux and Windows.
# Prerequisite: the LZMA SDK tree must be present - run
# scripts/fetch-sdk.sh first (downloads + verifies + extracts it
# into vendor/lzma-sdk-26.07/).

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

set(SDK ${CMAKE_CURRENT_SOURCE_DIR}/vendor/lzma-sdk-26.07/C)
if(NOT EXISTS ${SDK}/LzmaEnc.c)
  message(FATAL_ERROR "LZMA SDK not found under vendor/ - run scripts/fetch-sdk.sh first")
endif()

add_executable(pandaco
  src/pandaco.c
  ${SDK}/LzmaEnc.c
  ${SDK}/LzmaDec.c
  ${SDK}/LzFind.c
  ${SDK}/LzFindMt.c
  ${SDK}/LzFindOpt.c
  ${SDK}/Alloc.c
  ${SDK}/CpuArch.c
  ${SDK}/Threads.c
)
target_include_directories(pandaco PRIVATE ${SDK} src include)
if(MSVC)
  target_compile_definitions(pandaco PRIVATE _CRT_SECURE_NO_WARNINGS)
endif()
if(NOT WIN32)
  # strict C11 hides fileno() and friends in glibc without this
  target_compile_definitions(pandaco PRIVATE _POSIX_C_SOURCE=200809L)
  target_link_libraries(pandaco PRIVATE pthread)
endif()
