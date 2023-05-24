set(LIBNAME fs)

file(GLOB_RECURSE FS_SOURCES
    ./proc/*.c
    ./ramfs/*.c
    ./romfs/*.c
    ./sysfs/*.c
    ./sysv/*.c
    ./pci/*.c
    )

file(GLOB SOURCES ./*.c)

file(GLOB_RECURSE HEADERS ./*.h)

source_group("Header Files" FILES ${HEADERS})
source_group("Source Files" FILES ${FS_SOURCES} ${SOURCES} ${ASM_SOURCES})

add_library(${LIBNAME} ${FS_SOURCES} ${SOURCES} ${HEADERS})