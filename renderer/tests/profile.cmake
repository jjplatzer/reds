foreach(name first second)
    execute_process(COMMAND "${GENERATOR}" "${OUT}/${name}.icc" COMMAND_ERROR_IS_FATAL ANY)
endforeach()
execute_process(COMMAND "${CMAKE_COMMAND}" -E compare_files "${OUT}/first.icc" "${OUT}/second.icc"
                COMMAND_ERROR_IS_FATAL ANY)
