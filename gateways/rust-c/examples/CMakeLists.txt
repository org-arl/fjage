# Builds the C and C++ examples where there is no make. It is used from
# ../fjage-c/CMakeLists.txt, which builds the library and defines `fjage`.

foreach(example hello shell generic custom topics parameters errors)
  add_executable(example_c_${example} c/${example}.c)
  add_executable(example_cpp_${example} cpp/${example}.cpp)
  foreach(program example_c_${example} example_cpp_${example})
    target_link_libraries(${program} PRIVATE fjage)
    fjage_program(${program})
  endforeach()
endforeach()
