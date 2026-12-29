# Builds libfjage and the C and C++ tests where there is no make, which is to
# say on Windows. On other systems the Makefile does the same job.
#
#   cmake -S . -B build/cmake
#   cmake --build build/cmake --config Release
#   ctest --test-dir build/cmake -C Release -V    (needs FJAGE_TEST_PORT)

cmake_minimum_required(VERSION 3.20)
project(fjage_c_tests C CXX)

set(RUST_DIR ${CMAKE_CURRENT_SOURCE_DIR}/..)
set(FJAGE_CARGO_PROFILE release CACHE STRING "The cargo profile to build libfjage with: release or debug")
set(TARGET_DIR ${RUST_DIR}/target/${FJAGE_CARGO_PROFILE})
if(FJAGE_CARGO_PROFILE STREQUAL "release")
  set(CARGO_FLAGS --release)
endif()

if(WIN32)
  set(FJAGE_LIB ${TARGET_DIR}/fjage_c.lib)
  set(SYSTEM_LIBS kernel32 advapi32 ntdll userenv ws2_32 dbghelp bcrypt synchronization)
elseif(APPLE)
  set(FJAGE_LIB ${TARGET_DIR}/libfjage_c.a)
  set(SYSTEM_LIBS m pthread)
else()
  set(FJAGE_LIB ${TARGET_DIR}/libfjage_c.a)
  set(SYSTEM_LIBS gcc_s util rt pthread m dl c)
endif()

add_custom_target(fjage_lib
  COMMAND cargo build ${CARGO_FLAGS} -p fjage-c
  WORKING_DIRECTORY ${RUST_DIR}
  BYPRODUCTS ${FJAGE_LIB})

add_executable(test_c tests/test.c)
add_executable(test_cpp tests/test.cpp)
set_target_properties(test_c PROPERTIES C_STANDARD 99 C_STANDARD_REQUIRED ON C_EXTENSIONS OFF)
set_target_properties(test_cpp PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)

foreach(test test_c test_cpp)
  add_dependencies(${test} fjage_lib)
  target_include_directories(${test} PRIVATE include)
  target_link_libraries(${test} PRIVATE ${FJAGE_LIB} ${SYSTEM_LIBS})
  if(MSVC)
    target_compile_options(${test} PRIVATE /W3 /WX /utf-8 /Zc:preprocessor)
    target_compile_definitions(${test} PRIVATE _CRT_SECURE_NO_WARNINGS)
  else()
    target_compile_options(${test} PRIVATE -pedantic -Wall -Wextra -Werror)
  endif()
endforeach()
if(NOT MSVC)
  target_compile_options(test_c PRIVATE -Wno-override-init)
endif()

enable_testing()
add_test(NAME c COMMAND test_c)
add_test(NAME cpp COMMAND test_cpp)
