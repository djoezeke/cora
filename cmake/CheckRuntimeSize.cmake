# Invoked by CTest to enforce 0 bytes of .data and .bss in libmylang_rt.a
set(RT_ARCHIVE "${CMAKE_ARGV3}")
set(SIZE_BIN "${CMAKE_ARGV4}")

execute_process(
    COMMAND "${SIZE_BIN}" "${RT_ARCHIVE}"
    OUTPUT_VARIABLE SIZE_OUT
    RESULT_VARIABLE SIZE_RES
)

if(NOT SIZE_RES EQUAL 0)
    message(FATAL_ERROR "Failed to run ${SIZE_BIN} on ${RT_ARCHIVE}")
endif()

# Parse Berkeley format output lines: text  data  bss  dec  hex  filename
string(REGEX MATCHALL "[0-9]+[ \t]+[0-9]+[ \t]+[0-9]+" ROWS "${SIZE_OUT}")
foreach(ROW IN LISTS ROWS)
    string(REGEX MATCHALL "[0-9]+" COLS "${ROW}")
    list(GET COLS 1 DATA_BYTES)
    list(GET COLS 2 BSS_BYTES)
    if(NOT DATA_BYTES EQUAL 0 OR NOT BSS_BYTES EQUAL 0)
        message(FATAL_ERROR "Runtime static RAM violation in ${RT_ARCHIVE}:\n${SIZE_OUT}")
    endif()
endforeach()
