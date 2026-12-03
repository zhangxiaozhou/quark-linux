cmake_minimum_required(VERSION 3.19)
project(quark-linux VERSION 0.8.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(Qt6 6.8 REQUIRED COMPONENTS Core Widgets Network WebEngineWidgets)
set(CMAKE_AUTORCC ON)   # icons/icons.qrc（qt_standard_project_setup 不含 AUTORCC）
find_package(CURL REQUIRED)

# libmpv (embedded video playback, optional — falls back to external mpv)
find_package(PkgConfig QUIET)
if(PkgConfig_FOUND)
    pkg_check_modules(MPV IMPORTED_TARGET mpv)
endif()

qt_standard_project_setup()

qt_add_executable(quark-linux
    main.cpp
    curlhttp.h curlhttp.cpp
    quarkapi.h quarkapi.cpp
    qrlogindialog.h qrlogindialog.cpp
    weblogindialog.h weblogindialog.cpp
    filelistmodel.h filelistmodel.cpp
    transfermanager.h transfermanager.cpp
    playerwindow.h playerwindow.cpp
    dirpickdialog.h dirpickdialog.cpp
    imageviewerdialog.h imageviewerdialog.cpp
    documentviewerdialog.h documentviewerdialog.cpp
    sharedialog.h sharedialog.cpp
    mainwindow.h mainwindow.cpp
    icons/icons.qrc   # 应用图标：手写 qrc 控制 alias（qt_add_resources(FILES) 会生成 /icons/icons/... 双层路径）
    third_party/qrcodegen.cpp
)

target_include_directories(quark-linux PRIVATE third_party)

target_link_libraries(quark-linux PRIVATE
    Qt::Core
    Qt::Widgets
    Qt::Network
    Qt::WebEngineWidgets
    CURL::libcurl
)

if(TARGET PkgConfig::MPV)
    target_link_libraries(quark-linux PRIVATE PkgConfig::MPV)
    target_compile_definitions(quark-linux PRIVATE HAVE_MPV=1)
else()
    message(STATUS "libmpv not found - player will launch external mpv")
endif()

install(TARGETS quark-linux RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
