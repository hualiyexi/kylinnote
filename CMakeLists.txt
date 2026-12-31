cmake_minimum_required(VERSION 3.5)

project(kylinmemo
        VERSION 1.3.2
        LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 14)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
# Qt 5.5/CMake 3.5 AUTOMOC writes test_*.moc into the build root; add the
# current binary/source directories to target include paths so #include
# "tst_foo.moc" resolves without per-target hacks.
set(CMAKE_INCLUDE_CURRENT_DIR ON)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()
if(MSVC)
    # Keep CMake's per-compiler Release flags; GCC's -O2 is not valid on MSVC.
    add_compile_options(/utf-8)
endif()

include(CTest)
option(KYLINMEMO_WITH_DBUS "Build the optional Linux D-Bus adapter" ${UNIX})
option(KYLINMEMO_REQUIRE_X11 "Fail if Linux global-hotkey support cannot be built" OFF)

find_package(Qt5 5.5 REQUIRED COMPONENTS Core Gui Widgets Sql Network Svg)
if(UNIX AND NOT APPLE AND KYLINMEMO_WITH_DBUS)
    find_package(Qt5 5.5 REQUIRED COMPONENTS DBus)
endif()
message(STATUS "Qt version: ${Qt5Core_VERSION}; Qt directory: ${Qt5_DIR}")

