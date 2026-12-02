SUMMARY = "SSH over Bluetooth LE"
DESCRIPTION = "A GATT tunnel from a BLE central to the local sshd. Installs \
ble_ssh_server and, with systemd, the ble-ssh-server service (enabled) and its \
system user. The tunnel only carries bytes: an SSH server (OpenSSH or Dropbear) \
must be in the image separately."
HOMEPAGE = "https://github.com/twomas/ble-ssh"
SECTION = "net"

# ble-ssh builds its own copy of bluez_inc (a git submodule) into its binaries.
LICENSE = "MIT"
LIC_FILES_CHKSUM = "file://LICENSE;md5=5e887cb783e3b4a5e1dfd513fa025ed4 \
                    file://external/bluez_inc/LICENSE;md5=74545e9833d442b34765266a08b78728"

# A release, never a branch tip: SRCREV is the commit of the tag v${PV}, and CI
# checks that it is.
SRC_URI = "gitsm://github.com/twomas/ble-ssh.git;protocol=https;nobranch=1"
SRCREV = "87d5ec2db8429c0472d2cecae530ef358843952e"

inherit cmake pkgconfig systemd useradd

DEPENDS = "glib-2.0"
# The GATT service lives inside bluetoothd.
RDEPENDS:${PN} = "bluez5"

# Written to /etc/default/ble-ssh. On a device with its own GATT server and power
# management, typically "--require-bonding --no-power-on --no-advertise". See
# ble_ssh_server --help, and README.md "Yocto".
BLE_SSH_OPTS ??= ""

EXTRA_OECMAKE = " \
    -DBLE_SSH_SYSCONFDIR=${sysconfdir} \
    -DBLE_SSH_SYSTEMD_UNITDIR=${systemd_system_unitdir} \
    -DBLE_SSH_SYSUSERSDIR=${nonarch_libdir}/sysusers.d \
    -DBUILD_TESTING=OFF \
"

do_install:append() {
    install -d ${D}${sysconfdir}/default
    sed 's|^BLE_SSH_OPTS=.*|BLE_SSH_OPTS="${BLE_SSH_OPTS}"|' \
        ${S}/systemd/ble-ssh.default > ${D}${sysconfdir}/default/ble-ssh
    chmod 0644 ${D}${sysconfdir}/default/ble-ssh

    if ! ${@bb.utils.contains('DISTRO_FEATURES', 'systemd', 'true', 'false', d)}; then
        rm -rf ${D}${systemd_system_unitdir} ${D}${nonarch_libdir}/sysusers.d
    fi
}

# Created at build time, so it does not depend on sysusers ordering at first boot;
# the sysusers.d file that is also installed is then a no-op.
USERADD_PACKAGES = "${PN}"
USERADD_PARAM:${PN} = "--system --user-group --no-create-home --home-dir / \
                       --shell /bin/false --comment 'SSH over Bluetooth LE' ble-ssh"

# The unit's [Install] has WantedBy=multi-user.target and bluetooth.service;
# enabling it creates both links.
SYSTEMD_SERVICE:${PN} = "ble-ssh-server.service"

PACKAGES =+ "${PN}-client"
SUMMARY:${PN}-client = "ble_ssh_client, the ssh ProxyCommand for ble-ssh"
FILES:${PN}-client = "${bindir}/ble_ssh_client"
FILES:${PN} += "${nonarch_libdir}/sysusers.d"
CONFFILES:${PN} = "${sysconfdir}/default/ble-ssh"
