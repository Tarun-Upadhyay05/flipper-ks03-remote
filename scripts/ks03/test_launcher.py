"""Compile the production loader lookup against FBT's generated KS03 main menu."""
import os
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
loader = (root / "applications/services/loader/loader.c").read_text()
lookup = loader[loader.index("static FlipperInternalApplication const* loader_find_application_by_name_in_list("):
                loader.index("static void loader_start_app_thread(")]
generated = (root / "build/f7-firmware-C/applications/applications.c").read_text()
start = generated.index("const FlipperInternalApplication FLIPPER_APPS[]")
menu = generated[start:generated.index(";", generated.index("const size_t FLIPPER_APPS_COUNT", start)) + 1]
program = """
#include <stdint.h>
#include <string.h>
#define COUNT_OF(a) (sizeof(a)/sizeof((a)[0]))
#define FlipperInternalApplicationFlagDefault 0
typedef struct {
    int32_t (*app)(void*);
    const char *name, *appid;
    int stack_size;
    void *icon;
    int flags;
} FlipperInternalApplication;
static int32_t ks03_remote_app(void *p) { (void)p; return 0; }
#define GROUP(g) static const FlipperInternalApplication g[] = {{.name=#g, .appid=#g}}; \\
    enum { g##_COUNT = 1 }
GROUP(FLIPPER_SETTINGS_APPS);
GROUP(FLIPPER_SYSTEM_APPS);
GROUP(FLIPPER_DEBUG_APPS);
""" + menu + lookup + """
int main(void) {
    const FlipperInternalApplication *app = loader_find_application_by_name("KS03 Remote");
    if(!app || app->app != ks03_remote_app) return 1;
    if(loader_find_application_by_name("ks03_remote") != app) return 2;
    if(loader_find_application_by_name("FLIPPER_SETTINGS_APPS") != FLIPPER_SETTINGS_APPS) return 3;
    return loader_find_application_by_name("missing") != NULL;
}
"""
with tempfile.TemporaryDirectory() as tmp:
    source = Path(tmp, "lookup.c")
    source.write_text(program)
    binary = Path(tmp, "lookup.exe")
    subprocess.run([os.environ.get("CC", "gcc"), "-std=c11", "-Wall", "-Werror",
                    source, "-o", binary], check=True)
    result = subprocess.run([binary])
    if result.returncode:
        raise SystemExit(f"Loader lookup failed, case {result.returncode}")
    print("PASS generated KS03 Remote name and ID resolve to ks03_remote_app")
