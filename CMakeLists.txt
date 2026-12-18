cmake_minimum_required(VERSION 3.7)
project(Filters)

include(filters.cmake)

add_definitions(-fpic)

SET(LIBFREEAPTX_SRC
        ${CMAKE_CURRENT_SOURCE_DIR}/dec_aptx.c
)

# libfreeaptx.a as build_thirdparties.sh builds it: freeaptx.c alone.
SET(LIBFREEAPTX_LIBS
        ${CMAKE_CURRENT_SOURCE_DIR}/lib/libfreeaptx.a
)

SET(LIBFREEAPTX_INC
        ${CMAKE_CURRENT_SOURCE_DIR}/include
        ${CMAKE_CURRENT_SOURCE_DIR}/include/libfreeaptx
)

add_filter(libfreeaptx
        "${LIBFREEAPTX_SRC}"
        "${LIBFREEAPTX_LIBS}"
        []
        ""
        "${LIBFREEAPTX_INC}"
        ""
        "1")