# Explicit source lists: no recursive glob that silently picks up stale UI/tests.
set(KYLINMEMO_CORE_SOURCES
    src/Common.cpp
    src/domain/ViewSpec.cpp
    src/domain/FilterSpec.cpp
    src/domain/TaskDrop.cpp
    src/domain/InternalLink.cpp
    src/db/Database.cpp
    src/db/TaskRepository.cpp
    src/domain/Recurrence.cpp
    src/app/Settings.cpp
    src/app/Branding.cpp
    src/app/UsageStatistics.cpp
    src/app/StatsService.cpp
    src/app/AttachmentStore.cpp
    src/app/Journal.cpp
    src/app/TaskStore.cpp
    src/app/TextStatistics.cpp
    src/app/WebTaskApi.cpp
    src/localweb/LocalWebServer.cpp
    src/app/ReminderScheduler.cpp
    src/app/SingleInstanceGuard.cpp
    src/app/LegacyImport.cpp
    src/app/updates/InstallIdentity.cpp
    src/app/updates/UpdateManifest.cpp
    src/app/updates/UpdateService.cpp
    src/app/updates/InstallCoordinator.cpp
    src/platform/Autostart.cpp
    src/platform/DesktopBranding.cpp
    src/platform/InstanceChannel.cpp
    src/platform/UpdateInstaller.cpp
)
add_library(kylinmemo_core STATIC ${KYLINMEMO_CORE_SOURCES})
target_include_directories(kylinmemo_core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")
# Common.cpp uses QTextDocument, so the domain library also needs QtGui.
target_link_libraries(kylinmemo_core PUBLIC Qt5::Core Qt5::Gui Qt5::Sql Qt5::Network)
target_compile_definitions(kylinmemo_core PUBLIC
    KYLINMEMO_VERSION="${PROJECT_VERSION}")

set(KYLINMEMO_UI_SOURCES
    src/app/KylinMemoApp.cpp
    src/app/NoteManager.cpp
    src/app/TrayController.cpp
    src/platform/ScreenFit.cpp
    src/platform/SystemShadow.cpp
    src/platform/GlobalHotkey.cpp
    src/ui/NoteWidget.cpp
    src/ui/TodayWidget.cpp
    src/ui/TitleBar.cpp
    src/ui/ResizeGrip.cpp
    src/ui/ColorTheme.cpp
    src/ui/NoteChecklist.cpp
    src/ui/AttachmentWidget.cpp
    src/ui/design/DesignTokens.cpp
    src/ui/design/ThemeManager.cpp
    src/ui/design/TypeSystem.cpp
    src/ui/design/QssBuilder.cpp
    src/ui/AppIcons.cpp
    src/ui/AppToolTip.cpp
    src/ui/icons/IconData.gen.cpp
    src/ui/AppStyle.cpp
    src/ui/Markdown.cpp
    src/ui/EntityHoverPreview.cpp
    src/ui/EntityPicker.cpp
    src/ui/MarkdownEditor.cpp
    src/ui/FormatToolbar.cpp
    src/ui/PopupMenu.cpp
    src/ui/ToastIsland.cpp
    src/ui/DatePickerPopup.cpp
    src/ui/NoteSchedulePopup.cpp
    src/ui/ReminderPopup.cpp
    src/ui/UpdateDialog.cpp
    src/ui/StatsDialog.cpp
)
if(UNIX AND NOT APPLE AND KYLINMEMO_WITH_DBUS)
    list(APPEND KYLINMEMO_UI_SOURCES src/app/DbusAdapter.cpp)
endif()
add_library(kylinmemo_ui STATIC ${KYLINMEMO_UI_SOURCES})
target_include_directories(kylinmemo_ui PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_link_libraries(kylinmemo_ui PUBLIC kylinmemo_core Qt5::Widgets Qt5::Svg)
if(UNIX AND NOT APPLE AND KYLINMEMO_WITH_DBUS)
    target_link_libraries(kylinmemo_ui PUBLIC Qt5::DBus)
    target_compile_definitions(kylinmemo_ui PUBLIC KYLINMEMO_HAVE_DBUS=1)
endif()

if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/ui/Markdown.cpp")
    set(MD4C_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/third_party/md4c")
    if(EXISTS "${MD4C_ROOT}/md4c.c")
        set(MD4C_CORE "${MD4C_ROOT}")
        set(MD4C_HTML "${MD4C_ROOT}")
    else()
        set(MD4C_CORE "${MD4C_ROOT}/src")
        set(MD4C_HTML "${MD4C_ROOT}/src")
        if(EXISTS "${MD4C_ROOT}/md4c-html/md4c-html.c")
            set(MD4C_HTML "${MD4C_ROOT}/md4c-html")
        endif()
    endif()
    foreach(source IN ITEMS "${MD4C_CORE}/md4c.c" "${MD4C_HTML}/md4c-html.c" "${MD4C_HTML}/entity.c")
        if(NOT EXISTS "${source}")
            message(FATAL_ERROR "Vendored md4c 0.5.2 source is missing: ${source}")
        endif()
    endforeach()
    add_library(kylinmemo_md4c STATIC
        "${MD4C_CORE}/md4c.c" "${MD4C_HTML}/md4c-html.c" "${MD4C_HTML}/entity.c")
    set_target_properties(kylinmemo_md4c PROPERTIES AUTOMOC OFF C_STANDARD 99)
    target_include_directories(kylinmemo_md4c PUBLIC "${MD4C_CORE}" "${MD4C_HTML}")
    target_link_libraries(kylinmemo_ui PUBLIC kylinmemo_md4c)
endif()

# X11 hotkeys are a Linux capability, never probe/link host X11 on Windows.
if(UNIX AND NOT APPLE)
    find_package(X11)
    if(X11_FOUND)
        target_include_directories(kylinmemo_ui PRIVATE ${X11_INCLUDE_DIR})
        target_link_libraries(kylinmemo_ui PRIVATE ${X11_LIBRARIES})
        target_compile_definitions(kylinmemo_ui PRIVATE KYLINMEMO_HAVE_X11=1)
        message(STATUS "X11 global hotkeys enabled")
    elseif(KYLINMEMO_REQUIRE_X11)
        message(FATAL_ERROR "X11 development headers/libraries are required (install libx11-dev)")
    else()
        message(WARNING "X11 unavailable: shortcuts only work while a note has focus")
    endif()
endif()

if(WIN32)
    enable_language(RC)
    # 正式应用绝不创建控制台窗口。打包脚本用独立启动器检查 --smoke-test 退出码。
    add_executable(kylinmemo WIN32 src/main.cpp packaging/windows/kylinmemo.rc)
    target_include_directories(kylinmemo PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/packaging/windows")
    set_source_files_properties(packaging/windows/kylinmemo.rc PROPERTIES
        OBJECT_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/packaging/windows/kylinmemo.ico"
        COMPILE_DEFINITIONS "KYLINMEMO_VERSION_MAJOR=${PROJECT_VERSION_MAJOR};KYLINMEMO_VERSION_MINOR=${PROJECT_VERSION_MINOR};KYLINMEMO_VERSION_PATCH=${PROJECT_VERSION_PATCH}")
else()
    add_executable(kylinmemo src/main.cpp)
endif()
target_link_libraries(kylinmemo PRIVATE kylinmemo_ui)

# The helper must keep running independently while the old app exits.
if(WIN32)
    add_executable(kylinmemo-updater WIN32 src/platform/UpdateHelperMain.cpp src/platform/StandaloneUpdater.cpp)
else()
    add_executable(kylinmemo-updater src/platform/UpdateHelperMain.cpp src/platform/StandaloneUpdater.cpp)
endif()
target_include_directories(kylinmemo-updater PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_link_libraries(kylinmemo-updater PRIVATE Qt5::Core)
target_compile_definitions(kylinmemo-updater PRIVATE KYLINMEMO_VERSION="${PROJECT_VERSION}")
add_dependencies(kylinmemo kylinmemo-updater)

# Build JS outside the legacy container. Copy the same assets into the build
# tree and install directories without requiring Node.js on target machines.
set(KYLINMEMO_WEB_DIST "${CMAKE_CURRENT_SOURCE_DIR}/web/dist")
if(NOT EXISTS "${KYLINMEMO_WEB_DIST}/index.html")
    message(FATAL_ERROR "Missing web/dist/index.html. Run 'npm --prefix web ci --ignore-scripts --no-audit --no-fund' and 'npm --prefix web run build' first.")
endif()
if(WIN32)
    install(DIRECTORY "${KYLINMEMO_WEB_DIST}/" DESTINATION web)
else()
    install(DIRECTORY "${KYLINMEMO_WEB_DIST}/" DESTINATION share/kylinmemo/web)
endif()
add_custom_target(kylinmemo_web_assets
    COMMAND ${CMAKE_COMMAND} -E remove_directory "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/web"
    COMMAND ${CMAKE_COMMAND} -E copy_directory "${KYLINMEMO_WEB_DIST}" "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/web"
    VERBATIM)
add_dependencies(kylinmemo kylinmemo_web_assets)

if(BUILD_TESTING)
    find_package(Qt5 5.5 REQUIRED COMPONENTS Test)
    # Windows 的 offscreen 平台插件不读系统字体目录，会退化成无字形渲染
    # 并刷 QFontDatabase 警告。显式指向系统字体，让截图与文本度量可信。
    set(KYLINMEMO_TEST_ENV "QT_QPA_PLATFORM=offscreen" "KYLINMEMO_EMOJI_FONT=${CMAKE_CURRENT_SOURCE_DIR}/src/resources/fonts/NotoEmoji-Regular.ttf")
    if(WIN32)
        file(TO_CMAKE_PATH "$ENV{WINDIR}/Fonts" KYLINMEMO_WIN_FONTS)
        list(APPEND KYLINMEMO_TEST_ENV "QT_QPA_FONTDIR=${KYLINMEMO_WIN_FONTS}")
    elseif(UNIX AND NOT APPLE)
        # Qt 5.5 的 QBasicFontDatabase 不递归扫描发行版字体子目录；旧 Qt 的
        # 离线测试需要构建树内的扁平字体目录。只影响 CTest 环境，不改应用配置，
        # 不随包分发字体，也不新增系统依赖（CI 已安装 fonts-dejavu-core 与
        # fonts-wqy-microhei）。
        set(_kylin_qt_version_for_tests "${Qt5Core_VERSION_STRING}")
        if(NOT _kylin_qt_version_for_tests)
            set(_kylin_qt_version_for_tests "${Qt5Core_VERSION}")
        endif()
        if(_kylin_qt_version_for_tests AND _kylin_qt_version_for_tests VERSION_LESS 5.6)
            set(KYLINMEMO_TEST_FONTS_DIR "${CMAKE_BINARY_DIR}/test-fonts")
            file(MAKE_DIRECTORY "${KYLINMEMO_TEST_FONTS_DIR}")
            file(GLOB _kylin_dejavu_fonts
                "/usr/share/fonts/truetype/dejavu/DejaVuSans*.ttf")
            file(GLOB _kylin_wqy_fonts
                "/usr/share/fonts/truetype/wqy/wqy-microhei.ttc")
            if(NOT _kylin_dejavu_fonts OR NOT _kylin_wqy_fonts)
                message(FATAL_ERROR
                    "Legacy Qt ${_kylin_qt_version_for_tests} offscreen tests require a flat "
                    "QT_QPA_FONTDIR. Install fonts-dejavu-core and fonts-wqy-microhei "
                    "(expected DejaVuSans*.ttf and wqy-microhei.ttc).")
            endif()
            foreach(_font_file ${_kylin_dejavu_fonts} ${_kylin_wqy_fonts})
                file(COPY "${_font_file}" DESTINATION "${KYLINMEMO_TEST_FONTS_DIR}")
            endforeach()
            list(APPEND KYLINMEMO_TEST_ENV "QT_QPA_FONTDIR=${KYLINMEMO_TEST_FONTS_DIR}")
            message(STATUS "Legacy Qt test fonts: ${KYLINMEMO_TEST_FONTS_DIR} (Qt ${_kylin_qt_version_for_tests})")
        endif()
    endif()
    # Until parity checks are ported, keep legacy UI fixtures out of the app.
    add_library(kylinmemo_ui_fixtures STATIC
        src/ui/ActivityLogDialog.cpp
        src/ui/TaskListModel.cpp
        src/ui/TaskListView.cpp
        src/ui/TaskDelegate.cpp
        src/ui/TaskDateController.cpp
        src/ui/ListAppearance.cpp
        src/ui/GlyphButton.cpp
        src/ui/NavigationListWidget.cpp
        src/ui/SidebarSectionHeader.cpp
        src/ui/SmartListSettingsWidget.cpp
        src/ui/ModalDialog.cpp
        src/ui/MenuComboBox.cpp
        src/ui/ListEditorDialog.cpp
        src/ui/FolderEditorDialog.cpp
        src/ui/ColorPickerPopup.cpp
        src/ui/EmojiPickerPopup.cpp
        src/ui/SettingsDialog.cpp
        src/ui/TaskDetailWidget.cpp
        src/ui/DisplaySettingsDialog.cpp
        src/ui/TaskPanel.cpp
        src/ui/EntityCommands.cpp
        src/ui/DetailPopups.cpp
        src/ui/WindowChrome.cpp
        src/ui/WorkspaceSurface.cpp
        src/ui/WindowBorderOverlay.cpp
    )
    target_link_libraries(kylinmemo_ui_fixtures PUBLIC kylinmemo_ui)

    function(kylinmemo_add_qtest test)
        if(WIN32)
            # Hosted Windows CTest runs can lose QtTest's standard output.
            add_test(NAME ${test} COMMAND test_${test} -o -,txt
                -o "${CMAKE_BINARY_DIR}/Testing/Temporary/QtTest-${test}.log,txt")
        else()
            add_test(NAME ${test} COMMAND test_${test})
        endif()
    endfunction()

    foreach(test IN ITEMS tasks ui updates stats branding localweb webtaskapi todaywidget autostart webdesktop filterspec storage_v11)
        if(NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/tst_${test}.cpp")
            message(FATAL_ERROR "BUILD_TESTING requires tests/tst_${test}.cpp")
        endif()
        add_executable(test_${test} "tests/tst_${test}.cpp")
        if(test STREQUAL "updates")
            target_sources(test_updates PRIVATE src/platform/StandaloneUpdater.cpp)
            add_dependencies(test_updates kylinmemo-updater)
        endif()
        target_compile_definitions(test_${test} PRIVATE KYLINMEMO_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
        if(test STREQUAL "tasks" OR test STREQUAL "branding" OR test STREQUAL "webtaskapi")
            target_link_libraries(test_${test} PRIVATE kylinmemo_core Qt5::Test Qt5::Widgets)
        elseif(test STREQUAL "updates" OR test STREQUAL "stats" OR test STREQUAL "localweb" OR test STREQUAL "autostart" OR test STREQUAL "filterspec" OR test STREQUAL "storage_v11")
            target_link_libraries(test_${test} PRIVATE kylinmemo_core Qt5::Test)
        elseif(test STREQUAL "ui")
            add_dependencies(test_ui kylinmemo_web_assets)
            target_link_libraries(test_ui PRIVATE kylinmemo_ui_fixtures Qt5::Test)
        else()
            target_link_libraries(test_${test} PRIVATE kylinmemo_ui Qt5::Test)
            if(test STREQUAL "webdesktop")
                add_dependencies(test_webdesktop kylinmemo_web_assets)
            endif()
        endif()
        kylinmemo_add_qtest(${test})
        set_tests_properties(${test} PROPERTIES
            ENVIRONMENT "${KYLINMEMO_TEST_ENV}"
            TIMEOUT 180)
    endforeach()
    add_executable(test_legacyimport tests/tst_legacyimport.cpp)
    target_link_libraries(test_legacyimport PRIVATE kylinmemo_core Qt5::Test)
    kylinmemo_add_qtest(legacyimport)
    set_tests_properties(legacyimport PROPERTIES TIMEOUT 180)
    if(WIN32)
        # Popups and editor hit testing need the native window system, not offscreen.
        add_executable(test_lineplus tests/tst_lineplus.cpp)
        target_link_libraries(test_lineplus PRIVATE kylinmemo_ui_fixtures Qt5::Test)
        kylinmemo_add_qtest(lineplus)
        set_tests_properties(lineplus PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=windows" RUN_SERIAL TRUE TIMEOUT 180)
    endif()
endif()

if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/resources/fonts/NotoEmoji-Regular.ttf")
    if(WIN32)
        install(FILES src/resources/fonts/NotoEmoji-Regular.ttf DESTINATION fonts)
        install(FILES src/resources/fonts/OFL.txt DESTINATION . RENAME NotoEmoji-OFL.txt)
    else()
        install(FILES src/resources/fonts/NotoEmoji-Regular.ttf DESTINATION share/kylinmemo/fonts)
        install(FILES src/resources/fonts/OFL.txt DESTINATION share/doc/kylinmemo RENAME NotoEmoji-OFL.txt)
    endif()
endif()
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/THIRD_PARTY.md")
    install(FILES THIRD_PARTY.md DESTINATION share/doc/kylinmemo)
endif()
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/web/src/assets/emoji/LICENSE-GRAPHICS")
    install(FILES
        web/src/assets/emoji/LICENSE-GRAPHICS
        web/src/assets/emoji/NOTICE.txt
        DESTINATION share/doc/kylinmemo)
endif()
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/third_party/md4c/LICENSE.md")
    install(FILES third_party/md4c/LICENSE.md DESTINATION share/doc/kylinmemo)
endif()
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/packaging/windows/Qt-LICENSE.LGPLv3.txt")
    install(FILES packaging/windows/Qt-LICENSE.LGPLv3.txt DESTINATION share/doc/kylinmemo)
endif()
if(WIN32)
    install(TARGETS kylinmemo kylinmemo-updater RUNTIME DESTINATION .)
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/THIRD_PARTY.md")
        install(FILES THIRD_PARTY.md DESTINATION .)
    endif()
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/web/src/assets/emoji/LICENSE-GRAPHICS")
        install(FILES
            web/src/assets/emoji/LICENSE-GRAPHICS
            web/src/assets/emoji/NOTICE.txt
            DESTINATION .)
    endif()
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/third_party/md4c/LICENSE.md")
        install(FILES third_party/md4c/LICENSE.md DESTINATION . RENAME md4c-LICENSE.txt)
    endif()
else()
    install(TARGETS kylinmemo RUNTIME DESTINATION bin)
    install(TARGETS kylinmemo-updater RUNTIME DESTINATION lib/kylinmemo)
endif()
if(UNIX AND NOT APPLE)
    install(FILES packaging/KylinMemo.desktop DESTINATION share/applications)
    install(FILES src/resources/icons/kylinmemo.svg DESTINATION share/icons/hicolor/scalable/apps)
endif()
