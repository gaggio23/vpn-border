cmake_minimum_required(VERSION 3.24)
project(vpn-border VERSION 0.1.4 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_AUTOMOC ON)

include(GNUInstallDirs)
find_package(Qt6 6.8 REQUIRED COMPONENTS Core Gui DBus)
find_package(LayerShellQt 6.6 REQUIRED)
find_package(PkgConfig REQUIRED)
pkg_check_modules(Wayland REQUIRED IMPORTED_TARGET wayland-client)

set(VPN_BORDER_DESKTOP_ID "local.vpn_border")
add_executable(vpn-border
    src/main.cpp
    src/border_manager.cpp
    src/border_surface.cpp
    src/config.cpp
    src/vpn_monitor.cpp
)
target_compile_definitions(vpn-border PRIVATE
    VPN_BORDER_VERSION="${PROJECT_VERSION}"
    VPN_BORDER_DESKTOP_ID="${VPN_BORDER_DESKTOP_ID}"
)
target_link_libraries(vpn-border PRIVATE Qt6::Gui Qt6::DBus LayerShellQt::Interface PkgConfig::Wayland)
target_compile_options(vpn-border PRIVATE -Wall -Wextra -Wpedantic)

include(CTest)
if(BUILD_TESTING)
    find_package(Qt6 6.8 REQUIRED COMPONENTS Test)
    find_program(DBUS_RUN_SESSION dbus-run-session REQUIRED)

    add_executable(config_test tests/config_test.cpp src/config.cpp)
    target_include_directories(config_test PRIVATE src)
    target_link_libraries(config_test PRIVATE Qt6::Gui Qt6::Test)
    target_compile_options(config_test PRIVATE -Wall -Wextra -Wpedantic)
    add_test(NAME config COMMAND config_test)

    add_executable(vpn_monitor_test tests/vpn_monitor_test.cpp src/vpn_monitor.cpp)
    target_include_directories(vpn_monitor_test PRIVATE src)
    target_link_libraries(vpn_monitor_test PRIVATE Qt6::DBus Qt6::Test)
    target_compile_options(vpn_monitor_test PRIVATE -Wall -Wextra -Wpedantic)
    add_test(NAME vpn_monitor COMMAND "${DBUS_RUN_SESSION}" -- $<TARGET_FILE:vpn_monitor_test>)
    set_tests_properties(vpn_monitor PROPERTIES ENVIRONMENT "DBUS_SYSTEM_BUS_ADDRESS=vpn-border-test-placeholder"
                                                 TIMEOUT 45)

    add_executable(border_manager_test tests/border_manager_test.cpp src/border_manager.cpp src/border_surface.cpp)
    target_include_directories(border_manager_test PRIVATE src)
    target_link_libraries(border_manager_test PRIVATE Qt6::Gui Qt6::Test LayerShellQt::Interface PkgConfig::Wayland)
    target_compile_options(border_manager_test PRIVATE -Wall -Wextra -Wpedantic)
    add_test(NAME border_manager COMMAND border_manager_test)
    set_tests_properties(border_manager PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
endif()

set(VPN_BORDER_SYSTEMD_USER_UNIT_DIR "lib/systemd/user" CACHE STRING
    "Directory for the systemd user unit, absolute or relative to the install prefix")
configure_file(systemd/vpn-border.service.in vpn-border.service @ONLY)

set(VPN_BORDER_DESKTOP_ENTRY_DIR "${CMAKE_INSTALL_DATADIR}/applications" CACHE STRING
    "Directory for the desktop entry, absolute or relative to the install prefix")
set(VPN_BORDER_DESKTOP_EXEC "${CMAKE_INSTALL_FULL_BINDIR}/vpn-border")
# Exec is quoted in the template. Desktop entry string escapes precede Exec quoting.
string(REPLACE [[\]] [[\\\\]] VPN_BORDER_DESKTOP_EXEC "${VPN_BORDER_DESKTOP_EXEC}")
foreach(character IN ITEMS [["]] [[`]] [[$]])
    string(REPLACE "${character}" "\\\\${character}" VPN_BORDER_DESKTOP_EXEC "${VPN_BORDER_DESKTOP_EXEC}")
endforeach()
string(REPLACE "%" "%%" VPN_BORDER_DESKTOP_EXEC "${VPN_BORDER_DESKTOP_EXEC}")
set(desktop_entry "${CMAKE_CURRENT_BINARY_DIR}/${VPN_BORDER_DESKTOP_ID}.desktop")
configure_file(packaging/vpn-border.desktop.in "${desktop_entry}" @ONLY)

install(TARGETS vpn-border RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
install(FILES "${CMAKE_CURRENT_BINARY_DIR}/vpn-border.service"
        DESTINATION "${VPN_BORDER_SYSTEMD_USER_UNIT_DIR}")
install(FILES "${desktop_entry}" DESTINATION "${VPN_BORDER_DESKTOP_ENTRY_DIR}")
install(FILES config/config.ini.example DESTINATION "${CMAKE_INSTALL_DATADIR}/vpn-border")
install(FILES LICENSE DESTINATION "${CMAKE_INSTALL_DATADIR}/licenses/vpn-border")
