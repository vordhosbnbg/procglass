# Both private inputs must yield the same reviewed profile. Only the template
# path requires Python and the recorded topology during configuration.
if(PROCGLASS_WINDOWS_PM_PROFILE AND PROCGLASS_WINDOWS_PM_TEMPLATE)
    message(FATAL_ERROR "Choose either the private NVIDIA profile or the template, not both")
endif()
if(NOT MSVC OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8 OR PROCGLASS_WINDOWS_PACKAGE OR PROCGLASS_WINDOWS_CUPTI_DLL)
    message(FATAL_ERROR "Direct NVIDIA sampling requires a private x64 MSVC build, no packaging and no CUPTI backend")
endif()

function(configureWindowsCounters)
    if(PROCGLASS_WINDOWS_PM_TEMPLATE)
        if(NOT IS_ABSOLUTE "${PROCGLASS_WINDOWS_PM_TEMPLATE}")
            message(FATAL_ERROR "The private NVIDIA template requires an absolute path")
        endif()
        find_package(Python3 3.10 REQUIRED COMPONENTS Interpreter)
        set(tools "${PROJECT_SOURCE_DIR}/tools")
        set(evidence "${PROJECT_SOURCE_DIR}/docs/performance")
        set(layout "${evidence}/windows-nvidia-layout-0.18.10.json")
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
            "${PROCGLASS_WINDOWS_PM_TEMPLATE}" "${layout}" "${evidence}/windows-nvidia-topology-0.18.8.zip"
            "${tools}/windowsPmProgram.py" "${tools}/windowsPmTopology.py" "${tools}/windowsPmPackets.py"
            "${tools}/windowsPmCalibration.py" "${tools}/windowsPmWorkers.py")

        # The offline generator creates new files exclusively. Only stage the
        # exact bytes checked here, even when reconfiguring an existing build.
        string(RANDOM LENGTH 16 token)
        set(prefix "${CMAKE_CURRENT_BINARY_DIR}/CMakeFiles/pm-${token}")
        execute_process(COMMAND "${Python3_EXECUTABLE}" -I -B "${tools}/windowsPmProgram.py"
            generate "${PROCGLASS_WINDOWS_PM_TEMPLATE}" "${layout}" "${prefix}.inc"
            --layout-header "${prefix}-layout.inc" --seed-header "${prefix}-seed.inc"
            RESULT_VARIABLE result OUTPUT_QUIET)
        if(NOT result STREQUAL "0")
            message(FATAL_ERROR "Failed to generate the private NVIDIA counter configuration")
        endif()
        file(READ "${prefix}.inc" directProfile LIMIT 150000)
        file(READ "${prefix}-layout.inc" directLayout LIMIT 4096)
        file(READ "${prefix}-seed.inc" directSeed LIMIT 8192)
        file(REMOVE "${prefix}.inc" "${prefix}-layout.inc" "${prefix}-seed.inc")
        string(SHA256 seedDigest "${directSeed}")
        if(NOT seedDigest STREQUAL "5e1b7724e70a893a5389f853e580f9115aa1fc4c37f71392b2756b7e42e0a30f")
            message(FATAL_ERROR "Unrecognized NVIDIA counter template")
        endif()
        file(CONFIGURE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/direct/WindowsCounterSeed.inc"
            CONTENT "${directSeed}" @ONLY)
        string(SHA256 layoutDigest "${directLayout}")
        if(NOT layoutDigest STREQUAL "3ebf19ff5d8e3a39ea248fb89782ffeb02d17f923120078d4e5ba2216aa9cf2d")
            message(FATAL_ERROR "Unrecognized NVIDIA counter layout")
        endif()
        file(CONFIGURE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/direct/WindowsCounterLayout.inc"
            CONTENT "${directLayout}" @ONLY)
        add_compile_definitions(PROCGLASS_WINDOWS_GENERATED)
    else()
        if(NOT IS_ABSOLUTE "${PROCGLASS_WINDOWS_PM_PROFILE}")
            message(FATAL_ERROR "The private NVIDIA profile requires an absolute path")
        endif()
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${PROCGLASS_WINDOWS_PM_PROFILE}")
        file(READ "${PROCGLASS_WINDOWS_PM_PROFILE}" directProfile LIMIT 150000)
    endif()
    string(SHA256 directDigest "${directProfile}")
    if(NOT directDigest STREQUAL "92faa2112e60ea17c2b59ac79e7771b2d936fdb1db920fddba83dd92dd5bab0a")
        message(FATAL_ERROR "Unrecognized Windows NVIDIA counter profile")
    endif()
    file(CONFIGURE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/direct/WindowsCounterProfile.inc"
        CONTENT "${directProfile}" @ONLY)
endfunction()

configureWindowsCounters()
