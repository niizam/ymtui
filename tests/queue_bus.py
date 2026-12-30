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


def check_library(home, proxy):
    # A minimal WebM track and one silent Opus packet, for offline copy tests.
    audio = (bytes.fromhex("ae a1 d7 81 01 86 86") + b"A_OPUS" +
             bytes.fromhex("63 a2 93") + b"OpusHead" +
             bytes.fromhex("01 02 00 00 80 bb 00 00 00 00 00 a3 87 81 00 00 80 f8 ff fe"))
    source = home / "Artist - Local title [ddddddddddd].webm"
    source.write_bytes(audio)
    assert "Local title" in call("ListLocal")
    rejected("OutOfRange", "PlayLocal", "u", "1")
    rejected("OutOfRange", "PlaySaved", "u", "0")
    rejected("InvalidArgs", "Save", "s", "short")
    send("Save", "string:ddddddddddd")
    call("Save", "s", "ddddddddddd")
    assert "Local title" in send("ListSaved")
    assert call("ListSaved").count("ddddddddddd") == 1
    saved = home / ".cache" / "ytm" / "saved"
    assert json.loads(saved.read_text())["artists"] == "Artist"
    call("Unsave", "s", "ddddddddddd")
    send("Unsave", "string:ddddddddddd")
    assert not saved.read_text() and call("ListSaved").strip() == "a(usssssb) 0"

    dest = home / "new dir"
    path = dest / "test copy.webm"
    assert str(path) in call("Download", "sss", "ddddddddddd", str(dest), "test copy")
    assert path.read_bytes() == audio
    rejected("DownloadFailed", "Download", "sss", "ddddddddddd", str(dest), path.name)
    rejected("InvalidArgs", "Download", "sss", "ddddddddddd", str(dest), "../x")
    cache = saved.parent / "cache"
    cache.mkdir(exist_ok=True)
    source.rename(cache / "ddddddddddd.webm")
    send("Download", "string:ddddddddddd", "string:" + str(dest), "string:cached.webm")
    assert (dest / "cached.webm").read_bytes() == audio
    (cache / "ddddddddddd.webm").write_bytes(b"incomplete")
    rejected("DownloadFailed", "Download", "sss", "ddddddddddd", str(dest), "broken")
    assert not (dest / "broken.webm").exists()

    for method in ("Autoplay", "Recommendations", "Lyrics", "RomanizedLyrics"):
        rejected("InvalidArgs", method, "s", "bad")
        rejected("InvalidArgs", method, "u", "0")
        with subprocess.Popen([*BUS, method, "s", "ddddddddddd"],
                              stderr=subprocess.PIPE) as pending:
            conn, _ = proxy.accept()
            with conn:
                rejected("Busy", method, "s", "ddddddddddd")
                assert "bbbbbbbbbbb" in call("ListQueue")
            _, error = pending.communicate(timeout=5)
            assert pending.returncode and b"LookupFailed" in error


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
                check_library(Path(home), proxy)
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
