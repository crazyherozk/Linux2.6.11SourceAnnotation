set(LIBNAME arch)

file(GLOB_RECURSE SOURCES
    ./i386/kernel/*.c
    ./i386/lib/*.c
    ./i386/mach-default/*.c
    ./i386/mm/*.c
    ./i386/pci/*.c
    )

file(GLOB_RECURSE ASM_SOURCES ./i386/*.S)

file(GLOB_RECURSE HEADERS ./i386/*.h)

source_group("Header Files" FILES ${HEADERS})
source_group("Source Files" FILES ${SOURCES} ${ASM_SOURCES})

add_library(${LIBNAME} ${SOURCES} ${HEADERS} ${ASM_SOURCES})