cmake_minimum_required(VERSION 3.24)

foreach(required TEST_ROOT ARCHIVE PACKAGE_NAME VERSION)
    if(NOT DEFINED ${required} OR "${${required}}" STREQUAL "")
        message(FATAL_ERROR "${required} is required")
    endif()
endforeach()
if(NOT DEFINED EXECUTABLE_RELATIVE)
    set(EXECUTABLE_RELATIVE "IssueTrace.app/Contents/MacOS/IssueTrace")
endif()
if(NOT DEFINED UPDATER_RELATIVE)
    set(UPDATER_RELATIVE "bin/IssueTraceUpdater")
endif()

file(REMOVE_RECURSE "${TEST_ROOT}")
file(MAKE_DIRECTORY "${TEST_ROOT}/current")
if(DEFINED PREVIOUS_ARCHIVE)
    if(NOT DEFINED PREVIOUS_PACKAGE_NAME OR NOT DEFINED PREVIOUS_VERSION)
        message(FATAL_ERROR "The previous package name and version are required")
    endif()
    execute_process(COMMAND "${CMAKE_COMMAND}" -E tar xf "${PREVIOUS_ARCHIVE}"
        WORKING_DIRECTORY "${TEST_ROOT}/current" COMMAND_ERROR_IS_FATAL ANY)
    set(install_root "${TEST_ROOT}/current/${PREVIOUS_PACKAGE_NAME}")
    file(READ "${install_root}/release-manifest.json" old_manifest)
    string(JSON old_version GET "${old_manifest}" version)
    if(NOT old_version STREQUAL PREVIOUS_VERSION)
        message(FATAL_ERROR "The previous archive has version ${old_version}")
    endif()
    if(DEFINED PREVIOUS_WORKSPACE)
        if(NOT DEFINED PREVIOUS_EVENT_TITLE)
            message(FATAL_ERROR "The previous workspace needs a known event title")
        endif()
        file(COPY "${PREVIOUS_WORKSPACE}/" DESTINATION "${TEST_ROOT}/workspace")
    else()
        set(PREVIOUS_EVENT_TITLE "状态刷新验证")
        execute_process(COMMAND "${CMAKE_COMMAND}" -E env
            QT_QPA_PLATFORM=offscreen ISSUETRACE_WORKSPACE=${TEST_ROOT}/workspace
            "${install_root}/${EXECUTABLE_RELATIVE}" --verify-status-refresh
            COMMAND_ERROR_IS_FATAL ANY)
    endif()
else()
    set(PREVIOUS_VERSION "0.1.0")
    execute_process(COMMAND "${CMAKE_COMMAND}" -E tar xf "${ARCHIVE}"
        WORKING_DIRECTORY "${TEST_ROOT}/current" COMMAND_ERROR_IS_FATAL ANY)
    set(install_root "${TEST_ROOT}/current/${PACKAGE_NAME}")
    set(manifest "${install_root}/release-manifest.json")
    file(READ "${manifest}" content)
    string(REPLACE "\"version\": \"${VERSION}\"" "\"version\": \"${PREVIOUS_VERSION}\""
           content "${content}")
    file(WRITE "${manifest}" "${content}")
endif()
file(COPY_FILE "${install_root}/${UPDATER_RELATIVE}"
     "${TEST_ROOT}/IssueTraceUpdater" ONLY_IF_DIFFERENT)
file(CHMOD "${TEST_ROOT}/IssueTraceUpdater"
    PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE GROUP_READ GROUP_EXECUTE
                WORLD_READ WORLD_EXECUTE)
execute_process(COMMAND "${CMAKE_COMMAND}" -E env
    QT_QPA_PLATFORM=offscreen
    ISSUETRACE_WORKSPACE=${TEST_ROOT}/workspace
    ISSUETRACE_EXIT_AFTER_HEALTH=1
    "${TEST_ROOT}/IssueTraceUpdater"
    --archive "${ARCHIVE}"
    --install-root "${install_root}"
    --executable "${EXECUTABLE_RELATIVE}"
    --wait-pid 99999999
    RESULT_VARIABLE update_result)
if(NOT update_result EQUAL 0)
    message(FATAL_ERROR "Portable package update smoke test returned ${update_result}")
endif()
file(READ "${install_root}/release-manifest.json" updated_manifest)
file(READ "${install_root}.previous/release-manifest.json" previous_manifest)
if(NOT updated_manifest MATCHES "\\\"version\\\": \\\"${VERSION}\\\"")
    message(FATAL_ERROR "Portable package did not install version ${VERSION}")
