cmake_minimum_required(VERSION 3.0)
project(linux-2.6)

include_directories(
    ${PROJECT_SOURCE_DIR}/include
    ${PROJECT_SOURCE_DIR}/arch/i386/include
    ${PROJECT_SOURCE_DIR}/include/uapi
    ${PROJECT_SOURCE_DIR}/arch/i386/include/uapi
    ${PROJECT_SOURCE_DIR}/security/selinux/include
    )

add_definitions(
    -D__KERNEL__ -D__linux__ -D__KSYM_DEPS__
    -D__EXPORTED_HEADERS__ -DEXPORT_ACPI_INTERFACES
    )

#include_directories(SYSTEM ${PROJECT_SOURCE_DIR}/../sysroot/linux)
#include_directories(SYSTEM ${PROJECT_SOURCE_DIR}/../sysroot/linux/x86_64-linux-gnu)

add_subdirectory(mm)
add_subdirectory(fs)
add_subdirectory(ipc)
add_subdirectory(net)
add_subdirectory(lib)
add_subdirectory(arch)
add_subdirectory(init)
add_subdirectory(kernel)
add_subdirectory(drivers)
add_subdirectory(security)