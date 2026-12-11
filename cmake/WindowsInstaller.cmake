# Build the installer from CPack's exact staging tree before it becomes the portable ZIP.
if(CPACK_PROCGLASS_ZIP_ONLY)
    return()
endif()
find_program(powershell NAMES pwsh REQUIRED)
execute_process(
    COMMAND "${powershell}" -NoProfile -File "${CMAKE_CURRENT_LIST_DIR}/../tools/ci/buildWindowsMsi.ps1"
            -Payload "${CPACK_TEMPORARY_DIRECTORY}" -BuildDir "${CPACK_PROCGLASS_BUILD_DIR}"
            -DistDir "${CPACK_PACKAGE_DIRECTORY}" -WixDir "${CPACK_PROCGLASS_WIX_DIR}"
    COMMAND_ERROR_IS_FATAL ANY
)
