"""An isolated localhost SSH/SFTP peer. Uses AsyncSSH only for the test server."""

import argparse
import asyncio
import getpass
import os
import shlex
from pathlib import Path
import sys
import tempfile

import asyncssh


def prepare_demo(folder):
    folder.mkdir(exist_ok=True)
    source = folder / "source"
    target = folder / "target"
    if not source.exists():
        source.mkdir()
        (source / "вложенная папка").mkdir()
        (source / "пустая папка").mkdir()
        (source / "пустой файл").touch()
        (source / "черновик.tmp").touch()
        (source / "вложенная папка/пример.txt").write_text("Первая версия")
    if not target.exists():
        target.mkdir()
        (target / "только на ПК.txt").write_text("Хранить")


async def run(mode):
    project = Path(__file__).resolve().parents[1]
    with tempfile.TemporaryDirectory(prefix="syncdesk-ssh-") as temp:
        base = Path(temp).resolve()
        share = base / "share"
        if mode == "demo":
            share = project / "Demo"
            prepare_demo(share)
        else:
            share.mkdir()
        host_key = asyncssh.generate_private_key("ssh-ed25519")
        client_key = asyncssh.generate_private_key("ssh-ed25519")
        public_key = client_key.convert_to_public()
        identity = base / "client"
        identity.write_bytes(client_key.export_private_key())
        identity.chmod(0o600)

        class Server(asyncssh.SSHServer):
            def begin_auth(self, username):
                return True

            def public_key_auth_supported(self):
                return True

            def validate_public_key(self, username, key):
                return username == getpass.getuser() and key == public_key

        async with await asyncssh.create_server(
            Server,
            "127.0.0.1",
            0,
            server_host_keys=[host_key],
            sftp_factory=lambda channel: asyncssh.SFTPServer(
                channel, chroot=str(share)
            ),
            allow_pty=False,
        ) as listener:
            port = listener.get_port()
            known = base / "known_hosts"
            known.write_bytes(
                f"[localhost]:{port} ".encode() + host_key.export_public_key()
            )
            config = base / "client.conf"
            config.write_text(
                f"Host localhost\n    AddressFamily inet\n"
                f'    IdentityFile "{identity}"\n    IdentitiesOnly yes\n'
                f'    UserKnownHostsFile "{known}"\n'
            )
            env = dict(
                os.environ, SYNCDESK_PORT=str(port), SYNCDESK_SSH_CONFIG=str(config)
            )
            if mode == "test":
                env["SYNCDESK_TEST_ROOT"] = str(share)
                command = [
                    sys.executable,
                    project / "tests/scenarios.py",
                    project / "dist/SyncDesk.app/Contents/MacOS/libsyncdesk.dylib",
                    "--ssh",
                ]
            else:
                env.update(
                    SYNCDESK_LOCAL=str(share / "source"), SYNCDESK_REMOTE="/target"
                )
                print(
                    f"Во втором терминале: export DEMO={shlex.quote(str(share))}",
                    flush=True,
                )
                command = [project / "dist/SyncDesk.app/Contents/MacOS/SyncDesk"]
            child = await asyncio.create_subprocess_exec(*command, env=env)
            try:
                return await child.wait()
            finally:
                if child.returncode is None:
                    child.terminate()
                    await child.wait()


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("mode", choices=["test", "demo"])
    sys.exit(asyncio.run(run(parser.parse_args().mode)))
