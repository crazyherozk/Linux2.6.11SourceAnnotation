set(LIBNAME net)

file(GLOB_RECURSE NET_SOURCES
    ./core/*.c
    ./ipv4/*.c
    ./netlink/*.c
    ./packet/*.c
    ./ethernet/*.c
)

file(GLOB SOURCES ./*.c)
file(GLOB_RECURSE HEADERS ./*.h)

source_group("Header Files" FILES ${HEADERS})
source_group("Source Files" FILES ${SOURCES} ${NET_SOURCES})

add_library(${LIBNAME} ${SOURCES} ${NET_SOURCES} ${HEADERS})