# =====================================================================
# LIBLSX 示例集构建文件
#
# 用法（在库根目录下，把示例集挂进顶层构建）：
#   mkdir -p build && cd build
#   cmake .. -DCOMPILER_TARGET=x86 -DTARGET_TYPE=both -DBUILD_EXAMPLES=ON
#   make example_all          # 一键构建全部模块示例
#
# 产物：build/x86/bin/example_<module>
#
# 更简单的独立用法（不依赖顶层 CMake，直接 g++ 编单个示例）：
#   cd examples && ./build_all.sh   （见 README.md）
# =====================================================================
cmake_minimum_required(VERSION 3.10)

# 库目标由上层 CMakeLists.txt 选定
if (NOT DEFINED LSX_SUPPORT_LIBRARY)
    message(FATAL_ERROR "请通过 liblsx 根目录配置 BUILD_EXAMPLES=ON")
endif ()

# 收集本目录下所有 example_*.cpp
file(GLOB EXAMPLE_SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/example_*.cpp")

# 为每个示例建一个可执行目标
foreach (src ${EXAMPLE_SOURCES})
    get_filename_component(tgt "${src}" NAME_WE)
    add_executable(${tgt} "${src}")
    list(APPEND EXAMPLE_TARGETS ${tgt})
    target_link_libraries(${tgt} PRIVATE ${LSX_SUPPORT_LIBRARY})
    if (CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
        target_compile_options(${tgt} PRIVATE -Wall -Wextra)
    endif ()

    string(REGEX REPLACE "^example_" "" module "${tgt}")
    set(module_tests test_${module}.cpp)
    if (module STREQUAL "config")
        list(APPEND module_tests test_configstore.cpp)
    endif ()
    add_test(NAME ${tgt} COMMAND ${tgt})
    add_test(NAME verify_${tgt} COMMAND lsx_tests ${module_tests})
    set_tests_properties(${tgt} verify_${tgt} PROPERTIES LABELS examples TIMEOUT 30)
endforeach ()

add_test(NAME verify_examples_regressions
    COMMAND lsx_tests test_gapfill.cpp test_interfaces.cpp test_review_fixes.cpp)
set_tests_properties(verify_examples_regressions PROPERTIES LABELS examples TIMEOUT 30)
set_tests_properties(example_bus example_datatransfer example_ipc example_memory
    verify_example_bus verify_example_datatransfer verify_example_ipc verify_example_memory
    verify_examples_regressions PROPERTIES RUN_SERIAL TRUE)

# 汇总目标：一键构建所有示例
add_custom_target(example_all DEPENDS ${EXAMPLE_TARGETS})
add_custom_target(example_check
    COMMAND ${CMAKE_CTEST_COMMAND} --output-on-failure -C "$<CONFIG>" -L examples
    DEPENDS ${EXAMPLE_TARGETS} lsx_tests
    WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
    VERBATIM)

list(LENGTH EXAMPLE_TARGETS EXAMPLE_COUNT)
message(STATUS "示例集已配置：${EXAMPLE_COUNT} 个模块示例，目标 example_all 一键构建")
