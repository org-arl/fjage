cmake_minimum_required(VERSION 3.10)

add_executable(test_fjage test_fjage.c)
target_link_libraries(test_fjage LINK_PUBLIC fjage pthread)
target_include_directories(test_fjage PRIVATE ${CMAKE_SOURCE_DIR}/src)

add_executable(test_connection test_connection.c)
target_link_libraries(test_connection LINK_PUBLIC fjage)
if(WIN32)
    target_link_libraries(test_connection LINK_PUBLIC ws2_32)
else()
    target_link_libraries(test_connection LINK_PUBLIC pthread)
endif()
target_include_directories(test_connection PRIVATE ${CMAKE_SOURCE_DIR}/src)
