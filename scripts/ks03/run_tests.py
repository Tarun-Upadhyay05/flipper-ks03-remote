"""Run the native KS03 host tests. Requires GCC and the pinned STM32WB submodule."""
import os
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
TESTS = ROOT / "scripts/ks03/tests"
APP = ROOT / "applications/main/ks03_remote"
GLUE = ROOT / "targets/f7/ble_glue"
PROTOCOL = APP / "protocol/ks03_protocol.c"
DECODER = GLUE / "ble_central_decode.c"
SOURCES = {
    "protocol": [PROTOCOL],
    "remote_ui": [PROTOCOL, APP / "app/remote_ui.c"],
    "central_decode": [DECODER],
    "radio": [PROTOCOL, DECODER, APP / "radio/ks03_radio.c"],
}


def main():
    flags = [os.environ.get("CC", "gcc"), "-std=c11", "-Wall", "-Wextra", "-Wpedantic", "-Werror"]
    for path in [TESTS / "mock", APP / "protocol", APP / "app", APP / "radio",
                 GLUE, ROOT / "lib/stm32wb_copro/wpan"]:
        flags.extend(["-I", str(path)])
    with tempfile.TemporaryDirectory(prefix="ks03-") as tmp:
        for name, sources in SOURCES.items():
            binary = Path(tmp, name + (".exe" if os.name == "nt" else ""))
            subprocess.run([*flags, *sources, TESTS / f"test_{name}.c", "-o", binary], check=True)
            subprocess.run([binary], check=True)
        for source in sorted({p for group in SOURCES.values() for p in group}):
            subprocess.run([*flags, "-fanalyzer", "-c", source, "-o", Path(tmp, source.stem + ".o")],
                           check=True)
        print("PASS GCC static analysis of protocol, UI model, event decoder and radio adapter")


if __name__ == "__main__":
    main()
