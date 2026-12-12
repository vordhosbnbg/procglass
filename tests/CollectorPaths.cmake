# The staged ELF contains complete BPF objects, including their own debug records.
file(READ "${collector}" bytes HEX)
foreach(path IN ITEMS "${sourceDir}" "${buildDir}")
    string(HEX "${path}" prefix)
    string(FIND "${bytes}" "${prefix}" offset)
    if(NOT offset EQUAL -1)
        message(FATAL_ERROR "Staged collector embeds the local path ${path}")
    endif()
endforeach()
