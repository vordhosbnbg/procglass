if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
    message(FATAL_ERROR "The BPF workload collector requires Linux")
endif()

include(GNUInstallDirs)
find_package(PkgConfig REQUIRED)
pkg_check_modules(CollectorSystem REQUIRED IMPORTED_TARGET libelf zlib libsystemd)
find_program(collectorMake NAMES gmake make REQUIRED)
find_program(collectorClang NAMES clang REQUIRED)

set(libbpfSource "${PROJECT_SOURCE_DIR}/external/libbpf")
if(NOT EXISTS "${libbpfSource}/src/Makefile")
    message(FATAL_ERROR "Initialize the pinned libbpf submodule with git submodule update --init external/libbpf")
endif()

set(collectorBuild "${CMAKE_CURRENT_BINARY_DIR}/collector")
if(PROCGLASS_OPTIMIZE_PACKAGE_SIZE)
    set(libbpfBuild "${collectorBuild}/libbpf-thinlto")
    string(JOIN " " libbpfSizeOptions ${packageCompileOptions} -flto=thin)
else()
    set(libbpfBuild "${collectorBuild}/libbpf")
    set(libbpfSizeOptions "")
endif()
set(libbpfHeaders "${libbpfBuild}/include")
file(MAKE_DIRECTORY "${libbpfHeaders}")
file(GLOB libbpfInputs CONFIGURE_DEPENDS "${libbpfSource}/src/*" "${libbpfSource}/include/*/*.h"
    "${libbpfSource}/include/uapi/linux/*.h")
set(libbpfArchive "${libbpfBuild}/obj/libbpf.a")
# Make splits OBJDIR into words when forming targets. Run the upstream Makefile
# in a private copy so its targets stay relative even when either root has spaces.
add_custom_command(OUTPUT "${libbpfArchive}" "${libbpfHeaders}/bpf/bpf_helpers.h"
    COMMAND "${CMAKE_COMMAND}" -E rm -rf "${libbpfBuild}"
    COMMAND "${CMAKE_COMMAND}" -E copy_directory "${libbpfSource}/src" "${libbpfBuild}/source/src"
    COMMAND "${CMAKE_COMMAND}" -E copy_directory "${libbpfSource}/include" "${libbpfBuild}/source/include"
    COMMAND "${CMAKE_COMMAND}" -E env "PKG_CONFIG=${PKG_CONFIG_EXECUTABLE}"
        "${collectorMake}" -C "${libbpfBuild}/source/src" "CC=${CMAKE_C_COMPILER}" "AR=${CMAKE_AR}"
        "EXTRA_CFLAGS=${libbpfSizeOptions}" BUILD_STATIC_ONLY=1 OBJDIR=../../obj INCLUDEDIR=../../include
        all install_headers
    DEPENDS ${libbpfInputs}
    VERBATIM)

set(bpfSource "${PROJECT_SOURCE_DIR}/src/collect/linux/bpf")
if(CMAKE_C_BYTE_ORDER STREQUAL "BIG_ENDIAN")
    set(bpfTarget bpfeb)
else()
    set(bpfTarget bpfel)
endif()
function(bundleCollectorProgram name source rows)
    set(object "${collectorBuild}/${name}.bpf.o")
    set(header "${collectorBuild}/${name}Bpf.inc")
    # Clang reopens the remapped source to include line text in BTF diagnostics.
    # Compile from the source root so those relative paths still resolve.
    add_custom_command(OUTPUT "${object}"
        COMMAND "${collectorClang}" -target "${bpfTarget}" -O2 -g -Wall -Wextra -Werror
            "-ffile-prefix-map=${PROJECT_SOURCE_DIR}=." "-ffile-prefix-map=${PROJECT_BINARY_DIR}=./build"
            "-I${libbpfHeaders}" ${ARGN} -c "${bpfSource}/${source}.bpf.c" -o "${object}"
        WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}"
        DEPENDS "${bpfSource}/${source}.bpf.c" "${bpfSource}/${rows}" "${libbpfHeaders}/bpf/bpf_helpers.h"
        VERBATIM)
    add_custom_command(OUTPUT "${header}"
        COMMAND "${CMAKE_COMMAND}" "-Dinput=${object}" "-Doutput=${header}" -P "${PROJECT_SOURCE_DIR}/cmake/PackBytes.cmake"
        DEPENDS "${object}" "${PROJECT_SOURCE_DIR}/cmake/PackBytes.cmake"
        VERBATIM)
    set("${name}Header" "${header}" PARENT_SCOPE)
