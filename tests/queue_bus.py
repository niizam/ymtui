"""Offline integration test. Run from the project root with make check-dbus."""
import json
import os
import pty
import socket
import subprocess
import tempfile
import time
import threading
from pathlib import Path

DEST = "org.mpris.MediaPlayer2.ymtui"
PATH = "/org/mpris/MediaPlayer2"
QUEUE = "org.ymtui.Queue"
BUS = ["busctl", "--user", "call", DEST, PATH, QUEUE]


def call(*args):
    return subprocess.check_output([*BUS, *args], text=True, timeout=5)


def send(method, *args):
    return subprocess.check_output(
        ["dbus-send", "--session", "--print-reply", "--dest=" + DEST,
         PATH, QUEUE + "." + method, *args], text=True, timeout=5)


def rejected(error, *args):
    result = subprocess.run([*BUS, *args], capture_output=True, text=True, timeout=5)
    assert result.returncode and error in result.stderr, result


def drain(master):
    try:
        while os.read(master, 65536):
            pass
    except OSError:
        pass  # Last slave closed.


def check(proxy):
    for _ in range(50):
        try:
            subprocess.check_output(["busctl", "--user", "introspect", DEST, PATH, QUEUE],
                                    stderr=subprocess.DEVNULL, timeout=3)
            break
        except subprocess.CalledProcessError:
            time.sleep(0.05)
    rows = call("ListQueue")
    assert rows.startswith("a(usssssb) 250 ") and '"00000000249"' in rows
    rejected("Full", "Add", "s", "aaaaaaaaaaa")
    call("Clear")
    assert call("ListQueue").strip() == "a(usssssb) 0"
    call("Add", "s", "aaaaaaaaaaa")
    send("Add", "string:bbbbbbbbbbb")
    send("PlayNext", "string:ccccccccccc")
    rows = call("ListQueue")
    assert rows.index("ccccccccccc") < rows.index("aaaaaaaaaaa") < rows.index("bbbbbbbbbbb")
    call("Move", "uu", "2", "0")
    send("Remove", "uint32:1")
    rows = send("ListQueue")
    assert rows.index("bbbbbbbbbbb") < rows.index("aaaaaaaaaaa") and "ccccccccccc" not in rows
    rejected("InvalidArgs", "Add", "s", "bad")
    rejected("OutOfRange", "PlayAt", "u", "2")
    rejected("OutOfRange", "Move", "uu", "0", "2")
    rejected("InvalidArgs", "Search", "s", "   ")

    # Hold the search connection open to exercise deferred replies and make
    # sure the receiver still accepts calls while waiting for the server.
    with subprocess.Popen([*BUS, "Search", "s", "test"], stderr=subprocess.PIPE) as search:
        connection, _ = proxy.accept()
        with connection:
            rejected("Busy", "Search", "s", "more")
            assert "aaaaaaaaaaa" in call("ListQueue")
        _, error = search.communicate(timeout=5)
        assert search.returncode and b"SearchFailed" in error


with tempfile.TemporaryDirectory() as home, socket.socket() as proxy:
    proxy.bind(("127.0.0.1", 0))
    proxy.listen()
    proxy.settimeout(5)
    url = "http://127.0.0.1:" + str(proxy.getsockname()[1])
    env = dict(os.environ, HOME=home, YMTUI_LIBRARY=home, https_proxy=url,
               HTTPS_PROXY=url, no_proxy="", NO_PROXY="")
    folder = Path(home) / ".cache" / "ytm"
    folder.mkdir(parents=True)
    with (folder / "queue").open("w") as queue:
        for i in range(250):
            row = dict(kind="+" if i < 50 else "*", id=f"{i:011}", title="a" * 511,
                       artists="b" * 511, album="c" * 511, duration="3:05")
            print(json.dumps(row), file=queue)
    master, slave = pty.openpty()
    reader = threading.Thread(target=drain, args=(master,), daemon=True)
    reader.start()
    try:
        with subprocess.Popen(["./ymtui", "--local"], env=env, stdin=slave,
                              stdout=slave, stderr=slave) as app:
            try:
                check(proxy)
            finally:
                app.terminate()
                try:
                    app.wait(3)
                except subprocess.TimeoutExpired:
                    app.kill()
                    raise
    finally:
        os.close(slave)
        reader.join(timeout=1)
        os.close(master)
    assert [json.loads(row)["id"] for row in (folder / "queue").read_text().splitlines()] == [
        "bbbbbbbbbbb", "aaaaaaaaaaa"]
    print("D-Bus queue tests passed")
