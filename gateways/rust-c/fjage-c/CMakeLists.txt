# Builds libfjage, the C and C++ tests and the examples where there is no
# make, which is to say on Windows. On other systems the Makefiles do the
# same job.
#
#   cmake -S . -B build/cmake
#   cmake --build build/cmake --config Release
#   ctest --test-dir build/cmake -C Release -V    (needs FJAGE_TEST_PORT)
#
# A program of your own can use this file with add_subdirectory(), and link
# the target `fjage` for the static library or `fjage_shared` for the shared
# one.

cmake_minimum_required(VERSION 3.21)
project(fjage_c C CXX)

set(RUST_DIR ${CMAKE_CURRENT_SOURCE_DIR}/..)
set(FJAGE_CARGO_PROFILE release CACHE STRING "The cargo profile to build libfjage with: release or debug")
set(TARGET_DIR ${RUST_DIR}/target/${FJAGE_CARGO_PROFILE})
if(FJAGE_CARGO_PROFILE STREQUAL "release")
  set(CARGO_FLAGS --release)
endif()

if(WIN32)
  set(STATIC_LIB ${TARGET_DIR}/fjage_c.lib)
  set(SHARED_LIB ${TARGET_DIR}/fjage_c.dll.lib)
  set(SHARED_RUNTIME ${TARGET_DIR}/fjage_c.dll)
  set(SYSTEM_LIBS kernel32 advapi32 ntdll userenv ws2_32 dbghelp bcrypt synchronization)
elseif(APPLE)
  set(STATIC_LIB ${TARGET_DIR}/libfjage_c.a)
  set(SHARED_LIB ${TARGET_DIR}/libfjage_c.dylib)
  set(SYSTEM_LIBS m pthread)
else()
  set(STATIC_LIB ${TARGET_DIR}/libfjage_c.a)
  set(SHARED_LIB ${TARGET_DIR}/libfjage_c.so)
  set(SYSTEM_LIBS gcc_s util rt pthread m dl c)
endif()

add_custom_target(fjage_build
  COMMAND cargo build ${CARGO_FLAGS} -p fjage-c
  WORKING_DIRECTORY ${RUST_DIR}
  BYPRODUCTS ${STATIC_LIB} ${SHARED_LIB})

add_library(fjage INTERFACE)
add_dependencies(fjage fjage_build)
target_include_directories(fjage INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(fjage INTERFACE ${STATIC_LIB} ${SYSTEM_LIBS})

add_library(fjage_shared INTERFACE)
add_dependencies(fjage_shared fjage_build)
target_include_directories(fjage_shared INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(fjage_shared INTERFACE ${SHARED_LIB})

# What the tests and the examples are compiled with.
function(fjage_program name)
  set_target_properties(${name} PROPERTIES
    C_STANDARD 99 C_STANDARD_REQUIRED ON C_EXTENSIONS OFF
    CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
  if(MSVC)
    target_compile_options(${name} PRIVATE /W3 /WX /utf-8 /Zc:preprocessor)
    target_compile_definitions(${name} PRIVATE _CRT_SECURE_NO_WARNINGS)
  else()
    target_compile_options(${name} PRIVATE -pedantic -Wall -Wextra -Werror)
    get_target_property(sources ${name} SOURCES)
    if(sources MATCHES "\\.c$")
      target_compile_options(${name} PRIVATE -Wno-override-init)
    endif()
  endif()
endfunction()

if(PROJECT_IS_TOP_LEVEL)
  add_executable(test_c tests/test.c)
  add_executable(test_cpp tests/test.cpp)
  add_executable(test_c_shared tests/test.c)
  target_link_libraries(test_c PRIVATE fjage)
  target_link_libraries(test_cpp PRIVATE fjage)
  target_link_libraries(test_c_shared PRIVATE fjage_shared)
  fjage_program(test_c)
  fjage_program(test_cpp)
  fjage_program(test_c_shared)
  if(WIN32)
    add_custom_command(TARGET test_c_shared POST_BUILD
      COMMAND ${CMAKE_COMMAND} -E copy_if_different ${SHARED_RUNTIME} $<TARGET_FILE_DIR:test_c_shared>)
  endif()

  enable_testing()
  add_test(NAME c COMMAND test_c)
  add_test(NAME cpp COMMAND test_cpp)
  add_test(NAME c_shared COMMAND test_c_shared)

  add_subdirectory(${RUST_DIR}/examples examples)
endif()
