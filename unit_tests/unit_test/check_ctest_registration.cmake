# Verifies that the CTest test list of this build tree only contains the
# framework's own tests (names starting with "mgpf_").
#
# A subproject (MemeString) registers a deliberately failing
# "tests_not_configured" placeholder when its own tests are disabled, which
# makes the documented `ctest --test-dir build` command fail even though every
# framework test passed.
#
# Usage: cmake -DBINARY_DIR=<build dir> -P check_ctest_registration.cmake

if (NOT DEFINED BINARY_DIR)
    message(FATAL_ERROR "BINARY_DIR is required")
endif()

execute_process(
    COMMAND ${CMAKE_CTEST_COMMAND} -N
    WORKING_DIRECTORY ${BINARY_DIR}
    RESULT_VARIABLE _rc
    OUTPUT_VARIABLE _out
    ERROR_VARIABLE _err)

if (NOT _rc EQUAL 0)
    message(FATAL_ERROR "ctest -N failed in ${BINARY_DIR} (${_rc}): ${_err}")
endif()

string(REGEX MATCHALL "Test[ \t]+#[0-9]+:[ \t]+[^\r\n]+" _matches "${_out}")

set(_foreign "")
set(_required mgpf_unittest mgpf_example_manager)

foreach(_m IN LISTS _matches)
    string(REGEX REPLACE "^Test[ \t]+#[0-9]+:[ \t]+" "" _name "${_m}")
    string(STRIP "${_name}" _name)
    if (_name MATCHES "^mgpf_")
        list(REMOVE_ITEM _required "${_name}")
    else()
        list(APPEND _foreign "${_name}")
    endif()
endforeach()

if (_required)
    message(FATAL_ERROR "Missing CTest registrations in ${BINARY_DIR}: ${_required}")
endif()

if (_foreign)
    message(FATAL_ERROR
        "foreign CTest entries registered by a subproject: ${_foreign}")
endif()

message(STATUS "CTest registration OK: only framework tests are registered")
