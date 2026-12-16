# Only the explicit legacy template importer needs Python. The standard
# backend expands the checked-in seed and layout with the native assembler.
if((PROCGLASS_WINDOWS_PM_PROFILE AND windowsGenerated) OR
   (PROCGLASS_WINDOWS_PM_TEMPLATE AND PROCGLASS_WINDOWS_PM_INPUT_DIR) OR
   (windowsBuiltin AND (PROCGLASS_WINDOWS_PM_TEMPLATE OR PROCGLASS_WINDOWS_PM_INPUT_DIR)))
    message(FATAL_ERROR "Choose one private NVIDIA profile, template, input directory or built-in GA102 generator")
endif()
if(NOT CMAKE_SIZEOF_VOID_P EQUAL 8 OR PROCGLASS_WINDOWS_CUPTI_DLL OR (NOT MSVC AND NOT windowsBuiltin))
    message(FATAL_ERROR "Direct NVIDIA sampling requires x64 and no CUPTI backend. Private inputs require MSVC.")
endif()

# A generated package must never pick up an identity-bearing private
# profile left by an earlier configuration of the same build directory.
set(windowsCounterDir "${CMAKE_CURRENT_BINARY_DIR}/direct")
if(windowsBuiltin)
    string(APPEND windowsCounterDir "/ampere")
endif()

function(configureWindowsCounters)
    set(expectedProfile "92faa2112e60ea17c2b59ac79e7771b2d936fdb1db920fddba83dd92dd5bab0a")
    if(PROCGLASS_WINDOWS_PM_TEMPLATE)
        find_package(Python3 3.10 REQUIRED COMPONENTS Interpreter)
        set(tools "${PROJECT_SOURCE_DIR}/tools")
        set(evidence "${PROJECT_SOURCE_DIR}/docs/performance")
        set(layout "${evidence}/windows-nvidia-layout-0.18.10.json")
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
            "${layout}" "${evidence}/windows-nvidia-topology-0.18.8.zip"
            "${tools}/windowsPmProgram.py" "${tools}/windowsPmTopology.py" "${tools}/windowsPmPackets.py"
            "${tools}/windowsPmCalibration.py" "${tools}/windowsPmWorkers.py" "${tools}/windowsGpu.py")

        string(RANDOM LENGTH 16 token)
        set(prefix "${CMAKE_CURRENT_BINARY_DIR}/CMakeFiles/pm-${token}")
        if(NOT IS_ABSOLUTE "${PROCGLASS_WINDOWS_PM_TEMPLATE}")
            message(FATAL_ERROR "The private NVIDIA template requires an absolute path")
        endif()
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${PROCGLASS_WINDOWS_PM_TEMPLATE}")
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
    elseif(windowsBuiltin OR PROCGLASS_WINDOWS_PM_INPUT_DIR)
        set(expectedProfile "8b7bcc5e541123b5c031ef6517767180ea428f1f93997d9f1cd551633f6545f6")
        set(kinds Layout Seed)
        if(windowsBuiltin)
            set(inputDir "${PROJECT_SOURCE_DIR}/src/collect/windows/ampere")
        else()
            if(NOT IS_ABSOLUTE "${PROCGLASS_WINDOWS_PM_INPUT_DIR}")
                message(FATAL_ERROR "The private NVIDIA input directory requires an absolute path")
            endif()
            set(inputDir "${PROCGLASS_WINDOWS_PM_INPUT_DIR}")
            list(APPEND kinds Profile)
        endif()
        # Read data only. No compiler include path points at the supplied directory.
        foreach(kind IN LISTS kinds)
            set(header "${inputDir}/WindowsCounter${kind}.inc")
            set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${header}")
            file(READ "${header}" direct${kind} LIMIT 150000)
        endforeach()
    endif()
    if(windowsGenerated)
        string(SHA256 seedDigest "${directSeed}")
        if(NOT seedDigest STREQUAL "5e1b7724e70a893a5389f853e580f9115aa1fc4c37f71392b2756b7e42e0a30f")
            message(FATAL_ERROR "Unrecognized NVIDIA counter template")
        endif()
        file(CONFIGURE OUTPUT "${windowsCounterDir}/WindowsCounterSeed.inc"
            CONTENT "${directSeed}" @ONLY NEWLINE_STYLE LF)
        string(SHA256 layoutDigest "${directLayout}")
        if(NOT layoutDigest STREQUAL "3ebf19ff5d8e3a39ea248fb89782ffeb02d17f923120078d4e5ba2216aa9cf2d")
            message(FATAL_ERROR "Unrecognized NVIDIA counter layout")
        endif()
        file(CONFIGURE OUTPUT "${windowsCounterDir}/WindowsCounterLayout.inc"
            CONTENT "${directLayout}" @ONLY NEWLINE_STYLE LF)
        add_compile_definitions(PROCGLASS_WINDOWS_GENERATED)
    else()
        if(NOT IS_ABSOLUTE "${PROCGLASS_WINDOWS_PM_PROFILE}")
            message(FATAL_ERROR "The private NVIDIA profile requires an absolute path")
        endif()
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${PROCGLASS_WINDOWS_PM_PROFILE}")
        file(READ "${PROCGLASS_WINDOWS_PM_PROFILE}" directProfile LIMIT 150000)
    endif()
    set(header "${windowsCounterDir}/WindowsCounterProfile.inc")
    if(windowsBuiltin)
        add_executable(procglass_windows_pm_reference tools/windowsPmReference.cpp)
        target_include_directories(procglass_windows_pm_reference PRIVATE src "${windowsCounterDir}")
        configureProcGlassTarget(procglass_windows_pm_reference)
        set(verify "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/WindowsCounterReference.cmake")
        add_custom_command(OUTPUT "${header}"
            COMMAND "${CMAKE_COMMAND}" "-Dgenerator=$<TARGET_FILE:procglass_windows_pm_reference>"
                "-Dheader=${header}" "-Dexpected=${expectedProfile}" -P "${verify}"
            DEPENDS procglass_windows_pm_reference "${verify}"
            COMMENT "Generating and verifying the Windows Ampere counter reference" VERBATIM)
        add_custom_target(procglass_windows_pm_headers DEPENDS "${header}")
    else()
        string(SHA256 directDigest "${directProfile}")
        if(NOT directDigest STREQUAL expectedProfile)
            message(FATAL_ERROR "Unrecognized Windows NVIDIA counter profile")
        endif()
        file(CONFIGURE OUTPUT "${header}" CONTENT "${directProfile}" @ONLY NEWLINE_STYLE LF)
    endif()
endfunction()

function(useWindowsCounterProfile target)
    if(windowsBuiltin)
        add_dependencies(${target} procglass_windows_pm_headers)
    endif()
    target_include_directories(${target} PRIVATE "${windowsCounterDir}")
    target_compile_definitions(${target} PRIVATE PROCGLASS_DIRECT_PROFILE=1)
endfunction()

configureWindowsCounters()
