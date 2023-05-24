set(LIBNAME mm)

file(GLOB_RECURSE SOURCES ./*.c)
file(GLOB_RECURSE HEADERS ./*.h)

source_group("Header Files" FILES ${HEADERS})
source_group("Source Files" FILES ${SOURCES})

add_library(${LIBNAME} ${SOURCES} ${HEADERS})