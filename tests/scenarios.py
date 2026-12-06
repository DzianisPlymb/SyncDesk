"""Run against the actual OpenSSH SFTP subsystem or a localhost SSH server."""

import ctypes as C
import getpass
import hashlib
import os
from pathlib import Path
import socket
import stat
import sys
import tempfile

lib = C.CDLL(sys.argv[1])
P, S, I = C.c_void_p, C.c_char_p, C.c_int
Callback = C.CFUNCTYPE(None, I, S, S, C.c_uint64, C.c_uint64)
for name, args, ret in [
    ("new", [S] * 6, P),
    ("free", [P], None),
    ("cancel", [P], None),
    ("list_folders", [P], I),
    ("folder", [P, I], S),
    ("probe", [P], I),
    ("compare_directions", [P, I], I),
    ("compare", [P], I),
    ("execute", [P, Callback], I),
    ("count", [P], I),
    ("path", [P, I], S),
    ("action", [P, I], S),
    ("result", [P, I], S),
    ("message", [P], S),
]:
    f = getattr(lib, "sd_" + name)
    f.argtypes, f.restype = args, ret


def socket_fds():
    result = set()
    for path in Path("/dev/fd").iterdir():
        fd = int(path.name)
        try:
            if stat.S_ISSOCK(os.fstat(fd).st_mode):
                result.add(fd)
        except OSError:
            pass
    return result


def md5(p):
    return hashlib.md5(p.read_bytes()).hexdigest()


def snapshot(root):
    return {
        p.relative_to(root): "dir" if p.is_dir() else md5(p) for p in root.rglob("*")
    }


