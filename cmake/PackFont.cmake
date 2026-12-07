execute_process(COMMAND "${packer}" "${font}" "${name}" OUTPUT_FILE "${output}.tmp" COMMAND_ERROR_IS_FATAL ANY)
file(RENAME "${output}.tmp" "${output}")
