cmake_minimum_required(VERSION 3.24)
project(IssueTraceRelay LANGUAGES CXX)

add_library(issuetrace_relay_workflow STATIC src/workflow.cpp)
target_compile_features(issuetrace_relay_workflow PUBLIC cxx_std_20)
target_include_directories(issuetrace_relay_workflow PUBLIC src)

include(CTest)
if(BUILD_TESTING)
    add_executable(issuetrace_relay_workflow_tests tests/workflow_tests.cpp)
    target_link_libraries(issuetrace_relay_workflow_tests PRIVATE issuetrace_relay_workflow)
    add_test(NAME issuetrace_relay_workflow_tests COMMAND issuetrace_relay_workflow_tests)
endif()
