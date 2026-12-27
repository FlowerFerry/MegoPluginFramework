cmake_minimum_required(VERSION 3.14)

project(mgpf_unittest)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

include(FetchContent)

# Bionic has no separate libpthread/librt, but meme_string links the literal
# name `rt` on every non-Windows platform. An INTERFACE target of that name
# makes the link line resolve to nothing.
if (ANDROID)
    add_library(rt INTERFACE)
endif()

# --- meme_string (C library + memepp headers) ---
set(MEMESTRING_UNITTEST_ENABLE  OFF CACHE BOOL "" FORCE)
set(MEMESTRING_TEST_ENABLE      OFF CACHE BOOL "" FORCE)
set(MEMESTRING_BENCHMARK_ENABLE OFF CACHE BOOL "" FORCE)

# The pinned download below is the default so the verified test environment is
# reproducible. Development against the sibling working copy is an explicit
# opt-in: -DMGPF_USE_LOCAL_MEMESTRING=ON.
option(MGPF_USE_LOCAL_MEMESTRING
       "Use the local MemeString working copy instead of the pinned FetchContent revision"
       OFF)
set(MGPF_MEMESTRING_LOCAL_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../../deps/MemeString
    CACHE PATH "Local MemeString working copy, used only when MGPF_USE_LOCAL_MEMESTRING=ON")

# MemeString 0.0.11 registers a deliberately failing `tests_not_configured`
# placeholder whenever its own tests are disabled, even as a subproject. The
# framework tree owns the CTest list: keep only mgpf_* entries so the
# documented `ctest --test-dir build` command works with both dependency modes.
# (Restricting that placeholder to top-level builds belongs in MemeString.)
function(add_test)
    if (ARGV0 STREQUAL "NAME")
        set(_mgpf_test_name "${ARGV1}")
    else()
        set(_mgpf_test_name "${ARGV0}")
    endif()
    if (_mgpf_test_name MATCHES "^mgpf_")
        _add_test(${ARGN})
    else()
        message(STATUS "Ignoring subproject CTest registration: ${_mgpf_test_name}")
    endif()
endfunction()

# Property calls on a filtered subproject test (e.g. MemeString's
# WILL_FAIL/WORKING_DIRECTORY setup) would otherwise fail the configure.
function(set_tests_properties)
    if (ARGV0 MATCHES "^mgpf_")
        _set_tests_properties(${ARGN})
    endif()
endfunction()

if (MGPF_USE_LOCAL_MEMESTRING)
    if (NOT EXISTS ${MGPF_MEMESTRING_LOCAL_DIR}/CMakeLists.txt)
        message(FATAL_ERROR
            "MGPF_USE_LOCAL_MEMESTRING=ON but no MemeString checkout at ${MGPF_MEMESTRING_LOCAL_DIR}")
    endif()
    set(MGPF_MEMESTRING_SOURCE_DIR ${MGPF_MEMESTRING_LOCAL_DIR})
    add_subdirectory(${MGPF_MEMESTRING_LOCAL_DIR} ${CMAKE_BINARY_DIR}/meme_string_build)
else()
    # Pinned to the develop revision the suite was verified against.
    set(MGPF_MEMESTRING_FETCH_DIR ${FETCHCONTENT_BASE_DIR}/mgpf-meme_string-src)
    FetchContent_Declare(
        MemeString
        GIT_REPOSITORY https://github.com/FlowerFerry/MemeString.git
        GIT_TAG        653256082b8a29b33609f03936a9c1a0202eeddc
        GIT_SUBMODULES ""
        GIT_PROGRESS TRUE
        SOURCE_DIR ${MGPF_MEMESTRING_FETCH_DIR}
    )
    FetchContent_MakeAvailable(MemeString)
    set(MGPF_MEMESTRING_SOURCE_DIR ${MGPF_MEMESTRING_FETCH_DIR})
endif()

# --- ww898/utf-cpp header-only library (error_message.h dependency) ---
FetchContent_Declare(
    utf-cpp
    GIT_REPOSITORY https://github.com/ww898/utf-cpp.git
    GIT_TAG        v2.2.4
)
FetchContent_GetProperties(utf-cpp)
if (NOT utf-cpp_POPULATED)
    FetchContent_Populate(utf-cpp)
endif()

# --- Catch2 v2.13.9 single header ---
# Vendored copy first, download only when it is absent.
set(MGPF_CATCH2_SINGLE_INCLUDE_LOCAL
    ${CMAKE_CURRENT_SOURCE_DIR}/deps/catch2-v2.13.9-single_include
    CACHE PATH "Local Catch2 single_include directory, ignored when absent")
if (EXISTS ${MGPF_CATCH2_SINGLE_INCLUDE_LOCAL}/catch2/catch.hpp)
    set(MGPF_CATCH2_SINGLE_INCLUDE ${MGPF_CATCH2_SINGLE_INCLUDE_LOCAL})
else()
    set(MGPF_CATCH2_FETCH_DIR ${FETCHCONTENT_BASE_DIR}/mgpf-catch2-single_include)
    FetchContent_Declare(
        Catch2
        GIT_REPOSITORY https://github.com/catchorg/Catch2.git
        GIT_TAG        v2.13.9
        GIT_SUBMODULES ""
        SOURCE_DIR ${MGPF_CATCH2_FETCH_DIR}
    )
    FetchContent_Populate(Catch2)
    set(MGPF_CATCH2_SINGLE_INCLUDE ${MGPF_CATCH2_FETCH_DIR}/single_include)
endif()

