cmake_minimum_required(VERSION 3.16)
project(ble_ssh C)

set(CMAKE_C_STANDARD 99)
set(CMAKE_C_EXTENSIONS ON)

include(GNUInstallDirs)

# Where the generated unit is installed (relative to the prefix, or absolute). Not LIBDIR:
# on Debian that is multiarch (lib/aarch64-linux-gnu), but systemd only looks in lib/.
set(BLE_SSH_SYSTEMD_UNITDIR "lib/systemd/system" CACHE STRING "systemd system unit directory")
set(BLE_SSH_SYSUSERSDIR "lib/sysusers.d" CACHE STRING "systemd sysusers.d directory")
# The unit reads optional settings from <sysconfdir>/default/ble-ssh; /etc on every normal system.
set(BLE_SSH_SYSCONFDIR "/etc" CACHE PATH "System configuration directory used by the systemd unit")

find_package(PkgConfig REQUIRED)
pkg_check_modules(GLIB REQUIRED glib-2.0 gio-2.0 gio-unix-2.0)
include_directories(${GLIB_INCLUDE_DIRS})

# Use only the GLib API of this version (GLIB_VERSION_<major>_<minor>), for bluez_inc too. Newer
# GLib headers otherwise swap in newer functions (g_string_free() becomes
# g_string_free_and_steal() from 2.76), and a binary built on a new distribution would not
# start on a device with an older GLib. Using a newer function is then a compile warning.
set(BLE_SSH_GLIB_API "2_58" CACHE STRING "Oldest GLib API used, as <major>_<minor>")
add_compile_definitions(GLIB_VERSION_MIN_REQUIRED=GLIB_VERSION_${BLE_SSH_GLIB_API}
                        GLIB_VERSION_MAX_ALLOWED=GLIB_VERSION_${BLE_SSH_GLIB_API})

# Only the bluez_inc library, not its examples/tests. EXCLUDE_FROM_ALL keeps its headers and
# static library out of `cmake --install`; it is still built because our targets link to it.
add_subdirectory(external/bluez_inc/binc EXCLUDE_FROM_ALL)

add_executable(ble_ssh_server src/ble_ssh_server.c src/l2cap_tunnel.c src/sd_notify.c)
target_link_libraries(ble_ssh_server Binc)

add_executable(ble_ssh_client src/ble_ssh_client.c)
target_link_libraries(ble_ssh_client Binc)

# l2cap_tunnel.c on its own (GLib only, no bluez_inc), as a program would take it; not installed.
add_executable(l2cap_echo examples/l2cap_echo.c src/l2cap_tunnel.c)
target_include_directories(l2cap_echo PRIVATE src)
target_link_libraries(l2cap_echo ${GLIB_LIBRARIES})

# Unit tests that need no Bluetooth (ctest); not installed. Packages can skip them with
# -DBUILD_TESTING=OFF (buildroot does).
include(CTest)
set(BLE_SSH_TESTS)
if(BUILD_TESTING)
    add_executable(end_marker_test tests/end_marker_test.c)
    target_include_directories(end_marker_test PRIVATE src)
    target_link_libraries(end_marker_test ${GLIB_LIBRARIES})
    add_test(NAME end_marker COMMAND end_marker_test)

    # Includes src/l2cap_tunnel.c itself, to reach its internals.
    add_executable(l2cap_tunnel_test tests/l2cap_tunnel_test.c)
    target_include_directories(l2cap_tunnel_test PRIVATE src)
    target_link_libraries(l2cap_tunnel_test ${GLIB_LIBRARIES})
    add_test(NAME l2cap_tunnel COMMAND l2cap_tunnel_test)

    set_tests_properties(end_marker l2cap_tunnel PROPERTIES TIMEOUT 60)
    set(BLE_SSH_TESTS end_marker_test l2cap_tunnel_test)
endif()

# Strict warnings for our own code only; bluez_inc keeps its upstream flags.
foreach(target ble_ssh_server ble_ssh_client l2cap_echo ${BLE_SSH_TESTS})
    target_compile_options(${target} PRIVATE -Wall -Wextra -Wno-unused-parameter)
endforeach()

# ExecStart must point at the installed binary, so generate the unit from the install paths.
configure_file(systemd/ble-ssh-server.service.in ${CMAKE_CURRENT_BINARY_DIR}/ble-ssh-server.service @ONLY)

install(TARGETS ble_ssh_server ble_ssh_client RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(FILES ${CMAKE_CURRENT_BINARY_DIR}/ble-ssh-server.service DESTINATION ${BLE_SSH_SYSTEMD_UNITDIR})
install(FILES systemd/ble-ssh.sysusers DESTINATION ${BLE_SSH_SYSUSERSDIR} RENAME ble-ssh.conf)
