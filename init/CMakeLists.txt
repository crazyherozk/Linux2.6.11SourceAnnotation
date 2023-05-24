set(LIBNAME init)

file(GLOB SOURCES ./*.c)
file(GLOB_RECURSE HEADERS ./*.h)

source_group("Header Files" FILES ${HEADERS})
source_group("Source Files" FILES ${SOURCES} ${ASM_SOURCES})

add_library(${LIBNAME} ${SOURCES} ${HEADERS})