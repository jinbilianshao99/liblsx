# Build the core runner separately: a portable WS-only build must not compile
# POSIX test sources or link the core library.
file(GLOB core_tests CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/test_*.cpp")
list(FILTER core_tests EXCLUDE REGEX "/test_websocket[.]cpp$")
if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
    list(FILTER core_tests EXCLUDE REGEX "/test_(bus|interfaces)[.]cpp$")
endif()
if(WIN32)
    list(FILTER core_tests EXCLUDE REGEX "/test_(ipc|memory|logger|config|configstore)[.]cpp$")
endif()
add_executable(lsx_tests ${core_tests})
lsx_warnings(lsx_tests)
target_link_libraries(lsx_tests PRIVATE ${LSX_SUPPORT_LIBRARY})
set(runners lsx_tests)

# Socket tests can be skipped individually when a platform prerequisite is
# missing. Keep a failure in any other case visible, and never run a case twice.
set(deep_sources "")
foreach(src IN LISTS core_tests)
    get_filename_component(filename "${src}" NAME)
    if(filename MATCHES "^test_(ipc|datatransfer)[.]cpp$")
        set(group "${CMAKE_MATCH_1}")
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${src}")
        file(STRINGS "${src}" declarations REGEX "^[ \t]*LSX_TEST[ \t]*[(]")
        if(NOT declarations)
            message(FATAL_ERROR "No test declarations found in ${filename}")
        endif()
        foreach(decl IN LISTS declarations)
            if(NOT decl MATCHES "LSX_TEST[ \t]*[(][ \t]*([a-zA-Z0-9_]+)[ \t]*,[ \t]*([a-zA-Z0-9_]+)[ \t]*[)]")
                message(FATAL_ERROR "Invalid LSX_TEST declaration in ${filename}: ${decl}")
            endif()
            set(case "${CMAKE_MATCH_1}.${CMAKE_MATCH_2}")
            add_test(NAME "lsx_${case}" COMMAND lsx_tests "${case}")
            set_tests_properties("lsx_${case}" PROPERTIES LABELS "lsx_test;core;${group}"
                                 RUN_SERIAL TRUE TIMEOUT 30 SKIP_RETURN_CODE 77)
        endforeach()
    elseif(NOT filename STREQUAL "test_main.cpp")
        list(APPEND deep_sources "${filename}")
    endif()
endforeach()
add_test(NAME lsx_deep_tests COMMAND lsx_tests ${deep_sources})
set_tests_properties(lsx_deep_tests PROPERTIES LABELS "lsx_test;core" TIMEOUT 120 RUN_SERIAL TRUE SKIP_RETURN_CODE 77)

if(ENABLE_WEBSOCKET)
    add_executable(lsx_websocket_tests test_main.cpp test_websocket.cpp)
    lsx_warnings(lsx_websocket_tests)
    target_link_libraries(lsx_websocket_tests PRIVATE ${LSX_WEBSOCKET_LIBRARY})
    add_test(NAME lsx_websocket_tests COMMAND lsx_websocket_tests)
    set_tests_properties(lsx_websocket_tests PROPERTIES LABELS "lsx_test;websocket"
                         TIMEOUT 60 RUN_SERIAL TRUE SKIP_RETURN_CODE 77)
    list(APPEND runners lsx_websocket_tests)
endif()
add_custom_target(run_tests
        COMMAND ${CMAKE_CTEST_COMMAND} --output-on-failure -C "$<CONFIG>" -L "^lsx_test$"
        DEPENDS ${runners}
        WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
        VERBATIM)
set(LSX_TEST_RUNNERS "${runners}" PARENT_SCOPE)
