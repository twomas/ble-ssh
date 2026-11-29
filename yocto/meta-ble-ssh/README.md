# meta-ble-ssh

Yocto/OpenEmbedded layer for [ble-ssh](https://github.com/twomas/ble-ssh), SSH over
Bluetooth LE.

- Depends on: openembedded-core (`bluez5`, `glib-2.0`)
- Compatible with: wrynose
- Recipe: `ble-ssh` (the server and its systemd service) and `ble-ssh-client`

How to use it, and what the image still needs (an SSH server, BlueZ's
`ReverseServiceDiscovery = false`): see the "Yocto" section of the
[main README](../../README.md#yocto).

Patches and issues: https://github.com/twomas/ble-ssh