def run(base):
    source, target = base / "source", base / "target"
    source.mkdir()
    target.mkdir()
    nested = source / "данные с пробелами"
    nested.mkdir()
    (nested / "пустой").touch()
    (source / "каталог").mkdir()
    file = source / "report"
    file.write_bytes(b"abc")
    (source / "a.tmp").touch()
    (source / ".DS_Store").touch()
    (source / "link").symlink_to(file)
    (source / "clash").mkdir()
    (source / "clash" / "child").touch()
    (target / "clash").write_text("keep")
    (target / "archive").write_text("remote only")
    original = snapshot(target)
    ctx = None

    def compare(directions=1):
        nonlocal ctx
        if ctx:
            lib.sd_free(ctx)
        remote = (
            "/" + str(target.relative_to(os.environ["SYNCDESK_TEST_ROOT"]))
            if os.getenv("SYNCDESK_TEST_ROOT")
            else str(target)
        )
        args = [
            str(source),
            remote,
            "localhost",
            getpass.getuser(),
            os.getenv("SYNCDESK_PORT", "22"),
            ".DS_Store;*.tmp",
        ]
        ctx = lib.sd_new(*(s.encode() for s in args))
        assert lib.sd_probe(ctx) == 0, msg()
        count = lib.sd_list_folders(ctx)
        assert count >= 0, msg()
        listed = [lib.sd_folder(ctx, i).decode() for i in range(count)]
        assert listed == sorted(
            p.name for p in target.iterdir() if p.is_dir() and not p.is_symlink()
        )
        assert lib.sd_compare_directions(ctx, directions) == 0, msg()
        return {
            lib.sd_path(ctx, i).decode(): lib.sd_action(ctx, i).decode()
            for i in range(lib.sd_count(ctx))
        }

    def msg():
        return lib.sd_message(ctx).decode()

    def execute(callback=lambda *args: None, success=True):
        rc = lib.sd_execute(ctx, Callback(callback))
        assert (rc == 0) == success, msg()
        print(msg())

    try:
        rows = compare()
        assert "Новых файлов: 2 · К обновлению: 0" in msg()
        assert original == snapshot(target)
        assert (
            rows["clash"] == "Конфликт типов" and rows["clash/child"] == "Конфликт выше"
        )
        assert rows["archive"] == "Только на ПК" and rows["link"] == "Ссылка / спецфайл"
        assert not {"a.tmp", ".DS_Store"}.intersection(rows)
        execute()
        assert "Передано файлов: 2" in msg()
        assert (target / "каталог").is_dir() and (
            target / nested.name / "пустой"
        ).stat().st_size == 0
        assert not (target / "link").is_symlink() and not (target / "a.tmp").exists()
        assert (target / "archive").read_text() == "remote only" and (
            target / "clash"
        ).read_text() == "keep"
        compare()
        assert "Новых файлов: 0 · К обновлению: 0" in msg()
        execute()
        assert "Передано файлов: 0" in msg()
        stamp = int(file.stat().st_mtime) + 10
        file.write_bytes(b"xyz")
        os.utime(file, (stamp, stamp))
        assert list(compare().values()).count("Обновить") == 1
        execute()
        assert "Передано файлов: 1" in msg() and md5(target / "report") == md5(file)
        # A completed earlier row stays visible when the following row fails.
        (source / "00-first").write_bytes(b"committed")
        file.write_bytes(b"next")
        os.utime(file, (stamp + 10, stamp + 10))
        compare()
        file.write_bytes(b"changed after preview")
        execute(success=False)
        states = {
            lib.sd_path(ctx, i).decode(): lib.sd_result(ctx, i).decode()
            for i in range(lib.sd_count(ctx))
        }
        assert states["00-first"] == "Передан" and states["report"] == "Ошибка"
        assert (
            "Передано файлов: 1" in msg()
            and (target / "00-first").read_bytes() == b"committed"
        )
        assert (
            "Источник изменился" in msg() and (target / "report").read_bytes() == b"xyz"
        )
        os.utime(file, (stamp + 20, stamp + 20))
        compare()
        (target / "report").write_bytes(b"new remote")
        execute(success=False)
        assert "Назначение изменилось" in msg()
        previous = md5(target / "report")
        file.write_bytes(b"x" * (8 * 1024 * 1024))
        os.utime(file, (stamp + 30, stamp + 30))
        for mode in ("cancel", "disconnect"):
            fired = False

            def interrupt(i, path, state, done, total):
                nonlocal fired
                if not fired and state.decode() == "Передача" and done >= 65536:
                    fired = True
                    if mode == "cancel":
                        lib.sd_cancel(ctx)
                    else:
                        # Close the newly opened application channel mid-transfer.
                        channels = socket_fds() - before
                        if len(channels) == 1:
                            with socket.socket(fileno=os.dup(channels.pop())) as sock:
                                sock.shutdown(socket.SHUT_RDWR)

            compare()
            before = socket_fds()
            execute(interrupt, False)
            assert fired and md5(target / "report") == previous
            print(mode, "MD5 до и после:", previous, md5(target / "report"))
            if mode == "cancel":
                assert not list(target.glob(".syncdesk-*.part"))
        # A size mismatch is sufficient for binary files, even without read permission.
        binary = source / "sizes.bin"
        peer = target / binary.name
        binary.write_bytes(b"abc")
        peer.write_bytes(b"x")
        os.utime(binary, (stamp + 60, stamp + 60))
        os.utime(peer, (stamp, stamp))
        binary.chmod(0)
        try:
            assert compare()["sizes.bin"] == "Обновить"
        finally:
            binary.chmod(0o600)
        peer.write_bytes(b"xyz")
        os.utime(peer, (stamp, stamp))
        assert compare()["sizes.bin"] == "Обновить"
        execute()
        assert peer.read_bytes() == b"abc"
        # Exercise direction and timestamp decisions independently of transfer speed.
        note = target / "notes" / "note.txt"
        note.parent.mkdir()
        note.write_text("server")
        (source / "local.txt").write_text("Mac")
        rows = compare(2)
        assert (
            rows["local.txt"] == "Только на Mac"
            and rows["notes/note.txt"] == "Скачать на Mac"
        )
        execute()
        copy = source / "notes" / "note.txt"
        assert copy.read_text() == "server" and not (target / "local.txt").exists()
        copy.write_text("Mac edit")
        os.utime(copy, (stamp + 60, stamp + 60))
        note.write_text("server edit")
        os.utime(note, (stamp + 60, stamp + 60))
        assert compare(3)["notes/note.txt"] == "Конфликт времени"
        execute()
        assert copy.read_text() == "Mac edit" and note.read_text() == "server edit"
        assert (target / "local.txt").read_text() == "Mac"
        os.utime(note, (stamp + 80, stamp + 80))
        assert compare(1)["notes/note.txt"] == "Приёмник новее"
        assert compare(3)["notes/note.txt"] == "Скачать на Mac"
        assert "Новых файлов: 0 · К обновлению: 1" in msg()
        os.utime(copy, (stamp + 90, stamp + 90))
        execute(success=False)
        assert copy.read_text() == "Mac edit"
        assert compare(3)["notes/note.txt"] == "Обновить"
        execute()
        assert note.read_text() == "Mac edit"
        assert int(note.stat().st_mtime) == int(copy.stat().st_mtime)
        print(
            "PASS: предпросмотр, фильтры, конфликты, ссылки, 2/0/1, устаревший план, отмена и обрыв"
        )
    finally:
        if ctx:
            lib.sd_free(ctx)


with tempfile.TemporaryDirectory(
    prefix="syncdesk-check-", dir=os.getenv("SYNCDESK_TEST_ROOT")
) as folder:
    run(Path(folder).resolve())
