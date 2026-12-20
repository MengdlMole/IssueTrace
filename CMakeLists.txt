cmake_minimum_required(VERSION 3.24)

project(IssueTrace VERSION 3.1.0 LANGUAGES C CXX)

# Placeholder identity for development archives. A stable release must override
# this with an identifier controlled by the publisher.
set(ISSUETRACE_BUNDLE_IDENTIFIER "io.issuetrace.desktop.dev" CACHE STRING
    "Reverse-DNS application identifier used by desktop bundles")

include(GNUInstallDirs)
include(FetchContent)
find_package(Threads REQUIRED)

find_package(SQLite3 QUIET)
if(SQLite3_FOUND AND TARGET SQLite::SQLite3 AND NOT TARGET SQLite3::SQLite3)
    add_library(SQLite3::SQLite3 ALIAS SQLite::SQLite3)
elseif(NOT SQLite3_FOUND)
    FetchContent_Declare(sqlite_amalgamation
        URL https://www.sqlite.org/2026/sqlite-amalgamation-3530400.zip
        URL_HASH SHA3_256=628a44cfe82c66aed1ccbbe85a562d2e33ebe64b3288981ed76285612227934e
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    )
    FetchContent_MakeAvailable(sqlite_amalgamation)
    add_library(issuetrace_sqlite3 STATIC
        "${sqlite_amalgamation_SOURCE_DIR}/sqlite3.c"
    )
    target_include_directories(issuetrace_sqlite3 PUBLIC
        "${sqlite_amalgamation_SOURCE_DIR}"
    )
    target_compile_definitions(issuetrace_sqlite3 PRIVATE SQLITE_ENABLE_FTS5)
    add_library(SQLite3::SQLite3 ALIAS issuetrace_sqlite3)
endif()

