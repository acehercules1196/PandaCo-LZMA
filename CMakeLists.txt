cmake_minimum_required(VERSION 3.16)
project(PandaCo C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

set(SDK ${CMAKE_CURRENT_SOURCE_DIR}/vendor/lzma-sdk-26.07/C)
if(NOT EXISTS ${SDK}/LzmaEnc.c)
  message(FATAL_ERROR
    "LZMA SDK sources not found at vendor/lzma-sdk-26.07/C")
endif()

# --- SDK sources shared by the library (public-domain 7-Zip LZMA SDK 26.07)
set(BAMBOOZMR_SDK_SOURCES
  ${SDK}/Alloc.c
  ${SDK}/CpuArch.c
  ${SDK}/Threads.c
  ${SDK}/LzmaEnc.c
  ${SDK}/LzmaDec.c
  ${SDK}/LzFind.c
  ${SDK}/LzFindMt.c
  ${SDK}/LzFindOpt.c
  ${SDK}/Lzma2Enc.c
  ${SDK}/Lzma2Dec.c
  ${SDK}/Delta.c
  ${SDK}/Xz.c
  ${SDK}/XzDec.c
  ${SDK}/Bra.c
  ${SDK}/Bra86.c
  ${SDK}/MtDec.c
  ${SDK}/MtCoder.c
  ${SDK}/7zBuf2.c
  ${SDK}/7zStream.c
  ${SDK}/Sha256.c
  ${SDK}/Sha256Opt.c
  ${SDK}/7zCrc.c
  ${SDK}/7zCrcOpt.c
  ${SDK}/XzCrc64.c
  ${SDK}/XzCrc64Opt.c
)

# --- libbamboozmr (static + shared over one object set)
add_library(bamboozmr_obj OBJECT
  src/bamboo.c
  src/bzmr_alloc.c
  ${BAMBOOZMR_SDK_SOURCES}
)
target_include_directories(bamboozmr_obj
  PUBLIC ${SDK} ${CMAKE_CURRENT_SOURCE_DIR}/include
  PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src
)

set_target_properties(bamboozmr_obj PROPERTIES POSITION_INDEPENDENT_CODE ON)
add_library(bamboozmr STATIC $<TARGET_OBJECTS:bamboozmr_obj>)
target_include_directories(bamboozmr PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)

# The shared DLL needs its own object set compiled with the export macros
# (one object set cannot be both dllexport and plain).
add_library(bamboozmr_obj_sh OBJECT
  src/bamboo.c
  src/bzmr_alloc.c
  ${BAMBOOZMR_SDK_SOURCES}
)
target_include_directories(bamboozmr_obj_sh
  PUBLIC ${SDK} ${CMAKE_CURRENT_SOURCE_DIR}/include
  PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src
)
target_compile_definitions(bamboozmr_obj_sh PRIVATE BAMBOOZMR_SHARED BAMBOOZMR_BUILD)

set_target_properties(bamboozmr_obj_sh PROPERTIES POSITION_INDEPENDENT_CODE ON)
add_library(bamboozmr_shared SHARED $<TARGET_OBJECTS:bamboozmr_obj_sh>)
target_include_directories(bamboozmr_shared PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)

# --- pandaco CLI (links the static library; the LZMA1 path still uses
# --- the SDK headers directly, which the library also provides)
add_executable(pandaco
  src/pandaco.c
)
target_link_libraries(pandaco PRIVATE bamboozmr)
target_include_directories(pandaco PRIVATE
  ${SDK} ${CMAKE_CURRENT_SOURCE_DIR}/include ${CMAKE_CURRENT_SOURCE_DIR}/src
)

# --- conformance + usability test suite (tests/bzmr_tests.c)
# --- fixtures: tests/vectors (tests/gen_vectors.py regenerates them)
add_executable(bzmr_tests
  tests/bzmr_tests.c
)
target_link_libraries(bzmr_tests PRIVATE bamboozmr)
target_include_directories(bzmr_tests PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/include
  ${CMAKE_CURRENT_SOURCE_DIR}/src
  ${SDK}
)
target_compile_definitions(bzmr_tests PRIVATE
  BZMR_VECTORS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/vectors"
)

enable_testing()
add_test(NAME bzmr_tests COMMAND bzmr_tests)

# --- seeded mutation fuzzer (tests/fuzz.c); ctest run uses a reduced
# --- iteration count, full sweeps are invoked manually
add_executable(bzmr_fuzz
  tests/fuzz.c
)
target_link_libraries(bzmr_fuzz PRIVATE bamboozmr)
target_include_directories(bzmr_fuzz PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/include
)
target_compile_definitions(bzmr_fuzz PRIVATE
  BZMR_VECTORS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/vectors"
)
add_test(NAME bzmr_fuzz COMMAND bzmr_fuzz 0x5EED20261231 200)

# --- codec-only bench harness (bench/bench.c), driven by
# --- bench/run_bench_phase1.py
add_executable(bzmr_bench
  bench/bench.c
)
target_link_libraries(bzmr_bench PRIVATE bamboozmr)
target_include_directories(bzmr_bench PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/include
)

if(MSVC)
  foreach(tgt bamboozmr_obj pandaco bzmr_tests bzmr_fuzz)
    target_compile_definitions(${tgt} PRIVATE _CRT_SECURE_NO_WARNINGS)
  endforeach()
else()
  foreach(tgt bamboozmr_obj bamboozmr_obj_sh pandaco bzmr_tests bzmr_fuzz bzmr_bench)
    target_compile_definitions(${tgt} PRIVATE _POSIX_C_SOURCE=200809L)
  endforeach()
  foreach(tgt pandaco bzmr_tests bzmr_fuzz bzmr_bench)
    target_link_libraries(${tgt} PRIVATE pthread m)
  endforeach()
  target_link_libraries(bamboozmr INTERFACE pthread m)
  target_link_libraries(bamboozmr_shared PRIVATE pthread m)
endif()