set(LIBNAME security)

file(GLOB_RECURSE SE_SOURCES ./keys/*.c ./selinux/*.c)
file(GLOB SOURCES ./*.c)
file(GLOB_RECURSE HEADERS ./*.h)

source_group("Header Files" FILES ${HEADERS})
source_group("Source Files" FILES ${SOURCES} ${SE_SOURCES})

add_library(${LIBNAME} ${SE_SOURCES} ${SOURCES} ${HEADERS})