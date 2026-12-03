# SPDX-License-Identifier: GPL-3.0-or-later
find_package(Qt6 6.5 REQUIRED COMPONENTS Core Gui Quick QuickControls2 HttpServer WebSockets Network)
qt_standard_project_setup(REQUIRES 6.5)

qt_add_executable(aether WIN32
    main.cpp
    app_controller.cpp
    measure_controllers.cpp
    spl_gen_ir.cpp
    remote.cpp
    plotview.cpp
    spectrogramview.cpp
    controllers.hpp
)

set_source_files_properties(qml/Theme.qml PROPERTIES QT_QML_SINGLETON_TYPE TRUE)

qt_add_qml_module(aether
    URI Aether
    VERSION 1.0
    SOURCES plotview.hpp spectrogramview.hpp
    QML_FILES
        qml/Main.qml
        qml/Theme.qml
        qml/Plot.qml
        qml/Panel.qml
        qml/LevelMeter.qml
        qml/Field.qml
        qml/AlertBanners.qml
        qml/RtaPage.qml
        qml/TransferPage.qml
        qml/ImpulsePage.qml
        qml/SplPage.qml
        qml/GeneratorPage.qml
        qml/DevicesPage.qml
        qml/CalibrationPage.qml
        qml/DataPage.qml
        qml/RemotePage.qml
        qml/SettingsPage.qml
    RESOURCES
        web/index.html
)

# Logo: the exe icon and version info on Windows; PNG sizes for the window icon and the toolbar.
if(WIN32)
    enable_language(RC)
    target_sources(aether PRIVATE aether.rc)
    set_source_files_properties(aether.rc PROPERTIES OBJECT_DEPENDS ${CMAKE_SOURCE_DIR}/assets/logo/aether.ico)
endif()
qt_add_resources(aether "aether_logo"
    PREFIX "/logo"
    BASE ${CMAKE_SOURCE_DIR}/assets/logo
    FILES ${CMAKE_SOURCE_DIR}/assets/logo/aether-16.png ${CMAKE_SOURCE_DIR}/assets/logo/aether-24.png
          ${CMAKE_SOURCE_DIR}/assets/logo/aether-32.png ${CMAKE_SOURCE_DIR}/assets/logo/aether-48.png
          ${CMAKE_SOURCE_DIR}/assets/logo/aether-64.png ${CMAKE_SOURCE_DIR}/assets/logo/aether-128.png
          ${CMAKE_SOURCE_DIR}/assets/logo/aether-256.png)

# The user guide (docs/guide) and its screenshots (docs/images) are built into the executable; the app extracts
# them to the user's data folder and opens them in the browser (AppController::openGuide).
file(GLOB AETHER_GUIDE_IMAGES CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/docs/images/*.jpg)
qt_add_resources(aether "aether_guide"
    PREFIX "/guide"
    BASE ${CMAKE_SOURCE_DIR}/docs
    FILES ${CMAKE_SOURCE_DIR}/docs/guide/index.html ${AETHER_GUIDE_IMAGES})

target_link_libraries(aether PRIVATE
    Qt6::Core Qt6::Gui Qt6::Quick Qt6::QuickControls2 Qt6::HttpServer Qt6::WebSockets Qt6::Network
    aether_data aether_engine aether_audio aether_dsp)
target_include_directories(aether PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
aether_configure_target(aether)
set_target_properties(aether PROPERTIES OUTPUT_NAME "Aether")

install(TARGETS aether RUNTIME DESTINATION bin)
