cmake_minimum_required(VERSION 3.10)

# on Windows, test_fjage uses the DLL and test_connection the static library, so that both are tested
if(WIN32)
    set(TEST_FJAGE_LIB fjageShared)
    set(SYSTEM_LIBS ws2_32)
else()
    set(TEST_FJAGE_LIB fjage)
    set(SYSTEM_LIBS pthread)
endif()

add_executable(test_fjage test_fjage.c)
target_link_libraries(test_fjage LINK_PUBLIC ${TEST_FJAGE_LIB} ${SYSTEM_LIBS})
target_include_directories(test_fjage PRIVATE ${CMAKE_SOURCE_DIR}/src)

add_executable(test_connection test_connection.c)
target_link_libraries(test_connection LINK_PUBLIC fjage ${SYSTEM_LIBS})
target_include_directories(test_connection PRIVATE ${CMAKE_SOURCE_DIR}/src)
