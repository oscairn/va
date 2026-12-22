# The C++ tests: hosts of the built .clap, which see it only through the CLAP ABI, the hosted cost driver, and the core's own tests over the
# C functions of tests/vcore-capi.
#   cargo build --release -p va-clap -p vcore-capi
#   cmake -S tests -B build -DVA_CLAP=<the plugin cargo built> -DVCORE_CAPI=<libvcore_capi.a> && cmake --build build && ctest --test-dir build
cmake_minimum_required(VERSION 3.20)
project(oscairn_va_tests LANGUAGES C CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(ROOT ${CMAKE_CURRENT_SOURCE_DIR}/..)
set(VA_CLAP "" CACHE FILEPATH "The plugin under test")
set(VCORE_CAPI "" CACHE FILEPATH "The static library of tests/vcore-capi (none: the core's tests are left out)")
enable_testing()

if(VCORE_CAPI)
    add_executable(vcore_tests core/test_core.cpp)
    target_link_libraries(vcore_tests PRIVATE ${VCORE_CAPI} ${CMAKE_DL_LIBS})
    if(UNIX AND NOT APPLE)
        target_link_libraries(vcore_tests PRIVATE pthread m)
    endif()
    add_test(NAME core COMMAND vcore_tests)
endif()

add_library(clap_headers INTERFACE)
# (include/ holds the assets header of draft 5, which the submodule's is older than)
target_include_directories(clap_headers INTERFACE include ${ROOT}/third_party/oscairn-clap/include
    ${ROOT}/third_party/oscairn-clap/rust/clap-headers)
target_compile_options(clap_headers INTERFACE -Wall -Wextra)
target_link_libraries(clap_headers INTERFACE ${CMAKE_DL_LIBS})

add_executable(hostbench ../tools/hostbench.cpp)
target_link_libraries(hostbench PRIVATE clap_headers)

add_executable(va_tests test_main.cpp alloc_guard.cpp test_notes.cpp test_budget.cpp test_state.cpp test_contexts.cpp test_alloc.cpp
    test_threads.cpp test_fuzz.cpp test_controls.cpp test_sharing.cpp test_sleep.cpp test_saved_states.cpp test_models.cpp)
target_link_libraries(va_tests PRIVATE clap_headers)
target_compile_definitions(va_tests PRIVATE VA_STATES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/states" VA_SOURCE_DIR="${ROOT}")
if(APPLE)
    # Counts allocations in every image of the process, the plugin's included (alloc_guard.cpp).
    add_library(va_alloc_interpose SHARED alloc_interpose.c)
    target_link_libraries(va_tests PRIVATE va_alloc_interpose)
endif()
add_test(NAME abi COMMAND va_tests ${VA_CLAP})