endfunction()
bundleCollectorProgram(Tasks Tasks TaskRow.h)
bundleCollectorProgram(TasksResident Tasks TaskRow.h -DPROCGLASS_TASK_RESIDENT)
bundleCollectorProgram(TasksBatch Tasks TaskRow.h -DPROCGLASS_TASK_RESIDENT -DPROCGLASS_TASK_BATCH)
bundleCollectorProgram(Runtime Runtime RuntimeRows.h)
bundleCollectorProgram(DrmFiles DrmFiles DrmRow.h)
bundleCollectorProgram(BlockIo DeviceIo DeviceRows.h)
bundleCollectorProgram(NetworkIo DeviceIo DeviceRows.h -DPROCGLASS_NETWORK)

add_executable(procglass-collector src/collect/linux/CollectorMain.cpp src/collect/linux/TaskIterator.cpp
    src/collect/linux/SchedulerEvents.cpp src/collect/linux/DeviceIo.cpp "${libbpfArchive}" "${TasksHeader}" "${TasksResidentHeader}" "${TasksBatchHeader}" "${RuntimeHeader}"
    "${BlockIoHeader}" "${NetworkIoHeader}" "${DrmFilesHeader}")
target_include_directories(procglass-collector PRIVATE "${collectorBuild}")
target_include_directories(procglass-collector SYSTEM PRIVATE "${libbpfHeaders}")
target_link_libraries(procglass-collector PRIVATE procglass_linux "${libbpfArchive}" PkgConfig::CollectorSystem)
target_compile_definitions(procglass-collector PRIVATE PROCGLASS_VERSION="${PROJECT_VERSION}")
configureProcGlassTarget(procglass-collector)
if(PROCGLASS_OPTIMIZE_PACKAGE_SIZE)
    target_compile_options(procglass-collector PRIVATE -flto=thin)
    target_link_options(procglass-collector PRIVATE -flto=thin)
endif()

configure_file("${PROJECT_SOURCE_DIR}/packaging/systemd/procglass-collector.service.in"
    "${collectorBuild}/procglass-collector.service" @ONLY)
install(TARGETS procglass-collector RUNTIME DESTINATION "${CMAKE_INSTALL_LIBEXECDIR}" COMPONENT Collector)
install(FILES "${collectorBuild}/procglass-collector.service"
    "${PROJECT_SOURCE_DIR}/packaging/systemd/procglass-collector.socket"
    DESTINATION "${CMAKE_INSTALL_LIBDIR}/systemd/system" COMPONENT Collector)
install(FILES "${PROJECT_SOURCE_DIR}/packaging/systemd/procglass-collector.conf"
    DESTINATION "${CMAKE_INSTALL_LIBDIR}/sysusers.d" COMPONENT Collector)
install(FILES "${libbpfSource}/LICENSE.BSD-2-Clause" "${libbpfSource}/LICENSE.LGPL-2.1-only"
    DESTINATION "${CMAKE_INSTALL_DATADIR}/licenses/procglass-collector/libbpf" COMPONENT Collector)
install(FILES "${PROJECT_SOURCE_DIR}/LICENSE" DESTINATION "${CMAKE_INSTALL_DATADIR}/licenses/procglass-collector"
    COMPONENT Collector)
