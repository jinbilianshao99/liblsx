# Keep tests/test_*.cpp forwarding files usable for old direct builds.
# Compile the actual sources once so CTest sees the real case declarations.
file(GLOB core_tests CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/../examples/test_*.cpp")
list(APPEND core_tests "${CMAKE_CURRENT_SOURCE_DIR}/test_main.cpp")
if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
    list(FILTER core_tests EXCLUDE REGEX "/test_bus[.]cpp$")
endif()
if(WIN32)
    list(FILTER core_tests EXCLUDE REGEX "/test_ipc[.]cpp$")
endif()
add_executable(lsx_tests ${core_tests})
lsx_warnings(lsx_tests)
target_link_libraries(lsx_tests PRIVATE ${LSX_SUPPORT_LIBRARY})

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
            # Keep LAN tests separate; test bodies also check LSX_ENABLE_LAN_TESTS.
            # Keep them out of run_tests and the normal module/core labels.
            if(case STREQUAL "Udp.BroadcastSendSucceeds" OR case STREQUAL "Udp.MulticastJoinAndSend")
                set(case_labels "lan")
            else()
                set(case_labels "lsx_test;core;${group}")
            endif()
            set_tests_properties("lsx_${case}" PROPERTIES LABELS "${case_labels}"
                                 RUN_SERIAL TRUE TIMEOUT 30 SKIP_RETURN_CODE 77)
        endforeach()
    elseif(filename STREQUAL "test_websocket.cpp")
        # Keep a focused CTest entry, not a separate executable or library.
        add_test(NAME lsx_websocket_tests COMMAND lsx_tests "${filename}")
        set_tests_properties(lsx_websocket_tests PROPERTIES LABELS "lsx_test;core;websocket"
                             TIMEOUT 60 RUN_SERIAL TRUE SKIP_RETURN_CODE 77)
    elseif(NOT filename STREQUAL "test_main.cpp")
        list(APPEND deep_sources "${filename}")
    endif()
endforeach()
add_test(NAME lsx_deep_tests COMMAND lsx_tests ${deep_sources})
set_tests_properties(lsx_deep_tests PROPERTIES LABELS "lsx_test;core" TIMEOUT 120 RUN_SERIAL TRUE SKIP_RETURN_CODE 77)

add_custom_target(run_tests
        COMMAND ${CMAKE_CTEST_COMMAND} --output-on-failure -C "$<CONFIG>" -L "^lsx_test$"
        DEPENDS lsx_tests
        WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
        VERBATIM)
set(lsx_runners lsx_tests)
option(LSX_TEST_SQLITE "Also test the optional SQLiteDB and ConfigServer adapters" OFF)
if(LSX_TEST_SQLITE)
    find_package(SQLite3 REQUIRED)
    foreach(adapter IN ITEMS sqlite_regression config_server_regression)
        add_executable(${adapter} ../examples/optional/${adapter}.cpp)
        target_link_libraries(${adapter} PRIVATE ${LSX_SUPPORT_LIBRARY} SQLite::SQLite3)
        if(MSVC)
            target_compile_options(${adapter} PRIVATE /utf-8)
        endif()
        add_test(NAME lsx_${adapter} COMMAND ${adapter})
        set_tests_properties(lsx_${adapter} PROPERTIES LABELS "lsx_test;optional" TIMEOUT 45 RUN_SERIAL TRUE)
        list(APPEND lsx_runners ${adapter})
    endforeach()
endif()
add_dependencies(run_tests ${lsx_runners})
set(LSX_TEST_RUNNERS ${lsx_runners} PARENT_SCOPE)
