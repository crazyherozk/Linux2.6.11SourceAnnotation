set(LIBNAME drivers)

file(GLOB_RECURSE SOURCES
    ./base/*.c
    ./block/*.c
    #./char/*.c
    ./crypto/*.c
    ./net/*.c
    ./pci/*.c
    )

file(GLOB_RECURSE HEADERS ./*.h)

source_group("Header Files" FILES ${HEADERS})
source_group("Source Files" FILES ${SOURCES} ${ASM_SOURCES})

add_library(${LIBNAME} ${SOURCES} ${HEADERS})