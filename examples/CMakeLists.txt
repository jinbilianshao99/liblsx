# One runnable example per module; example_check also executes each test group
# exactly once. Do not alias a module's tests as a second passing example.
file(GLOB sources CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/example_*.cpp")
if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
    list(FILTER sources EXCLUDE REGEX "/example_(bus|datatransfer)[.]cpp$")
endif()
if(WIN32)
    list(FILTER sources EXCLUDE REGEX "/example_(ipc|memory|logger|config)[.]cpp$")
endif()
set(example_targets "")
foreach(src IN LISTS sources)
    get_filename_component(tgt "${src}" NAME_WE)
    add_executable(${tgt} "${src}")
    list(APPEND example_targets ${tgt})
    lsx_warnings(${tgt})
    target_link_libraries(${tgt} PRIVATE ${LSX_SUPPORT_LIBRARY})
    add_test(NAME ${tgt} COMMAND ${tgt})
    set_tests_properties(${tgt} PROPERTIES LABELS examples TIMEOUT 30 SKIP_RETURN_CODE 77)
    if(tgt MATCHES "^example_(bus|datatransfer|ipc|memory|websocket)$")
        set_tests_properties(${tgt} PROPERTIES RUN_SERIAL TRUE)
    endif()
endforeach()

# A packaged smoke program can be installed without adding executables to a
# regular library installation. The example itself builds with all the others.
install(TARGETS example_websocket RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}"
        COMPONENT Examples EXCLUDE_FROM_ALL)
add_custom_target(example_all DEPENDS ${example_targets})
add_custom_target(example_check
    COMMAND ${CMAKE_COMMAND} -P "${PROJECT_SOURCE_DIR}/cmake/check-example-index.cmake"
    COMMAND ${CMAKE_CTEST_COMMAND} --output-on-failure -C "$<CONFIG>" -L "^(examples|lsx_test)$"
    DEPENDS ${example_targets} ${LSX_TEST_RUNNERS}
    WORKING_DIRECTORY "${PROJECT_BINARY_DIR}"
    VERBATIM)
