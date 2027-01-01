#!/usr/bin/env python3
"""Create a Yumnei V2.1 root filesystem staging tree (not a mounted disk)."""
from __future__ import annotations

import argparse
import json
from pathlib import Path

DIRECTORIES = (
    "boot/grub", "dev", "etc/ypt/repos.d", "etc/yumnei", "exf",
    "home/root", "mnt", "proc", "sys", "tmp", "var/cache/ypt/packages",
    "var/lib/ypt", "var/log", "var/run", "ess/bin", "ess/include",
    "ess/lib", "ess/share", "ess/share/man", "ess/share/ca-certificates", "ess/src",
)

FILES = {
    "etc/os-release": (
        'NAME=Yumnei\nPRETTY_NAME="Yumnei V2.2.9"\nID=yumnei\n'
        'VERSION_ID=2.2.9\nDISTRIBUTOR="YNU Systems"\n'
    ),
    "etc/hostname": "yumnei\n",
    "etc/resolv.conf": (
        "# Yumnei nameservers (edit with: raex dns <ip1> [ip2])\n"
        "# Cloudflare DNS; DHCP/gateway/VBox resolvers are fallbacks.\n"
        "nameserver 1.1.1.1\n"
        "nameserver 1.0.0.1\n"
    ),
    "etc/raexers": "root\n",
    "etc/passwd": "root:x:0:0:Root:/home/root:/exf/sh\n",
    "etc/motd": "Yumnei V2.2.9\nDistributed by YNU Systems\n",
    "etc/yumnei/system.conf": (
        "# Yumnei system configuration\n"
        "EXECUTABLE_DIRECTORY=/exf\nUSERLAND_DIRECTORY=/ess\n"
        "INIT=/exf/init\nSHELL=/exf/sh\n"
        "PACKAGE_DATABASE=/var/lib/ypt/installed.json\n"
    ),
    "etc/ypt/repos.d/stable.conf": (
        "# Signed Yumnei stable package repository\n"
        "name=Yumnei Stable\nchannel=stable\narchitecture=x86_64\n"
        "base_url=https://github.com/ynusoftware/YumneiPKG/\n"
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


SOURCE = Path(__file__).resolve().parents[1]

# Real files from this repository, so the installed system carries its own
# documentation, headers and command source.
COPIES = {
    "ess/share/doc/yumnei/README.md": "../README.md",
    "ess/share/doc/yumnei/layout.md": "docs/YUMNEI_OS_LAYOUT.md",
    "ess/share/doc/yumnei/yex-format.md": "docs/YEX_FORMAT.md",
    "ess/share/doc/yumnei/ypkg-format.md": "docs/YPKG_FORMAT.md",
    "ess/include/lib.h": "user/lib.h",
    "ess/include/yex.h": "kernel/user/yex.h",
    "ess/lib/user.ld": "user/user.ld",
    "ess/src/cmd.c": "user/cmd.c",
    "ess/src/wrtf64.h": "user/wrtf64.h",
}

MANUALS = {
    "ls": ("ls [path]", "List a directory. /sys is refused."),
    "cat": ("cat <file>", "Print a text file."),
    "lsf": ("lsf <file>", "Print a file with line numbers."),
    "pwd": ("pwd", "Print the current directory."),
    "echo": ("echo <text>...", "Print text. A leading -| expands to your home."),
    "dircrt": ("dircrt <dir>...", "Create directories. Parents must exist."),
    "wp": ("wp [-n] [-f] <path>", "Remove. -n skips the prompt, -f removes recursively."),
    "cfl": ("cfl <source> <destination> | cfl <source>... <directory>",
            "Copy a file like cp. A directory destination keeps the source name; multiple sources require a directory. Directories are not copied recursively."),
    "rnv": ("rnv <source> <destination>",
            "Move or rename a file or directory like mv. Directories are copied recursively then removed."),
    "glp": ("glp [-i] <pattern> <file>...",
            "Print lines matching a literal pattern like grep. -i ignores case. Exit 0 if any line matched."),
    "dvls": ("dvls", "List block devices and partitions like lsblk; device nodes are under /ydv (cd0, usb0, hda, ...)."),
    "cdchk": ("cdchk", "Print raw IDE signature bytes and AHCI port signatures/link state for optical-drive debugging."),
    "dns": ("dns [primary-ip] [secondary-ip]",
            "Show /etc/resolv.conf, or set up to two nameservers (root via raex). Example: raex dns 1.1.1.1 1.0.0.1 for Cloudflare."),
    "chkif": ("chkif <name>",
              "Check whether /exf/<name>.yex exists; prints its path or 'no <name>.yex in /exf'. ckif is an alias."),
    "wrtf": ("wrtf <file>", "Edit or create a text file."),
    "fetin": ("fetin <http(s)-url> [file]", "Download over HTTP or HTTPS (DNS names and DHCP are automatic). HTTPS is verified against /ess/share/ca-certificates/yumnei-ca-bundle.pem."),
    "yex": ("yex [run|verify|info] <file>", "Run or check a YEX program."),
    "ypt": ("ypt [status|fetch|list|ins|db|help]", "Package manager. fetch downloads pkgdb.list from YumneiPKG over HTTPS; ins <name|file.ypkg> installs locally or auto-fetches from the repository."),
    "status": ("status", "Show memory map, disk and network status."),
    "swusr": ("swusr [user]", "Switch user; default root. Asks for a password if one is registered."),
    "regpw": ("regpw [user]", "Register a password in /etc/userpw. Only root can set another user's."),
    "raex": ("raex [-n] [-k] [-u user] <command> | -s | -i | -v | -l",
             "Run as root or another user. Users must be listed in /etc/raexers."),
    "shd": ("raex shd [-rs]", "Shut down, or restart with -rs."),
    "mntu": ("raex mntu <cd0|usb0> <dir> | -u", "Mount a CD or USB drive read-only, or unmount."),
    "upd": ("raex upd <dir>", "Update system files from mounted media."),
}

GUIDES = {
    "boot": "krnl.elf is the kernel copied in by the disk builder.\nThe BIOS boot files live on the separate FAT16 partition.",
    "dev": "Devices handled by the kernel:\n  console  read a key / write to the screen\n  null     discards writes, reads empty\n  zero     reads zero bytes\n  cd0      ATAPI CD/DVD drive (mount with: raex mntu cd0 /mnt)\n  usb0     USB mass-storage drive (mount with: raex mntu usb0 /mnt)",
    "proc": "No process filesystem is mounted yet.\nUse the status command for memory, disk and network information.",
    "sys": "No kernel object filesystem is mounted yet.\nls refuses /sys; cat /sys/README still works.\nUse the status command for hardware information.",
    "tmp": "Scratch space. It is NOT cleared at boot; remove files with wp.",
    "var": "Changing system data: package database, cache, logs.",
    "var/log": "No logging service exists yet, so nothing is written here.",
    "var/run": "Reserved for runtime state. No services write here yet.",
    "var/cache/ypt/packages": "Reserved for downloaded .ypkg files.",
    "ess/bin": "Put your own secondary commands here.",
}
for name, text in GUIDES.items():
    FILES[f"{name}/README"] = f"/{name}\n\n{text}\n"
for name, (usage, text) in MANUALS.items():
    FILES[f"ess/share/man/{name}.txt"] = f"NAME\n  {name}\n\nUSAGE\n  {usage}\n\nDESCRIPTION\n  {text}\n"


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
        # newline="\n": text files must be LF-only (CRLF renders as ♪ glyphs
        # at line ends in the VGA editor; see user/wrtf64.h load).
        path.write_text(content, encoding="utf-8", newline="\n")
    for target, source in COPIES.items():
        path = root / target
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes((SOURCE / source).read_bytes())
    # TLS trust anchors for fetin/ypt HTTPS (Mozilla bundle snapshot in
    # tools/ca-certificates.pem; refresh it with a reviewed CA bundle).
    ca_dst = root / "ess/share/ca-certificates/yumnei-ca-bundle.pem"
    ca_src = SOURCE / "tools/ca-certificates.pem"
    if ca_src.exists():
        ca_dst.parent.mkdir(parents=True, exist_ok=True)
        ca_dst.write_bytes(ca_src.read_bytes())
    else:
        ca_dst.parent.mkdir(parents=True, exist_ok=True)
        ca_dst.write_bytes(b"")
        print("warning: no tools/ca-certificates.pem; HTTPS verification will fail")
    db_path = root / "var/lib/ypt/installed.json"
    if not db_path.exists():
        db = {"format": "yumnei-ypt-db", "version": 1, "packages": {}}
        db_path.write_text(json.dumps(db, indent=2) + "\n", encoding="utf-8", newline="\n")
    print(f"created Yumnei root filesystem staging tree at {root}")
    print("includes /exf, /ess, /etc, /var, /home, /dev, /proc and /sys")
    print("this is a staging tree, not a mounted or bootable root filesystem")


if __name__ == "__main__":
    main()