set(BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
set(USE_NO_MD5 ON CACHE BOOL "" FORCE)

if(NOT ISSUETRACE_BUNDLED_ZLIB)
    find_package(ZLIB QUIET)
endif()
if(ISSUETRACE_BUNDLED_ZLIB OR NOT ZLIB_FOUND)
    set(ISSUETRACE_BUNDLED_ZLIB ON CACHE INTERNAL "Build the portable zlib fallback")
    set(ZLIB_BUILD_TESTING OFF CACHE BOOL "" FORCE)
    set(ZLIB_BUILD_SHARED OFF CACHE BOOL "" FORCE)
    set(ZLIB_BUILD_STATIC ON CACHE BOOL "" FORCE)
    set(ZLIB_INSTALL OFF CACHE BOOL "" FORCE)
    FetchContent_Declare(zlib
        GIT_REPOSITORY https://github.com/madler/zlib.git
        GIT_TAG v1.3.2
        GIT_SHALLOW TRUE
    )
    FetchContent_MakeAvailable(zlib)
    add_library(ZLIB::ZLIB ALIAS zlibstatic)
    set(ZLIB_LIBRARY zlibstatic)
    set(ZLIB_LIBRARIES zlibstatic)
    set(ZLIB_INCLUDE_DIR "${zlib_SOURCE_DIR}")
    set(ZLIB_INCLUDE_DIRS "${zlib_SOURCE_DIR};${zlib_BINARY_DIR}")
endif()

FetchContent_Declare(libxlsxwriter
    GIT_REPOSITORY https://github.com/jmcnamara/libxlsxwriter.git
    GIT_TAG v1.2.4
    GIT_SHALLOW TRUE
)
FetchContent_MakeAvailable(libxlsxwriter)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_library(issuetrace_core
    src/core/summary_renderer.cpp
    src/core/xlsx_exporter.cpp
    src/storage/sqlite/issue_store.cpp
)
target_include_directories(issuetrace_core PUBLIC include)
target_link_libraries(issuetrace_core PUBLIC SQLite3::SQLite3 xlsxwriter)
target_compile_options(issuetrace_core PRIVATE
    $<$<CXX_COMPILER_ID:AppleClang,Clang,GNU>:-Wall;-Wextra;-Wpedantic>
)

enable_testing()
function(issuetrace_enable_test_assertions target)
    target_compile_options(${target} PRIVATE
        $<$<CXX_COMPILER_ID:AppleClang,Clang,GNU>:-UNDEBUG>
        $<$<CXX_COMPILER_ID:MSVC>:/UNDEBUG>
    )
endfunction()
add_executable(issuetrace_core_tests tests/core_tests.cpp)
target_link_libraries(issuetrace_core_tests PRIVATE issuetrace_core)
issuetrace_enable_test_assertions(issuetrace_core_tests)
add_test(NAME issuetrace_core_tests COMMAND issuetrace_core_tests)

add_library(issuetrace_update_package src/updater/update_package.cpp)
target_include_directories(issuetrace_update_package PUBLIC include)
target_compile_options(issuetrace_update_package PRIVATE
    $<$<CXX_COMPILER_ID:AppleClang,Clang,GNU>:-Wall;-Wextra;-Wpedantic>
)
add_executable(IssueTraceUpdater src/updater/main.cpp)
target_link_libraries(IssueTraceUpdater PRIVATE issuetrace_update_package Threads::Threads)
if(WIN32)
    target_link_libraries(IssueTraceUpdater PRIVATE shell32)
endif()
if(MINGW)
    # The helper is copied outside the active portable directory before the
    # application exits, so it must not depend on DLLs that it is about to replace.
    target_link_options(IssueTraceUpdater PRIVATE -static -static-libgcc -static-libstdc++)
elseif(UNIX AND NOT APPLE AND CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    target_link_options(IssueTraceUpdater PRIVATE -static-libgcc -static-libstdc++)
endif()
if(WIN32)
    set(issuetrace_update_platform windows)
elseif(APPLE)
    set(issuetrace_update_platform macos)
else()
    set(issuetrace_update_platform linux)
endif()
string(TOLOWER "${CMAKE_SYSTEM_PROCESSOR}" issuetrace_processor)
if(issuetrace_processor MATCHES "^(x86_64|amd64)$")
    set(issuetrace_update_architecture x86_64)
elseif(issuetrace_processor MATCHES "^(arm64|aarch64)$")
    set(issuetrace_update_architecture arm64)
else()
    set(issuetrace_update_architecture "${issuetrace_processor}")
endif()
target_compile_definitions(IssueTraceUpdater PRIVATE
    ISSUETRACE_UPDATE_PLATFORM="${issuetrace_update_platform}"
    ISSUETRACE_UPDATE_ARCHITECTURE="${issuetrace_update_architecture}"
)
add_executable(issuetrace_update_package_tests tests/update_package_tests.cpp)
target_link_libraries(issuetrace_update_package_tests PRIVATE issuetrace_update_package)
issuetrace_enable_test_assertions(issuetrace_update_package_tests)
add_test(NAME issuetrace_update_package_tests COMMAND issuetrace_update_package_tests)
if(UNIX)
    add_test(NAME issuetrace_updater_integration
        COMMAND "${CMAKE_COMMAND}"
            -DTEST_ROOT=${CMAKE_CURRENT_BINARY_DIR}/updater-integration
            -DUPDATER=$<TARGET_FILE:IssueTraceUpdater>
            -DMANIFEST_SCRIPT=${CMAKE_CURRENT_SOURCE_DIR}/packaging/generate-release-manifest.cmake
            -DPLATFORM=${issuetrace_update_platform}
            -DARCHITECTURE=${issuetrace_update_architecture}
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/updater_integration.cmake
    )
endif()

option(ISSUETRACE_BUILD_DESKTOP "Build the Qt desktop application" OFF)
if(ISSUETRACE_BUILD_DESKTOP)
    find_package(Qt6 6.11 REQUIRED COMPONENTS
        Core
        Network
        Gui
        Qml
        Quick
        QuickControls2
        Widgets
    )
    qt_standard_project_setup()
    qt_policy(SET QTP0001 NEW)
    qt_policy(SET QTP0004 NEW)

    add_library(issuetrace_local src/app/local_materials.cpp src/app/event_service.cpp
        src/app/relay_material.cpp src/app/html_report.cpp)
    qt_add_resources(issuetrace_local desk_report
        PREFIX "/desk" BASE resources FILES resources/templates/event-report.html)
    target_include_directories(issuetrace_local PUBLIC src/app)
    target_link_libraries(issuetrace_local PUBLIC issuetrace_core Qt6::Core PRIVATE ZLIB::ZLIB)
    FetchContent_Declare(desk_http
        URL https://codeload.github.com/yhirose/cpp-httplib/tar.gz/refs/tags/v0.68.0
        URL_HASH SHA256=637eb1e976c613b035bfa36f158bb4710eb48127da6947c20cda24c19d43f4d8
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE SOURCE_SUBDIR unused)
    FetchContent_MakeAvailable(desk_http)
    add_executable(issuetrace-cli src/cli/main.cpp src/cli/local_queries.cpp src/cli/local_http.cpp)
    target_include_directories(issuetrace-cli SYSTEM PRIVATE "${desk_http_SOURCE_DIR}")
    target_link_libraries(issuetrace-cli PRIVATE issuetrace_local Threads::Threads)
    if(WIN32)
        target_link_libraries(issuetrace-cli PRIVATE ws2_32)
    endif()
    target_compile_definitions(issuetrace-cli PRIVATE ISSUETRACE_APP_VERSION="${PROJECT_VERSION}")
    if(APPLE)
        set_target_properties(issuetrace-cli PROPERTIES
            INSTALL_RPATH "@executable_path/../IssueTrace.app/Contents/Frameworks")
    elseif(UNIX)
        set_target_properties(issuetrace-cli PROPERTIES
            INSTALL_RPATH "$ORIGIN/../${CMAKE_INSTALL_LIBDIR}")
    endif()

    qt_add_executable(IssueTrace src/app/main.cpp)
    qt_add_library(issuetrace_desktop STATIC
        src/app/relay_inbox.cpp
        src/app/app_controller.cpp
        src/app/app_controller.hpp
        src/app/form_template.cpp
        src/app/form_template.hpp
        src/app/issue_export_service.cpp
        src/app/issue_export_service.hpp
        src/app/desk_application.cpp
        src/app/time_dashboard.cpp
        src/app/issue_groups.cpp
        src/app/worklists.cpp
        src/app/team_tasks.cpp
        src/app/timeline_view.cpp
        src/app/draft_buffer.cpp
    )
    target_link_libraries(IssueTrace PRIVATE issuetrace_desktop)
    if(APPLE)
        set(issuetrace_macos_icon
            "${CMAKE_CURRENT_SOURCE_DIR}/resources/icons/IssueTrace.icns")
        set_source_files_properties(${issuetrace_macos_icon} PROPERTIES
            MACOSX_PACKAGE_LOCATION "Resources"
        )
        target_sources(IssueTrace PRIVATE ${issuetrace_macos_icon})
    elseif(WIN32)
        set(ISSUETRACE_WINDOWS_ICON
            "${CMAKE_CURRENT_SOURCE_DIR}/resources/icons/IssueTrace.ico")
        configure_file(resources/icons/IssueTrace.rc.in
            "${CMAKE_CURRENT_BINARY_DIR}/IssueTrace.rc" @ONLY)
        target_sources(IssueTrace PRIVATE
            "${CMAKE_CURRENT_BINARY_DIR}/IssueTrace.rc"
            resources/icons/IssueTrace.ico
        )
    endif()
    target_compile_definitions(issuetrace_desktop PRIVATE
        ISSUETRACE_APP_VERSION="${PROJECT_VERSION}"
    )
    if(MINGW)
        include(CheckCXXSourceCompiles)
        check_cxx_source_compiles([=[
            extern "C" int* __imp___argc;
            int main() { return *__imp___argc; }
        ]=] ISSUETRACE_MINGW_HAS_ARGC_IMPORT)
        if(NOT ISSUETRACE_MINGW_HAS_ARGC_IMPORT)
            target_sources(IssueTrace PRIVATE src/app/windows_mingw_compat.cpp)
        endif()
        check_cxx_source_compiles([=[
            extern "C" {
                extern void* __stack_chk_guard;
                void __stack_chk_fail();
            }
            int main(int argc, char**) {
                if (argc < 0) __stack_chk_fail();
                return __stack_chk_guard == nullptr;
            }
        ]=] ISSUETRACE_MINGW_HAS_STACK_PROTECTOR_RUNTIME)
        if(NOT ISSUETRACE_MINGW_HAS_STACK_PROTECTOR_RUNTIME)
            target_link_libraries(issuetrace_desktop PUBLIC ssp)
        endif()
    endif()
    set_target_properties(IssueTrace PROPERTIES
        WIN32_EXECUTABLE TRUE
        MACOSX_BUNDLE TRUE
        MACOSX_BUNDLE_BUNDLE_NAME "IssueTrace"
        MACOSX_BUNDLE_ICON_FILE "IssueTrace.icns"
        MACOSX_BUNDLE_GUI_IDENTIFIER "${ISSUETRACE_BUNDLE_IDENTIFIER}"
        MACOSX_BUNDLE_SHORT_VERSION_STRING "${PROJECT_VERSION}"
        MACOSX_BUNDLE_BUNDLE_VERSION "${PROJECT_VERSION}"
    )
    qt_add_qml_module(issuetrace_desktop
        NO_PLUGIN
        URI IssueTrace
        VERSION 1.0
        OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/qml/IssueTrace"
        QML_FILES
            qml/Main.qml
            qml/QuietButton.qml
            qml/EventMetadataFields.qml
            qml/EventFormFields.qml
            qml/IssueCalendar.qml
            qml/TimeDashboardDialog.qml
            qml/TimeSessionsDialog.qml
            qml/IssueDetailsDialog.qml
            qml/ManagementFilters.qml
            qml/IssueInbox.qml
            qml/IssueEditorList.qml
            qml/TimelineComposer.qml
            qml/TimelineList.qml
            qml/MaterialImportDialog.qml
            qml/RelayConnectionFields.qml
            qml/RelayInboxDialog.qml
            qml/RelayReturnDialog.qml
            qml/ReturnEvidenceDialog.qml
            qml/MaterialArchiveDialog.qml
            qml/TrashDialog.qml
    )
    qt_add_resources(issuetrace_desktop issuetrace_resources
        PREFIX "/issuetrace"
        BASE "${CMAKE_CURRENT_SOURCE_DIR}"
        FILES
            resources/icons/issuetrace-256.png
            resources/templates/forms/default-issue.json
            resources/templates/summaries/default-summary.md
    )
    target_link_libraries(issuetrace_desktop PUBLIC
        issuetrace_local
        Qt6::Core
        Qt6::Gui
        Qt6::Qml
        Qt6::Quick
        Qt6::Network
        Qt6::QuickControls2
        Qt6::Widgets
    )
    add_executable(issuetrace_issue_groups_tests tests/issue_groups_tests.cpp src/app/issue_groups.cpp)
    target_link_libraries(issuetrace_issue_groups_tests PRIVATE issuetrace_local)
    issuetrace_enable_test_assertions(issuetrace_issue_groups_tests)
    add_test(NAME issuetrace_issue_groups_tests COMMAND issuetrace_issue_groups_tests)

    add_executable(issuetrace_worklists_tests tests/worklists_tests.cpp src/app/worklists.cpp)
    target_link_libraries(issuetrace_worklists_tests PRIVATE issuetrace_local)
    issuetrace_enable_test_assertions(issuetrace_worklists_tests)
    add_test(NAME issuetrace_worklists_tests COMMAND issuetrace_worklists_tests)

    add_executable(issuetrace_team_tasks_tests tests/team_tasks_tests.cpp
        src/app/team_tasks.cpp src/app/draft_buffer.cpp)
    target_link_libraries(issuetrace_team_tasks_tests PRIVATE issuetrace_local)
    issuetrace_enable_test_assertions(issuetrace_team_tasks_tests)
    add_test(NAME issuetrace_team_tasks_tests COMMAND issuetrace_team_tasks_tests)

    add_executable(issuetrace_dashboard_tests tests/dashboard_tests.cpp src/app/time_dashboard.cpp)
    target_link_libraries(issuetrace_dashboard_tests PRIVATE issuetrace_local)
    issuetrace_enable_test_assertions(issuetrace_dashboard_tests)
    add_test(NAME issuetrace_dashboard_tests COMMAND issuetrace_dashboard_tests)

    add_executable(issuetrace_form_template_tests
        tests/form_template_tests.cpp
        src/app/form_template.cpp
    )
    target_include_directories(issuetrace_form_template_tests PRIVATE src/app)
    target_compile_definitions(issuetrace_form_template_tests PRIVATE
        ISSUETRACE_DEFAULT_FORM_PATH="${CMAKE_CURRENT_SOURCE_DIR}/resources/templates/forms/default-issue.json"
    )
    target_link_libraries(issuetrace_form_template_tests PRIVATE Qt6::Core)
    issuetrace_enable_test_assertions(issuetrace_form_template_tests)
    add_test(NAME issuetrace_form_template_tests COMMAND issuetrace_form_template_tests)
    add_executable(issuetrace_issue_export_service_tests
        tests/issue_export_service_tests.cpp
        src/app/form_template.cpp
        src/app/issue_export_service.cpp
    )
    target_include_directories(issuetrace_issue_export_service_tests PRIVATE src/app)
    target_compile_definitions(issuetrace_issue_export_service_tests PRIVATE
        ISSUETRACE_DEFAULT_FORM_PATH="${CMAKE_CURRENT_SOURCE_DIR}/resources/templates/forms/default-issue.json"
        ISSUETRACE_DEFAULT_SUMMARY_PATH="${CMAKE_CURRENT_SOURCE_DIR}/resources/templates/summaries/default-summary.md"
    )
    target_link_libraries(issuetrace_issue_export_service_tests PRIVATE
        issuetrace_core
        Qt6::Core
    )
    issuetrace_enable_test_assertions(issuetrace_issue_export_service_tests)
    add_test(NAME issuetrace_issue_export_service_tests
        COMMAND issuetrace_issue_export_service_tests)
    if(NOT CMAKE_CROSSCOMPILING)
        add_test(NAME issuetrace_local_cli_integration
            COMMAND "${CMAKE_COMMAND}"
                -DCLI=$<TARGET_FILE:issuetrace-cli>
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/local_cli_integration.cmake")
        find_package(Python3 QUIET COMPONENTS Interpreter)
        if(Python3_Interpreter_FOUND)
            add_test(NAME issuetrace_desktop_startup COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/desktop_startup.py" $<TARGET_FILE:IssueTrace> "${PROJECT_VERSION}")
            add_test(NAME issuetrace_local_ai_integration COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/local_ai_integration.py" $<TARGET_FILE:issuetrace-cli>)
            set_tests_properties(issuetrace_local_ai_integration PROPERTIES TIMEOUT 30)
            add_executable(issuetrace_inbox_probe tests/inbox_probe.cpp src/app/relay_inbox.cpp)
            target_link_libraries(issuetrace_inbox_probe PRIVATE issuetrace_local Qt6::Network)
            add_test(NAME issuetrace_relay_inbox COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/relay_inbox.py" $<TARGET_FILE:issuetrace_inbox_probe>
                $<TARGET_FILE:issuetrace_ui_smoke>)
            add_test(NAME issuetrace_workspace_recovery COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/workspace_recovery.py" $<TARGET_FILE:issuetrace-cli>)
            set_tests_properties(issuetrace_workspace_recovery PROPERTIES TIMEOUT 90)
            add_test(NAME issuetrace_desk_load COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/desk_load.py" $<TARGET_FILE:issuetrace_ui_smoke>)
            set_tests_properties(issuetrace_desk_load PROPERTIES TIMEOUT 90)
            add_test(NAME issuetrace_relay_material_import COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/relay_material_import.py" $<TARGET_FILE:issuetrace-cli>)
        endif()
        add_executable(issuetrace_ui_smoke tests/ui_smoke.cpp)
        target_link_libraries(issuetrace_ui_smoke PRIVATE issuetrace_desktop)
        add_dependencies(issuetrace_ui_smoke issuetrace-cli)
        function(issuetrace_ui_test name scenario)
            add_test(NAME issuetrace_${name}_smoke
                COMMAND issuetrace_ui_smoke --verify-${scenario})
            set_tests_properties(issuetrace_${name}_smoke PROPERTIES
                ENVIRONMENT "QT_QPA_PLATFORM=offscreen;ISSUETRACE_TEST_CLI=$<TARGET_FILE:issuetrace-cli>"
                TIMEOUT 20)
        endfunction()
        issuetrace_ui_test(material_import material-import)
        issuetrace_ui_test(ui_scroll scroll-layout)
        issuetrace_ui_test(ui_status_refresh status-refresh)
        issuetrace_ui_test(custom_reminder custom-reminder)
        issuetrace_ui_test(worklist_sidebar worklist-sidebar)
        issuetrace_ui_test(team_tasks team-tasks)
        issuetrace_ui_test(return_evidence return-evidence)
        issuetrace_ui_test(description_image description-image)
        issuetrace_ui_test(timeline_edit timeline-edit)
        issuetrace_ui_test(tracked_duration_edit tracked-duration-edit)
        issuetrace_ui_test(explicit_metadata_save explicit-metadata-save)
        issuetrace_ui_test(detail_typing detail-typing)
        issuetrace_ui_test(management_conclusion management-conclusion)
        issuetrace_ui_test(lifecycle_calendar lifecycle-calendar)
        issuetrace_ui_test(two_pane_navigation two-pane-navigation)
    endif()
    if(WIN32)
        set(issuetrace_runtime_destination ".")
    else()
        set(issuetrace_runtime_destination "${CMAKE_INSTALL_BINDIR}")
    endif()
    install(TARGETS IssueTrace
        BUNDLE DESTINATION .
        RUNTIME DESTINATION "${issuetrace_runtime_destination}"
    )
    install(TARGETS IssueTraceUpdater issuetrace-cli
        RUNTIME DESTINATION "${issuetrace_runtime_destination}"
    )
    install(FILES LICENSE THIRD_PARTY_NOTICES.md DESTINATION .)
    install(FILES "${desk_http_SOURCE_DIR}/LICENSE" DESTINATION licenses RENAME cpp-httplib.txt)
    install(FILES docs/ai-integration.md DESTINATION docs)
    install(FILES integrations/issue_trace_mcp.py DESTINATION integrations)
    install(FILES skills/issuetrace-desk/SKILL.md DESTINATION skills/issuetrace-desk)
    # Qt's deployment tool must run natively for the target platform. Native
    # builds use the official deployment API; cross builds are staged by the
    # platform packaging script using PE dependency inspection.
    if(NOT CMAKE_CROSSCOMPILING)
        qt_generate_deploy_qml_app_script(
            TARGET IssueTrace
            OUTPUT_SCRIPT issuetrace_deploy_script
            NO_TRANSLATIONS
            NO_UNSUPPORTED_PLATFORM_ERROR
        )
        install(SCRIPT "${issuetrace_deploy_script}")
        if(APPLE)
            configure_file(packaging/fix-macos-cli.cmake.in
                "${CMAKE_CURRENT_BINARY_DIR}/fix-macos-cli.cmake" @ONLY)
            install(SCRIPT "${CMAKE_CURRENT_BINARY_DIR}/fix-macos-cli.cmake")
        endif()
    endif()
endif()
