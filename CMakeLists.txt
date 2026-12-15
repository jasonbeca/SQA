cmake_minimum_required(VERSION 3.24)
project(SQA VERSION 1.2.3 LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
find_package(Qt6 6.2 REQUIRED COMPONENTS Widgets Concurrent)
qt_standard_project_setup()
include_directories(src)
set(SQA_SOURCES
    src/main.cpp
    src/main_window.cpp
    src/canvas.cpp
    src/syntax_dock_widget.cpp
    src/stream_dock_widget.cpp
    src/decode_manager.cpp
    src/report_exporter.cpp
    src/diff_view_dialog.cpp
    src/yuv_config_dialog.cpp
    src/hrd_buffer_widget.cpp
    src/qm_visual_widget.cpp
    src/i18n_manager.cpp
)
if(WIN32)
  # Version resource for sqa.exe; generated so the embedded version always
  # follows project(SQA VERSION ...).
  configure_file(src/app_version.rc.in ${CMAKE_CURRENT_BINARY_DIR}/app_version.rc @ONLY)
  list(APPEND SQA_SOURCES src/app.rc ${CMAKE_CURRENT_BINARY_DIR}/app_version.rc)
  qt_add_executable(sqa WIN32 ${SQA_SOURCES})
else()
  qt_add_executable(sqa ${SQA_SOURCES})
endif()
target_compile_definitions(sqa PRIVATE SQA_VERSION_STRING="${PROJECT_VERSION}")
target_include_directories(sqa PRIVATE src)
target_link_libraries(sqa PRIVATE Qt6::Widgets Qt6::Concurrent)
target_precompile_headers(sqa PRIVATE <QtWidgets> <QtConcurrent>)
add_executable(sqa_inspect src/inspect.cpp)
target_link_libraries(sqa_inspect PRIVATE Qt6::Core)
target_compile_options(sqa PRIVATE $<$<CXX_COMPILER_ID:GNU>:-Wall;-Wextra;-Wpedantic>)

# --- Installation ---
include(GNUInstallDirs)
install(TARGETS sqa sqa_inspect
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
)
install(FILES README.md install/RELEASE_NOTES.md
    DESTINATION ${CMAKE_INSTALL_DATADIR}/doc/sqa
)
if(WIN32)
    install(FILES icon/sqa.ico icon/icon_256.png
        DESTINATION ${CMAKE_INSTALL_BINDIR}
    )
endif()

