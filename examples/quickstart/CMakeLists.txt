cmake_minimum_required(VERSION 3.15)
project(lsx_quickstart LANGUAGES CXX)

option(LSX_USE_INSTALLED "Use an installed liblsx SDK instead of local sources" OFF)
if(LSX_USE_INSTALLED)
    find_package(lsx CONFIG REQUIRED COMPONENTS core)
else()
    set(LOCAL_LIBLSX_SOURCE "${CMAKE_CURRENT_LIST_DIR}/../.." CACHE PATH "Path to the liblsx source root")
    if(NOT EXISTS "${LOCAL_LIBLSX_SOURCE}/src/Config/ConfigStore.cpp")
        message(FATAL_ERROR "Set LOCAL_LIBLSX_SOURCE to the liblsx source root, or use LSX_USE_INSTALLED=ON for an installed SDK.")
    endif()
    add_subdirectory("${LOCAL_LIBLSX_SOURCE}" liblsx EXCLUDE_FROM_ALL)
endif()

add_executable(lsx_quickstart main.cpp)
target_compile_features(lsx_quickstart PRIVATE cxx_std_17)
# Prefer the static library when both variants are available.
if(TARGET lsx::static)
    target_link_libraries(lsx_quickstart PRIVATE lsx::static)
else()
    target_link_libraries(lsx_quickstart PRIVATE lsx::shared)
    if(WIN32)
        add_custom_command(TARGET lsx_quickstart POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "$<TARGET_FILE:lsx::shared>" "$<TARGET_FILE_DIR:lsx_quickstart>" VERBATIM)
    endif()
endif()

enable_testing()
add_test(NAME quickstart COMMAND lsx_quickstart)
