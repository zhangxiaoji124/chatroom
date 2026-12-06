"""Build the Windows x64 launcher with a bundled server and web UI."""

import argparse
import os
from pathlib import Path
import subprocess
import tempfile
from zipfile import ZIP_DEFLATED, ZipFile


ROOT = Path(__file__).resolve().parents[1]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--server", type=Path, default=ROOT / "build/chatroom_server_v2.exe")
    parser.add_argument("--output", type=Path, default=ROOT / "build/Chatroom-Portable.exe")
    options = parser.parse_args()
    server = options.server.resolve(strict=True)
    output = options.output.resolve()
    output.parent.mkdir(parents=True, exist_ok=True)
    csc = Path(os.environ["WINDIR"]) / "Microsoft.NET/Framework64/v4.0.30319/csc.exe"
    with tempfile.TemporaryDirectory(prefix="chatroom-portable-") as folder:
        payload = Path(folder) / "payload.zip"
        with ZipFile(payload, "w", ZIP_DEFLATED) as archive:
            archive.write(server, "chatroom_server_v2.exe")
            for asset in sorted((ROOT / "web").rglob("*")):
                if asset.is_file() and not any(part.startswith(".") for part in asset.relative_to(ROOT / "web").parts):
                    archive.write(asset, asset.relative_to(ROOT).as_posix())
        subprocess.run([
            str(csc), "/nologo", "/target:winexe", "/platform:x64", "/optimize+",
            "/codepage:65001", "/r:System.IO.Compression.dll", "/r:System.Web.Extensions.dll",
            "/resource:" + str(payload) + ",Chatroom.Payload", "/out:" + str(output),
            str(ROOT / "scripts/portable_launcher.cs"),
            str(ROOT / "scripts/portable_tcp_client.cs"),
        ], check=True)
    print(output)


if __name__ == "__main__":
    main()
