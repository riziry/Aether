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

target_link_libraries(aether PRIVATE
    Qt6::Core Qt6::Gui Qt6::Quick Qt6::QuickControls2 Qt6::HttpServer Qt6::WebSockets Qt6::Network
    aether_data aether_engine aether_audio aether_dsp)
target_include_directories(aether PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
aether_configure_target(aether)
set_target_properties(aether PROPERTIES OUTPUT_NAME "Aether")

install(TARGETS aether RUNTIME DESTINATION bin)
