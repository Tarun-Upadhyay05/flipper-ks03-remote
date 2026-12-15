"""Apply the KS03 overlay to a separate, clean Flipper firmware 1.5.1 checkout."""
from pathlib import Path
import argparse
import shutil
import subprocess

BASE = "9e810dc399e027e48ce07751df72168abbb19065"
ROOT = Path(__file__).resolve().parent


def prepare(target):
    def git(*args):
        return subprocess.check_output(["git", "-C", str(target), *args]).decode().strip()

    if Path(git("rev-parse", "--show-toplevel")).resolve() != target:
        raise SystemExit("Specify the root of a separate firmware checkout.")
    if git("rev-parse", "HEAD") != BASE or git("status", "--porcelain"):
        raise SystemExit("Expected a clean Flipper Zero firmware 1.5.1 checkout.")
    paths = git_files()
    for path in paths:
        if (target / path).exists():
            raise SystemExit(f"Refusing to overwrite {path}")
    patch = str(ROOT / "integration.patch")
    git("apply", "--check", patch)
    git("apply", patch)
    for path in paths:
        (target / path).parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(ROOT / path, target / path)
    print(f"Applied the integration patch and {len(paths)} files. No device accessed.")


def git_files():
    paths = subprocess.check_output([
        "git", "-C", str(ROOT), "ls-files", "-z", "--",
        "applications/main/ks03_remote", "targets/f7/ble_glue", "scripts/ks03"
    ]).decode().split("\0")
    files = [Path(p) for p in paths if p]
    if not files:
        raise SystemExit("Run from a Git clone of the KS03 project.")
    return files


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("firmware", type=Path)
    prepare(parser.parse_args().firmware.resolve())
