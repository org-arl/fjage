cmake_minimum_required(VERSION 3.10)

set(SOURCE_FILES fjage.c jsmn.c encode.c decode.c fjage.h jsmn.h)

add_library(fjage STATIC ${SOURCE_FILES})
add_library(fjageShared SHARED ${SOURCE_FILES})

target_compile_features(fjage PUBLIC c_std_99)
add_compile_options(fjage -std=c99 -Wall -O2 -D_DEFAULT_SOURCE)

target_compile_features(fjageShared PUBLIC c_std_99)
add_compile_options(fjageShared -std=c99 -Wall -O2 -D_DEFAULT_SOURCE)
IF (WIN32)
    # the import library needs its own name, as the static library is fjage.lib
    set_target_properties(fjageShared PROPERTIES
        OUTPUT_NAME "fjage"
        SUFFIX ".dll"
        WINDOWS_EXPORT_ALL_SYMBOLS ON
        ARCHIVE_OUTPUT_NAME "fjage_dll"
    )
ELSE()
    set_target_properties(fjageShared PROPERTIES OUTPUT_NAME "fjage" )
ENDIF()