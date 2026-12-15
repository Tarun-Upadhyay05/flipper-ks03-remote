# KS03 Remote for Flipper Zero

[![Host tests](https://github.com/Tarun-Upadhyay05/flipper-ks03-remote/actions/workflows/host.yml/badge.svg)](https://github.com/Tarun-Upadhyay05/flipper-ks03-remote/actions/workflows/host.yml)

I built a handheld remote for a KS03 RGB light controller using the Flipper Zero's internal Bluetooth radio. Once installed, it can scan, connect, set colors and brightness, and switch the lights on or off without a phone, computer, or external radio.

![Three illustrated Flipper screens showing device discovery, brightness adjustment and custom RGB editing](docs/interface.svg)

*Interface illustrations based on the app's display model. The device name is fictional.*

## The engineering challenge

The stock firmware I started with used the peripheral role. My lights also acted as a peripheral, so the Flipper needed to become a Bluetooth Low Energy **central** and discover a remote GATT service. The lights added a second constraint. They would drop the connection after roughly three seconds unless the client completed a proprietary startup sequence.

I used Bluetooth traces and a Windows BLE client to establish the message sequence, then implemented it in C as a timed state machine. The Flipper temporarily takes control of the radio, discovers the controller's handles on each connection, and waits for a specific notification before sending the final initialization packet.

| Design decision | Where to look |
| --- | --- |
| Give the remote exclusive use of the radio and restore the normal profile on exit | [Firmware integration](integration.patch) · [Central session](targets/f7/ble_glue/ble_central.c) |
| Decode bounded HCI event payloads and check which characteristic owns the notification descriptor | [Event decoder](targets/f7/ble_glue/ble_central_decode.c) · [GATT adapter](applications/main/ks03_remote/radio/ks03_radio.c) |
| Keep timing, retries, and packet validation independent of hardware | [Protocol state machine](applications/main/ks03_remote/protocol/ks03_protocol.c) |
| Keep the UI responsive while scanning and reconnecting | [Viewport](applications/main/ks03_remote/app/ks03_remote.c) · [UI model](applications/main/ks03_remote/app/remote_ui.c) |

**A bug I caught on hardware** — The first build displayed the app in the main menu but returned “App Not Found” on launch. The loader searched several internal app tables and skipped the one the menu used. I fixed the lookup and added a [regression test](scripts/ks03/test_launcher.py) that compiles the real lookup against the generated application table. The corrected build ran on my Flipper.

## Try the tests without hardware

From a Git clone of this repository, run the following with Python 3, Git and GCC with `-fanalyzer` support. The preparation script checks the exact upstream commit before modifying the new checkout.

```sh
git clone --branch 1.5.1 --depth 1 https://github.com/flipperdevices/flipperzero-firmware.git upstream
python3 prepare.py upstream
git -C upstream submodule update --init --depth 1 lib/stm32wb_copro
python3 upstream/scripts/ks03/run_tests.py
```

The tests replay synthetic HCI events, exercise 100 simulated connection cycles and verify the 199/200 ms timing boundary. They also cover malformed packets, missing descriptors, stale callbacks, disconnects during writes and cancellation races. [Read the integration test](scripts/ks03/tests/test_radio.c).

## Hardware and scope

The original hardware build used a Flipper Zero with **STM32WB55**, firmware **1.5.1** and **ST BLE Full 1.20.0**. This public version removes the fixed Bluetooth address and checks the format of the identification response. Its test fixtures use synthetic identifiers. The public variant has been tested on the host and still needs a separate hardware run.

This project is a source overlay for the official firmware. It ships without firmware binaries, Bluetooth captures or device backups. [Build notes, protocol timing and limitations](docs/engineering.md).

## License and attribution

[GPL-3.0](LICENSE). The integration patch modifies [Flipper Devices' firmware](https://github.com/flipperdevices/flipperzero-firmware/tree/1.5.1). Third-party dependencies remain under their respective licenses. This is an independent project.
