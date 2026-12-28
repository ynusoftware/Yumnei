#!/usr/bin/env python3
"""Create a Yumnei V2.1 root filesystem staging tree (not a mounted disk)."""
from __future__ import annotations

import argparse
import json
from pathlib import Path

DIRECTORIES = (
    "boot/grub", "dev", "etc/ypt/repos.d", "etc/yumnei", "exf",
    "home/root", "proc", "sys", "tmp", "var/cache/ypt/packages",
    "var/lib/ypt", "var/log", "var/run", "ess/bin", "ess/include",
    "ess/lib", "ess/share", "ess/share/man", "ess/src",
)

FILES = {
    "etc/os-release": (
        'NAME=Yumnei\nPRETTY_NAME="Yumnei V2.1"\nID=yumnei\n'
        'VERSION_ID=2.1\nDISTRIBUTOR="YNU Systems"\n'
    ),
    "etc/hostname": "yumnei\n",
    "etc/passwd": "root:x:0:0:Root:/home/root:/exf/sh\n",
    "etc/motd": "Yumnei V2.1\nDistributed by YNU Systems\n",
    "etc/yumnei/system.conf": (
        "# Yumnei system configuration\n"
        "EXECUTABLE_DIRECTORY=/exf\nUSERLAND_DIRECTORY=/ess\n"
        "INIT=/exf/init\nSHELL=/exf/sh\n"
        "PACKAGE_DATABASE=/var/lib/ypt/installed.json\n"
    ),
    "etc/ypt/repos.d/stable.conf": (
        "# Signed Yumnei stable package repository\n"
        "name=Yumnei Stable\nchannel=stable\narchitecture=x86_64\n"
        "base_url=https://theprojectcreatorof2amthoughts.github.io/YumneiPKG/\n"
        "index=repository/stable/x86_64/index.json\n"
        "signature=repository/stable/x86_64/index.json.sig\n"
    ),
    "etc/yumnei/inittab": (
        "# V2.1 startup contract; requires the native init/process/TTY runtime.\n"
        "init=/exf/init\n"
        "shell=/exf/sh\n"
        "login_prompt=user:\\s\n"
    ),
    "home/root/.thmconf": "# Themes: green, amber, blue, pink, white\ntheme=green\n",
    "home/root/.profile": (
        "# Yumnei root profile\n"
        "export PATH=/exf:/ess/bin\n"
        "# Yumnei shell expands the exact token -| to the current user's home.\n"
    ),
}


def main() -> None:
    parser = argparse.ArgumentParser(description="Create a Yumnei root filesystem staging tree")
    parser.add_argument("destination", type=Path)
    parser.add_argument("--force", action="store_true", help="allow adding the layout to a non-empty directory")
    args = parser.parse_args()
    root = args.destination.resolve()
    if root.exists() and any(root.iterdir()) and not args.force:
        parser.error(f"{root} is not empty (pass --force to add the Yumnei layout)")
    root.mkdir(parents=True, exist_ok=True)
    for item in DIRECTORIES:
        (root / item).mkdir(parents=True, exist_ok=True)
    for relative, content in FILES.items():
        path = root / relative
        path.parent.mkdir(parents=True, exist_ok=True)
        if path.exists() and not args.force:
            parser.error(f"refusing to overwrite existing file: {path}")
        path.write_text(content, encoding="utf-8")
    db_path = root / "var/lib/ypt/installed.json"
    if not db_path.exists():
        db = {"format": "yumnei-ypt-db", "version": 1, "packages": {}}
        db_path.write_text(json.dumps(db, indent=2) + "\n", encoding="utf-8")
    print(f"created Yumnei root filesystem staging tree at {root}")
    print("includes /exf, /ess, /etc, /var, /home, /dev, /proc and /sys")
    print("this is a staging tree, not a mounted or bootable root filesystem")


if __name__ == "__main__":
    main()
