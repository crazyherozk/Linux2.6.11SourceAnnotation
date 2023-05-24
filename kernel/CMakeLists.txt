set(LIBNAME kernel)

file(GLOB_RECURSE IRQ_SOURCES ./irp/*.c)
file(GLOB SOURCES ./*.c)

file(GLOB_RECURSE HEADERS
    ./*.h
    ../include/*.h
    )

source_group("Header Files" FILES ${HEADERS})
source_group("Source Files" FILES ${SOURCES} ${IRQ_SOURCES})

add_library(${LIBNAME} ${SOURCES} ${IRQ_SOURCES} ${HEADERS})