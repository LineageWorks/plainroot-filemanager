"""Exercise installed-style activation on a private bus with a recording window launcher."""
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import time

def exercise(root):
    events = root / "events"
    def call(name, path, method, *arguments, success=True):
        result = subprocess.run(["gdbus", "call", "--session", "--dest", name, "--object-path", path,
                                 "--method", method, *arguments], capture_output=True, text=True)
        assert (result.returncode == 0) == success, result.stderr

    def check(count, expected):
        for _ in range(150):
            lines = events.read_text().splitlines() if events.exists() else []
            if len(lines) >= count:
                assert json.loads(lines[count - 1]) == expected, lines
                return
            time.sleep(0.02)
        raise AssertionError("Window launch timed out")

    fm = "org.freedesktop.FileManager1"
    app = "org.plainroot.FileManager"
    def manager(method, *args, **kwargs):
        call(fm, "/org/freedesktop/FileManager1", fm + "." + method, *args, **kwargs)
    manager("ShowItems", "['file:///tmp/a%20b','file:///tmp/.hidden']", "one-shot")
    check(1, [["--reveal", "/tmp", "a b", ".hidden"], "one-shot"])
    manager("ShowItemProperties", "['file:///tmp/.hidden']", "")
    check(2, [["--properties", "/tmp/.hidden"], None])
    manager("ShowFolders", "['file:///tmp']", "")
    check(3, [["/tmp"], None])
    call(app, "/org/plainroot/FileManager", "org.freedesktop.Application.Open",
         "['file:///var']", "{'activation-token': <'focus'>}")
    check(4, [["/var"], "focus"])
    call(app, "/org/plainroot/FileManager", "org.freedesktop.Application.Activate", "{}")
    check(5, [[], None])
    manager("ShowItems", "['file:///valid','file://other-host/bad']", "", success=False)
    assert len(events.read_text().splitlines()) == 5

if sys.argv[1] == "--inside":
    exercise(Path(sys.argv[2]))
else:
    with tempfile.TemporaryDirectory() as name:
        root = Path(name)
        broker = root / "plainroot-filemanager-service"
        shutil.copy(sys.argv[1], broker)
        dummy = root / "plainroot-filemanager"
        dummy.write_text("#!/usr/bin/env python3\nimport json,os,sys\n"
                         "with open(os.environ['RECORD'], 'a') as f:\n"
                         " print(json.dumps([sys.argv[1:], os.environ.get('XDG_ACTIVATION_TOKEN')]), file=f)\n")
        dummy.chmod(0o700)
        services = root / "dbus-1/services"
        services.mkdir(parents=True)
        for bus_name in ["org.freedesktop.FileManager1", "org.plainroot.FileManager"]:
            (services / (bus_name + ".service")).write_text(
                f"[D-BUS Service]\nName={bus_name}\nExec={broker}\n")
        env = {**os.environ, "XDG_DATA_DIRS": name, "XDG_DATA_HOME": name, "RECORD": str(root / "events")}
        subprocess.run(["dbus-run-session", "--", sys.executable, __file__, "--inside", name],
                       env=env, check=True)
