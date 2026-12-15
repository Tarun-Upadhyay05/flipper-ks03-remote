# From a Bluetooth trace to a working remote

## Radio ownership

The pinned [Flipper firmware](https://github.com/flipperdevices/flipperzero-firmware/tree/9e810dc399e027e48ce07751df72168abbb19065) exposes SDK API 88.2. Its public app API lacks the central and GATT client operations this device needs. I chose a built-in app so the Bluetooth service can handle ownership and profile changes without exporting raw HCI commands to external apps.

The [ST wireless stack documentation](https://github.com/flipperdevices/stm32wb_copro/blob/133182d5583e998bb263cd947105be4df9c29cb3/firmware/Release_Notes.html) distinguishes the peripheral-only Light image from Full. While the remote owns the radio, the usual phone connection is suspended. The service rejects conflicting profile or beacon use and restores the serial profile when the app exits.

The BLE event worker copies frames into a 12-entry queue. Four slots are reserved for non-advertising traffic so a burst of scan reports cannot fill every slot. The app thread owns protocol state. The GUI reads a short-lived snapshot under a mutex. Connection generations and request numbers prevent stale completions from advancing the current handshake.

## Why a timer alone was unreliable

The first response arrived roughly 118–150 ms after the initial write in the observed traces. Starting the second delay from the notification gives the controller its full settling interval even if the first response arrives late.

```mermaid
sequenceDiagram
    participant F as Flipper Zero
    participant L as KS03 lights
    F->>L: Connect and discover service AFD0
    F->>L: Enable notifications on AFD2 via its own CCCD
    F->>L: Read AFD3 and check identifier format
    F->>L: Write 5F 01 00 F5 to AFD1
    L-->>F: Valid 12-byte AFD2 status within 750 ms
    Note over F: Wait 200 ms from the first valid status
    F->>L: Send second initialization write
    Note over F: Ready for lighting commands
```

Discovery and initialization share a 2.8-second budget. Retries back off for 1, 2 and 4 seconds. Disconnect clears pending writes and discovered handles. The app merges rapid color changes, spacing accepted lighting packets at least 100 ms apart.

The command characteristic uses Write Without Response. A successful local send cannot confirm a physical lighting change. RGB values in status bytes 4–6 are an inference. Power and brightness are kept separate from reported state. The second initialization packet is replayed as observed because its fields have not been fully decoded.

## Reproducing the build

Start with the [host test steps](../README.md#try-the-tests-without-hardware). From the prepared checkout, initialize the remaining pinned dependencies and build with the upstream Flipper Build Tool. FBT downloads its toolchain on first use. The example uses a POSIX shell. On Windows, use PowerShell, `python` and `.\fbt.cmd` with the same arguments on one line.

```sh
cd upstream
git submodule update --init --recursive
./fbt updater_package COMPACT=1 DEBUG=0 FIRMWARE_ORIGIN=KS03 DIST_SUFFIX=ks03 \
  COPRO_OB_DATA=scripts/ob_custradio.data COPRO_STACK_BIN=stm32wb5x_BLE_Stack_full_fw.bin \
  COPRO_STACK_TYPE=ble_full FIRMWARE_APP_SET=ks03 UPDATE_VERSION_STRING=KS03-source
python3 scripts/ks03/test_launcher.py
python3 scripts/ks03/verify_bundle.py dist/f7-C/f7-update-ks03
```

The commands build and inspect an update locally. Installing such a package on a stock device can replace the radio firmware, so keep backups and review the [official recovery procedure](https://docs.flipper.net/zero/basics/firmware-update/firmware-recovery) first.

**Flash layout check.** The original corrected build used 784,308 CPU1 bytes starting at `0x08000000`. The Full radio image starts at `0x080CE000`, leaving 59,468 bytes between the images. Builds can vary. The [bundle verifier](../scripts/ks03/verify_bundle.py) checks the actual DFU bounds, CRCs, pinned radio image and archive contents for each build.

## Validation boundaries

The hardware run established that the corrected app launched and worked on the original setup. The public overlay filters candidates by name or service and checks a 20-byte identification response against an observed character pattern and zero padding. This is a compatibility check, not authentication. Select only a controller you own or have permission to operate.

The public host suite exercises synthetic identifiers and malformed variants. The host cannot establish on-air timing, sustained connection reliability, physical color accuracy or restoration of prior Bluetooth pairing. A hardware review should include a minute of idle time, a controller power cycle during a write, and an ordinary phone reconnect after app exit.