endif()
string(JSON retained_version GET "${previous_manifest}" version)
if(NOT retained_version STREQUAL PREVIOUS_VERSION)
    message(FATAL_ERROR "Portable package did not retain version ${PREVIOUS_VERSION}")
endif()
execute_process(COMMAND "${install_root}/bin/issuetrace-cli" --version
    RESULT_VARIABLE cli_result OUTPUT_VARIABLE cli_version
    OUTPUT_STRIP_TRAILING_WHITESPACE)
if(NOT cli_result EQUAL 0 OR NOT cli_version STREQUAL "issuetrace-cli ${VERSION}")
    message(FATAL_ERROR "Packaged CLI could not start with the expected version")
endif()
if(DEFINED PREVIOUS_ARCHIVE)
    execute_process(COMMAND "${install_root}/bin/issuetrace-cli" local list
        --workspace "${TEST_ROOT}/workspace" OUTPUT_VARIABLE old_events
        COMMAND_ERROR_IS_FATAL ANY)
    string(JSON event_count LENGTH "${old_events}" events)
    set(event_found FALSE)
    if(event_count GREATER 0)
        math(EXPR last_event "${event_count} - 1")
        foreach(index RANGE 0 "${last_event}")
            string(JSON old_title GET "${old_events}" events ${index} title)
            if(old_title STREQUAL PREVIOUS_EVENT_TITLE)
                set(event_found TRUE)
                break()
            endif()
        endforeach()
    endif()
    if(NOT event_found)
        message(FATAL_ERROR "The upgraded package could not read the previous workspace")
    endif()
endif()
execute_process(COMMAND "${CMAKE_COMMAND}" -E env
    QT_QPA_PLATFORM=offscreen
    ISSUETRACE_WORKSPACE=${TEST_ROOT}/scroll-workspace
    "${install_root}/${EXECUTABLE_RELATIVE}"
    --verify-scroll-layout
    RESULT_VARIABLE scroll_result)
if(NOT scroll_result EQUAL 0)
    message(FATAL_ERROR "Packaged scroll layout check returned ${scroll_result}")
endif()
execute_process(COMMAND "${CMAKE_COMMAND}" -E env
    QT_QPA_PLATFORM=offscreen
    ISSUETRACE_WORKSPACE=${TEST_ROOT}/status-workspace
    "${install_root}/${EXECUTABLE_RELATIVE}"
    --verify-status-refresh
    RESULT_VARIABLE status_result)
if(NOT status_result EQUAL 0)
    message(FATAL_ERROR "Packaged status refresh check returned ${status_result}")
endif()
execute_process(COMMAND "${CMAKE_COMMAND}" -E env
    QT_QPA_PLATFORM=offscreen
    ISSUETRACE_WORKSPACE=${TEST_ROOT}/custom-reminder-workspace
    "${install_root}/${EXECUTABLE_RELATIVE}"
    --verify-custom-reminder
    RESULT_VARIABLE reminder_result)
if(NOT reminder_result EQUAL 0)
    message(FATAL_ERROR "Packaged custom reminder check returned ${reminder_result}")
endif()
execute_process(COMMAND "${CMAKE_COMMAND}" -E env
    QT_QPA_PLATFORM=offscreen
    ISSUETRACE_WORKSPACE=${TEST_ROOT}/metadata-save-workspace
    "${install_root}/${EXECUTABLE_RELATIVE}"
    --verify-explicit-metadata-save
    RESULT_VARIABLE metadata_save_result)
if(NOT metadata_save_result EQUAL 0)
    message(FATAL_ERROR
        "Packaged explicit metadata save check returned ${metadata_save_result}")
endif()
execute_process(COMMAND "${CMAKE_COMMAND}" -E env
    QT_QPA_PLATFORM=offscreen
    ISSUETRACE_WORKSPACE=${TEST_ROOT}/lifecycle-calendar-workspace
    "${install_root}/${EXECUTABLE_RELATIVE}"
    --verify-lifecycle-calendar
    RESULT_VARIABLE lifecycle_calendar_result)
if(NOT lifecycle_calendar_result EQUAL 0)
    message(FATAL_ERROR
        "Packaged lifecycle/calendar check returned ${lifecycle_calendar_result}")
endif()
execute_process(COMMAND "${CMAKE_COMMAND}" -E env
    QT_QPA_PLATFORM=offscreen
    ISSUETRACE_WORKSPACE=${TEST_ROOT}/material-import-workspace
    ISSUETRACE_TEST_CLI=${install_root}/bin/issuetrace-cli
    "${install_root}/${EXECUTABLE_RELATIVE}" --verify-material-import
    COMMAND_ERROR_IS_FATAL ANY)
file(REMOVE_RECURSE "${TEST_ROOT}")