set(SRC_FILES
    main.cpp
    test_version.cpp
    test_ref_counter.cpp
    test_object_adapter.cpp
    test_plugin_registrar.cpp
    test_manager.cpp
    test_manager_internal.cpp
)

add_executable(${PROJECT_NAME} ${SRC_FILES})

target_compile_features(${PROJECT_NAME} PRIVATE cxx_std_17)

target_include_directories(${PROJECT_NAME} PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../../include
    ${MGPF_MEMESTRING_SOURCE_DIR}/include
    ${utf-cpp_SOURCE_DIR}/include
    ${MGPF_CATCH2_SINGLE_INCLUDE}
)

target_link_libraries(${PROJECT_NAME} PRIVATE ${MEMESTRING_PROJECT_NAME})

if (ANDROID)
    target_link_libraries(${PROJECT_NAME} PRIVATE log)
endif()

if (MSVC)
    target_compile_options(${PROJECT_NAME} PRIVATE /utf-8 /bigobj)
endif()

if (WIN32)
    # copy the meme_string DLL next to the test exe
    add_custom_command(TARGET ${PROJECT_NAME} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            $<TARGET_FILE:${MEMESTRING_PROJECT_NAME}>
            $<TARGET_FILE_DIR:${PROJECT_NAME}>)
endif()

# A pure C plugin exercises the public ABI and can be physically replaced
# between loads without keeping a second C++ runtime mapped.
add_library(mgpf_test_c_plugin MODULE test_c_plugin.c)
target_include_directories(mgpf_test_c_plugin PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../../include
    $<TARGET_PROPERTY:${MEMESTRING_PROJECT_NAME},INTERFACE_INCLUDE_DIRECTORIES>)
add_dependencies(${PROJECT_NAME} mgpf_test_c_plugin)
target_compile_definitions(${PROJECT_NAME} PRIVATE
    MGPF_ENABLE_TEST_ACCESS
    MGPF_TEST_C_PLUGIN_PATH="$<TARGET_FILE:mgpf_test_c_plugin>")

if (WIN32 OR CMAKE_SYSTEM_NAME STREQUAL "Linux")
    # Pause and resume require a real shared library, including on Linux.
    add_library(mgpf_test_plugin SHARED test_plugin_dll.cpp)
    set_target_properties(mgpf_test_plugin PROPERTIES
        PREFIX ""
        OUTPUT_NAME "mgpf_test_plugin")
    target_compile_features(mgpf_test_plugin PRIVATE cxx_std_17)
    target_include_directories(mgpf_test_plugin PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/../../include
        ${MGPF_MEMESTRING_SOURCE_DIR}/include
        ${utf-cpp_SOURCE_DIR}/include)
    target_link_libraries(mgpf_test_plugin PRIVATE ${MEMESTRING_PROJECT_NAME})
    if (MSVC)
        target_compile_options(mgpf_test_plugin PRIVATE /utf-8 /bigobj)
    endif()

    add_dependencies(${PROJECT_NAME} mgpf_test_plugin)
    target_sources(${PROJECT_NAME} PRIVATE test_plugin_exit.cpp)
    target_compile_definitions(${PROJECT_NAME} PRIVATE
        MGPF_TEST_PLUGIN_PATH="$<TARGET_FILE:mgpf_test_plugin>"
        MGPF_TEST_NON_PLUGIN_PATH="$<TARGET_FILE:${MEMESTRING_PROJECT_NAME}>")
    target_link_libraries(${PROJECT_NAME} PRIVATE ${CMAKE_DL_LIBS})
    if (CMAKE_CXX_COMPILER_ID STREQUAL "GNU" AND CMAKE_CXX_COMPILER_VERSION VERSION_LESS 9)
        target_link_libraries(${PROJECT_NAME} PRIVATE stdc++fs)
    endif()
endif()

# --- Host example (examples/manager/main.cpp) ---
add_executable(mgpf_example_manager
    ${CMAKE_CURRENT_SOURCE_DIR}/../../examples/manager/main.cpp)
target_compile_features(mgpf_example_manager PRIVATE cxx_std_17)
target_include_directories(mgpf_example_manager PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../../include
    ${MGPF_MEMESTRING_SOURCE_DIR}/include
    ${utf-cpp_SOURCE_DIR}/include)
target_link_libraries(mgpf_example_manager PRIVATE ${MEMESTRING_PROJECT_NAME})
if (MSVC)
    target_compile_options(mgpf_example_manager PRIVATE /utf-8 /bigobj)
endif()
if (WIN32)
    add_custom_command(TARGET mgpf_example_manager POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            $<TARGET_FILE:${MEMESTRING_PROJECT_NAME}>
            $<TARGET_FILE_DIR:mgpf_example_manager>)
endif()

enable_testing()
add_test(NAME mgpf_unittest COMMAND ${PROJECT_NAME})
set_tests_properties(mgpf_unittest PROPERTIES TIMEOUT 120)
add_test(NAME mgpf_example_manager COMMAND mgpf_example_manager)
set_tests_properties(mgpf_example_manager PROPERTIES
    PASS_REGULAR_EXPRESSION "object value = 42[\r\n]+plugin exit[\r\n]+done")

# The documented `ctest --test-dir build` command must run only the framework
# tests. A subproject (MemeString) registers a deliberately failing
# "tests_not_configured" placeholder when its own tests are disabled, which
# would otherwise fail the whole run.
add_test(NAME mgpf_ctest_registration
         COMMAND ${CMAKE_COMMAND}
                 -DBINARY_DIR=${CMAKE_BINARY_DIR}
                 -P ${CMAKE_CURRENT_SOURCE_DIR}/check_ctest_registration.cmake)
