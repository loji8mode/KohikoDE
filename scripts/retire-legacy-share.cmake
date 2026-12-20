execute_process(
    COMMAND sh "${CMAKE_CURRENT_LIST_DIR}/retire-legacy-share.sh"
        "$ENV{DESTDIR}" "${CMAKE_INSTALL_PREFIX}"
    RESULT_VARIABLE cleanup
)
if(NOT cleanup STREQUAL "0")
    message(FATAL_ERROR "Failed to retire the obsolete 0.23.7 capture files: ${cleanup}")
endif()
