cmake_minimum_required(VERSION 3.15)
project(lsx VERSION 0.10.1 DESCRIPTION "LIBLSX - lightweight cross-platform C++ utility library" LANGUAGES C CXX)

# Bump when the binary layout of a public type changes, even for source-compatible releases.
set(LSX_SOVERSION 4 CACHE INTERNAL "liblsx shared library ABI major")
include(GNUInstallDirs)
include(CMakePackageConfigHelpers)
find_package(Threads REQUIRED)

if(CMAKE_CURRENT_SOURCE_DIR STREQUAL CMAKE_SOURCE_DIR AND
   NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# COMPILER_TARGET only labels outputs; select the actual compiler with a toolchain file.
string(TOLOWER "${CMAKE_SYSTEM_PROCESSOR}" lsx_processor)
set(lsx_default_label x86) # historical label for both 32- and 64-bit x86
if(lsx_processor MATCHES "^(arm|aarch64)")
    if(CMAKE_SIZEOF_VOID_P EQUAL 8)
        set(lsx_default_label arm64)
    else()
        set(lsx_default_label arm32)
    endif()
elseif(NOT lsx_processor MATCHES "^(amd64|x86|i[3-6]86|x64)")
    set(lsx_default_label native)
endif()
set(COMPILER_TARGET "${lsx_default_label}" CACHE STRING "Output directory label, not a compiler selector")
if(NOT COMPILER_TARGET MATCHES "^[A-Za-z0-9_][A-Za-z0-9_.+-]*$")
    message(FATAL_ERROR "COMPILER_TARGET must be a single output directory name")
endif()
math(EXPR lsx_word_bits "${CMAKE_SIZEOF_VOID_P} * 8")
message(STATUS "Target: ${CMAKE_SYSTEM_NAME}/${CMAKE_SYSTEM_PROCESSOR} (${lsx_word_bits}-bit)")

# Some 32-bit toolchains require libatomic for the library's 64-bit counters.
include(CheckCXXSourceCompiles)
include(CMakePushCheckState)
cmake_push_check_state(RESET)
set(lsx_atomic_probe "#include <atomic>
#include <cstdint>
std::atomic<std::uint64_t> counter{0};
int main() { return static_cast<int>(++counter); }")
check_cxx_source_compiles("${lsx_atomic_probe}" LSX_ATOMIC64_BUILTIN)
if(NOT LSX_ATOMIC64_BUILTIN)
    set(CMAKE_REQUIRED_LIBRARIES atomic)
    check_cxx_source_compiles("${lsx_atomic_probe}" LSX_ATOMIC64_LIBRARY)
    if(NOT LSX_ATOMIC64_LIBRARY)
        message(FATAL_ERROR "64-bit std::atomic is unavailable; check the selected C++ compiler and sysroot")
    endif()
endif()
cmake_pop_check_state()
set(TARGET_TYPE "both" CACHE STRING "Library variant: both | static | shared")
set_property(CACHE TARGET_TYPE PROPERTY STRINGS both static shared)
if(NOT TARGET_TYPE MATCHES "^(both|static|shared)$")
    message(FATAL_ERROR "TARGET_TYPE must be both, static or shared. For executables set BUILD_EXAMPLES=ON.")
endif()
option(ENABLE_OPENMP "Enable OpenMP parallelism in the core" OFF)
option(ENABLE_TESTS "Build and register the test suite" OFF)
option(BUILD_EXAMPLES "Build module usage examples" OFF)
option(LSX_BUILD_BENCHMARKS "Build offline correctness-checked microbenchmarks" OFF)
if(ENABLE_OPENMP)
    find_package(OpenMP REQUIRED COMPONENTS CXX)
endif()

set(PLATFORM_OUTPUT_DIR "${CMAKE_CURRENT_BINARY_DIR}/${COMPILER_TARGET}")
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY "${PLATFORM_OUTPUT_DIR}/static")
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${PLATFORM_OUTPUT_DIR}/shared")
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${PLATFORM_OUTPUT_DIR}/bin")

file(GLOB_RECURSE core_sources CONFIGURE_DEPENDS src/*.cpp src/*.c)
list(FILTER core_sources EXCLUDE REGEX "/third_party/miniz/miniz_zip[.]c$")
# aes_variants.cpp already compiles all three AES variants in C++ namespaces.
# A standalone aes.c would re-export an unrelated default C implementation.
list(FILTER core_sources EXCLUDE REGEX "/third_party/tiny-AES/aes[.]c$")
if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
    list(FILTER core_sources EXCLUDE REGEX "/Bus/Bus[.]cpp$")
endif()
if(WIN32)
    list(FILTER core_sources EXCLUDE REGEX "/IPC/IpcSocket[.]cpp$")
endif()
if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
    file(GLOB miniz_sources src/third_party/miniz/*.c)
    set_source_files_properties(${miniz_sources} PROPERTIES COMPILE_OPTIONS "-Wno-type-limits")
endif()

# Public module paths support historical flat includes. Do not export private vendor
# paths or a developer's checkout (especially a host SQLite binary distribution).
set(include_root "${CMAKE_CURRENT_SOURCE_DIR}/Include")
set(public_root "$<BUILD_INTERFACE:${include_root}>" "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}/lsx>")
file(GLOB_RECURSE public_headers CONFIGURE_DEPENDS RELATIVE "${include_root}" Include/*.h Include/*.hpp)
list(FILTER public_headers EXCLUDE REGEX "^(third_party/|SQL/SQLite3/sqlite3-)")
set(module_includes "")
foreach(header IN LISTS public_headers)
    get_filename_component(mod "${header}" DIRECTORY)
    if(mod)
        list(APPEND module_includes "$<BUILD_INTERFACE:${include_root}/${mod}>"
             "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}/lsx/${mod}>")
    endif()
endforeach()
list(REMOVE_DUPLICATES module_includes)

function(lsx_warnings target)
    if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
        target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic)
    elseif(MSVC)
        target_compile_options(${target} PRIVATE /utf-8)
    endif()
endfunction()

# Compile each translation unit once even when both .a and .so are requested.
add_library(lsx_objects OBJECT ${core_sources})
target_include_directories(lsx_objects PRIVATE ${public_root} ${module_includes}
        "${include_root}/third_party/tiny-AES" "${include_root}/third_party/miniz")
target_compile_definitions(lsx_objects PRIVATE LSX_LIB_VERSION="${PROJECT_VERSION}" LSX_PRIVATE_MINIZ MINIZ_NO_ARCHIVE_APIS MINIZ_NO_STDIO)
target_link_libraries(lsx_objects PRIVATE Threads::Threads)
# Only vendored miniz uses C. Do not change visibility of public C++ APIs.
set_target_properties(lsx_objects PROPERTIES POSITION_INDEPENDENT_CODE ON C_VISIBILITY_PRESET hidden)
if(WIN32)
    target_compile_definitions(lsx_objects PRIVATE NOMINMAX)
endif()
lsx_warnings(lsx_objects)
if(ENABLE_OPENMP)
    target_link_libraries(lsx_objects PRIVATE OpenMP::OpenMP_CXX)
endif()

function(lsx_library variant)
    set(tgt "lsx_${variant}")
    string(TOUPPER "${variant}" kind)
    add_library(${tgt} ${kind} $<TARGET_OBJECTS:lsx_objects>)
    target_include_directories(${tgt} PUBLIC ${public_root} ${module_includes})
    target_compile_features(${tgt} PUBLIC cxx_std_17)
    target_link_libraries(${tgt} PUBLIC Threads::Threads)
    if(NOT LSX_ATOMIC64_BUILTIN)
        target_link_libraries(${tgt} PUBLIC atomic)
    endif()
    if(ENABLE_OPENMP)
        target_link_libraries(${tgt} PUBLIC OpenMP::OpenMP_CXX)
    endif()
    if(WIN32)
        # Winsock and the system random source used by DataTransfer.
        target_link_libraries(${tgt} PUBLIC ws2_32 PRIVATE bcrypt)
    endif()
    set_target_properties(${tgt} PROPERTIES OUTPUT_NAME lsx EXPORT_NAME "${variant}")
    if(variant STREQUAL "shared")
        set_target_properties(${tgt} PROPERTIES VERSION "${PROJECT_VERSION}" SOVERSION "${LSX_SOVERSION}")
        if(WIN32)
            # Avoid colliding with the static library's .lib on MSVC.
            set_target_properties(${tgt} PROPERTIES WINDOWS_EXPORT_ALL_SYMBOLS ON ARCHIVE_OUTPUT_NAME lsx_import)
            if(MINGW)
                # GNU ld auto-exports C symbols on PE even with hidden visibility.
                set(adapter "${include_root}/third_party/miniz/miniz_export.h")
                set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${adapter}")
                file(STRINGS "${adapter}" mappings REGEX "^#define [a-zA-Z0-9_]+ lsx_private_")
                list(TRANSFORM mappings REPLACE "^#define [a-zA-Z0-9_]+ " "")
                list(JOIN mappings ":" excluded_symbols)
                target_link_options(${tgt} PRIVATE "-Wl,--exclude-symbols=${excluded_symbols}")
            endif()
        endif()
    endif()
    add_library(lsx::${variant} ALIAS ${tgt})
    install(TARGETS ${tgt} EXPORT lsxTargets
            ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}"
            LIBRARY DESTINATION "${CMAKE_INSTALL_LIBDIR}"
            RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
endfunction()
foreach(variant static shared)
    if(TARGET_TYPE STREQUAL "both" OR TARGET_TYPE STREQUAL variant)
        lsx_library(${variant})
    endif()
endforeach()

install(DIRECTORY Include/ DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/lsx"
        FILES_MATCHING PATTERN "*.h" PATTERN "*.hpp"
        PATTERN "SQL/SQLite3/sqlite3-*" EXCLUDE PATTERN "third_party" EXCLUDE)
install(FILES Include/third_party/README.md Include/third_party/miniz/LICENSE
        DESTINATION "${CMAKE_INSTALL_DATADIR}/licenses/lsx")
set(package_dir "${CMAKE_INSTALL_LIBDIR}/cmake/lsx")
configure_package_config_file(cmake/lsxConfig.cmake.in "${CMAKE_CURRENT_BINARY_DIR}/lsxConfig.cmake"
    INSTALL_DESTINATION "${package_dir}")
write_basic_package_version_file("${CMAKE_CURRENT_BINARY_DIR}/lsxConfigVersion.cmake"
    VERSION "${PROJECT_VERSION}" COMPATIBILITY ExactVersion)
install(EXPORT lsxTargets NAMESPACE lsx:: DESTINATION "${package_dir}")
install(FILES "${CMAKE_CURRENT_BINARY_DIR}/lsxConfig.cmake" "${CMAKE_CURRENT_BINARY_DIR}/lsxConfigVersion.cmake"
        DESTINATION "${package_dir}")

# Always regenerate the top-level CTest entry, even when both switches are
# turned OFF in a previously tested tree. Do not opt a parent project in.
if(CMAKE_CURRENT_SOURCE_DIR STREQUAL CMAKE_SOURCE_DIR OR ENABLE_TESTS OR BUILD_EXAMPLES)
    enable_testing()
endif()
if(ENABLE_TESTS OR BUILD_EXAMPLES OR LSX_BUILD_BENCHMARKS)
    if(TARGET lsx_static)
        set(LSX_SUPPORT_LIBRARY lsx_static)
    else()
        set(LSX_SUPPORT_LIBRARY lsx_shared)
    endif()
    if(LSX_BUILD_BENCHMARKS)
        foreach(bench IN ITEMS bench_frameparser bench_embedded)
            add_executable(${bench} benchmarks/${bench}.cpp)
            lsx_warnings(${bench})
            target_link_libraries(${bench} PRIVATE ${LSX_SUPPORT_LIBRARY})
        endforeach()
    endif()
    if(ENABLE_TESTS OR BUILD_EXAMPLES)
        add_subdirectory(tests)
    endif()
    if(BUILD_EXAMPLES)
        add_subdirectory(examples)
    endif()
endif()

message(STATUS "LIBLSX v${PROJECT_VERSION}: ${COMPILER_TARGET}/${TARGET_TYPE}; OpenMP=${ENABLE_OPENMP}")
message(STATUS "Outputs: ${PLATFORM_OUTPUT_DIR}")
