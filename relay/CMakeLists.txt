cmake_minimum_required(VERSION 3.24)
project(IssueTraceRelay VERSION 1.0.0 LANGUAGES C CXX)

add_library(issuetrace_relay_workflow STATIC src/workflow.cpp)
target_compile_features(issuetrace_relay_workflow PUBLIC cxx_std_20)
target_include_directories(issuetrace_relay_workflow PUBLIC src)

include(FetchContent)
if(WIN32)
    FetchContent_Declare(relay_sqlite
        URL https://www.sqlite.org/2026/sqlite-amalgamation-3530400.zip
        URL_HASH SHA3_256=628a44cfe82c66aed1ccbbe85a562d2e33ebe64b3288981ed76285612227934e
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
    FetchContent_MakeAvailable(relay_sqlite)
    add_library(relay_sqlite STATIC "${relay_sqlite_SOURCE_DIR}/sqlite3.c")
    target_include_directories(relay_sqlite PUBLIC "${relay_sqlite_SOURCE_DIR}")
    add_library(SQLite3::SQLite3 ALIAS relay_sqlite)
else()
    # Stored generated columns in schema v4 require SQLite 3.31 or later.
    find_package(SQLite3 3.31 REQUIRED)
    if(NOT TARGET SQLite3::SQLite3)
        add_library(SQLite3::SQLite3 ALIAS SQLite::SQLite3)
    endif()
endif()
if(NOT WIN32 AND NOT APPLE)
    find_package(OpenSSL 3 REQUIRED COMPONENTS Crypto)
endif()
find_package(Threads REQUIRED)
FetchContent_Declare(relay_http
    URL https://codeload.github.com/yhirose/cpp-httplib/tar.gz/refs/tags/v0.68.0
    URL_HASH SHA256=637eb1e976c613b035bfa36f158bb4710eb48127da6947c20cda24c19d43f4d8
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE SOURCE_SUBDIR unused)
FetchContent_Declare(relay_json
    URL https://codeload.github.com/nlohmann/json/tar.gz/refs/tags/v3.12.0
    URL_HASH SHA256=4b92eb0c06d10683f7447ce9406cb97cd4b453be18d7279320f7b2f025c10187
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE SOURCE_SUBDIR unused)
FetchContent_MakeAvailable(relay_http relay_json)

add_executable(issuetrace-relay src/server.cpp src/http_api.cpp
    src/team_config.cpp src/authentication.cpp src/event_store.cpp src/material_export.cpp)
target_include_directories(issuetrace-relay SYSTEM PRIVATE
    "${relay_http_SOURCE_DIR}" "${relay_json_SOURCE_DIR}/single_include")
target_compile_definitions(issuetrace-relay PRIVATE
    ISSUETRACE_RELAY_VERSION="${PROJECT_VERSION}")
target_link_libraries(issuetrace-relay PRIVATE issuetrace_relay_workflow
    SQLite3::SQLite3 Threads::Threads)
target_compile_options(issuetrace-relay PRIVATE
    $<$<CXX_COMPILER_ID:AppleClang,Clang,GNU>:-Wall;-Wextra;-Wpedantic>)
if(WIN32)
    target_link_libraries(issuetrace-relay PRIVATE ws2_32 bcrypt)
    if(MINGW)
        target_link_options(issuetrace-relay PRIVATE -static -municode)
    endif()
elseif(NOT APPLE)
    target_link_libraries(issuetrace-relay PRIVATE OpenSSL::Crypto)
endif()
install(TARGETS issuetrace-relay RUNTIME DESTINATION bin)
install(PROGRAMS cli/issuetrace-relay-cli DESTINATION bin)
install(DIRECTORY web/ DESTINATION share/issuetrace-relay)
install(DIRECTORY examples/ DESTINATION examples)
install(FILES README.md config.example.json "${CMAKE_CURRENT_SOURCE_DIR}/../LICENSE" DESTINATION .)
install(FILES docs/ai-integration.md "${CMAKE_CURRENT_SOURCE_DIR}/../docs/user-manual.md" DESTINATION docs)
install(FILES integrations/issuetrace_relay_mcp.py DESTINATION integrations)
install(FILES skills/issuetrace-relay/SKILL.md DESTINATION skills/issuetrace-relay)
install(FILES "${relay_http_SOURCE_DIR}/LICENSE" DESTINATION licenses RENAME cpp-httplib.txt)
install(FILES "${relay_json_SOURCE_DIR}/LICENSE.MIT" DESTINATION licenses RENAME nlohmann-json.txt)
install(DIRECTORY licenses/ DESTINATION licenses)

include(CTest)
if(BUILD_TESTING)
    add_executable(issuetrace_relay_workflow_tests tests/workflow_tests.cpp)
    target_link_libraries(issuetrace_relay_workflow_tests PRIVATE issuetrace_relay_workflow)
    add_test(NAME issuetrace_relay_workflow_tests COMMAND issuetrace_relay_workflow_tests)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    add_test(NAME issuetrace_relay_http
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/http_smoke.py"
            $<TARGET_FILE:issuetrace-relay> "${CMAKE_CURRENT_SOURCE_DIR}")
    set_tests_properties(issuetrace_relay_http PROPERTIES TIMEOUT 35)
endif()
