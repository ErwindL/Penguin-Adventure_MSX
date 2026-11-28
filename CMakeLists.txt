cmake_minimum_required(VERSION 3.16)
project(PenguinAdventureMSX C)
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()
add_compile_options(-Wall -Wextra)
option(PENGUIN_TRACE "Record/compare every block-boundary poll in --diff (slow, for debugging)" OFF)
if(PENGUIN_TRACE)
  add_compile_definitions(RT_TRACE)
endif()

add_library(msxrt STATIC runtime/z80.c runtime/machine.c runtime/bios.c runtime/vdp.c runtime/psg.c runtime/keys.c runtime/image.c runtime/engine.c)
target_include_directories(msxrt PUBLIC runtime)
target_link_libraries(msxrt PUBLIC m)

# ROM for the static recompiler (generated C embeds game code and is written into the build tree only).
file(GLOB _default_rom "${CMAKE_SOURCE_DIR}/*.rom")
if(_default_rom)
  list(GET _default_rom 0 _default_rom0)
else()
  set(_default_rom0 "")
endif()
set(PENGUIN_ROM "${_default_rom0}" CACHE FILEPATH "Penguin Adventure ROM (SHA-1 fa6c059e...); enables the recompiled engine")
find_package(Python3 COMPONENTS Interpreter)

find_package(SDL3 REQUIRED CONFIG)
add_executable(penguin src/main.c src/diff.c)
target_link_libraries(penguin PRIVATE msxrt SDL3::SDL3 m)

set(HAVE_RECOMP OFF)
if(PENGUIN_ROM AND EXISTS "${PENGUIN_ROM}" AND Python3_FOUND)
  set(HAVE_RECOMP ON)
  set(GEN_DIR "${CMAKE_BINARY_DIR}/generated")
  set(GEN_SRCS "")
  foreach(i RANGE 0 7)
    list(APPEND GEN_SRCS "${GEN_DIR}/recomp_0${i}.c")
  endforeach()
  list(APPEND GEN_SRCS "${GEN_DIR}/recomp_tab.c")
  add_custom_command(
    OUTPUT ${GEN_SRCS} "${GEN_DIR}/recomp_gen.h"
    COMMAND ${Python3_EXECUTABLE} -I "${CMAKE_SOURCE_DIR}/tools/recomp/recomp.py" --rom "${PENGUIN_ROM}"
            --analysis "${CMAKE_SOURCE_DIR}/analysis" --out "${GEN_DIR}" --chunks 8
    DEPENDS "${CMAKE_SOURCE_DIR}/tools/recomp/recomp.py" "${PENGUIN_ROM}"
            "${CMAKE_SOURCE_DIR}/analysis/functions.json" "${CMAKE_SOURCE_DIR}/analysis/jumptables.json"
            "${CMAKE_SOURCE_DIR}/analysis/bank_switches.json" "${CMAKE_SOURCE_DIR}/analysis/tools/extra_entries.json"
            "${CMAKE_SOURCE_DIR}/analysis/tools/z80.py"
    COMMENT "Recompiling the game ROM to C (build/generated)"
    VERBATIM)
  add_library(penguin_recomp STATIC ${GEN_SRCS})
  target_include_directories(penguin_recomp PRIVATE "${GEN_DIR}")
  target_compile_options(penguin_recomp PRIVATE -O2 -w)
  target_link_libraries(penguin_recomp PUBLIC msxrt)
  target_link_libraries(penguin PRIVATE penguin_recomp)
  target_compile_definitions(penguin PRIVATE PENGUIN_RECOMP)
else()
  message(STATUS "No ROM at configure time (-DPENGUIN_ROM=...): building the interpreter only")
endif()

enable_testing()
add_executable(test_z80 tests/test_z80.c)
target_link_libraries(test_z80 PRIVATE msxrt)
add_test(NAME z80_unit COMMAND test_z80)

add_executable(test_zex tests/test_zex.c)
target_link_libraries(test_zex PRIVATE msxrt)
set(ZEXDOC "$ENV{HOME}/.cache/penguin-adventure/zexdoc.com" CACHE FILEPATH "zexdoc.com (optional)")
if(EXISTS "${ZEXDOC}")
  add_test(NAME z80_zexdoc COMMAND test_zex "${ZEXDOC}")
  set_tests_properties(z80_zexdoc PROPERTIES TIMEOUT 1800 LABELS slow)
endif()

add_executable(test_boot tests/test_boot.c)
target_link_libraries(test_boot PRIVATE msxrt)
if(PENGUIN_ROM AND EXISTS "${PENGUIN_ROM}")
  add_test(NAME boot600 COMMAND test_boot "${PENGUIN_ROM}")
  if(HAVE_RECOMP)
    add_executable(test_blocks tests/test_blocks.c)
    target_link_libraries(test_blocks PRIVATE penguin_recomp msxrt)
    add_executable(test_interp_play tests/test_interp_play.c)
    target_link_libraries(test_interp_play PRIVATE penguin_recomp msxrt)
    add_test(NAME interp_play COMMAND test_interp_play "${PENGUIN_ROM}" "${CMAKE_SOURCE_DIR}/tests/input_play.txt" 3000)
    set_tests_properties(interp_play PROPERTIES TIMEOUT 300)
    add_test(NAME blocks_random COMMAND test_blocks "${PENGUIN_ROM}" 16)
    set_tests_properties(blocks_random PROPERTIES TIMEOUT 900)
    add_test(NAME diff_recomp COMMAND penguin --rom "${PENGUIN_ROM}" --headless --diff --frames 9000
             --input "${CMAKE_SOURCE_DIR}/tests/input_play.txt")
    set_tests_properties(diff_recomp PROPERTIES TIMEOUT 900)
  endif()
endif()
