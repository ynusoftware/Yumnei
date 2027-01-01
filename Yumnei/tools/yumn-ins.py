#!/usr/bin/env python3
"""yumn-ins: stage Yumnei onto already-mounted target and EFI filesystems.

This intentionally does not partition or format disks. The current x86-64
kernel is still a bootstrap smoke image and cannot mount a root filesystem or
launch init, so the tool labels the result as an experimental installation.
"""
from __future__ import annotations

import argparse
import os
from pathlib import Path
import shutil
import subprocess
import sys


def fail(message: str) -> None:
    raise SystemExit(f"yumn-ins: error: {message}")


def require_mount(path: Path, label: str) -> Path:
    resolved = path.resolve()
    if not resolved.is_dir() or not os.path.ismount(resolved):
        fail(f"{label} must be an existing mounted filesystem: {resolved}")
    return resolved


def copy_tree(source: Path, destination: Path) -> None:
    if not source.is_dir():
        fail(f"root filesystem staging directory not found: {source}")
    for item in source.iterdir():
        target = destination / item.name
        if item.is_symlink():
            fail(f"refusing symlink in rootfs staging tree: {item}")
        if item.is_dir():
            shutil.copytree(item, target, dirs_exist_ok=True, symlinks=False)
        elif item.is_file():
            target.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(item, target)


def install(args: argparse.Namespace) -> None:
    root = require_mount(args.root, "root target")
    esp = require_mount(args.esp, "EFI System Partition")
    if root == esp:
        fail("root and EFI targets must be distinct mounted filesystems")
    rootfs = args.rootfs.resolve()
    kernel = args.kernel.resolve()
    if not kernel.is_file():
        fail(f"kernel image not found: {kernel}")
    if rootfs == root or root in rootfs.parents or rootfs in root.parents:
        fail("rootfs staging directory must be outside the target root filesystem")
    if not (rootfs / "etc/os-release").is_file():
        fail("rootfs does not look like a Yumnei root filesystem (missing etc/os-release)")
    grub_install = shutil.which("grub-install")
    if not grub_install:
        fail("grub-install is unavailable; install GRUB EFI before modifying target filesystems")
    if not args.yes:
        print("TARGET ROOT:", root)
        print("TARGET EFI: ", esp)
        print("KERNEL:     ", kernel)
        print("ROOTFS:     ", rootfs)
        answer = input("Copy Yumnei files to these mounted filesystems? Type INSTALL: ")
        if answer != "INSTALL":
            fail("installation cancelled")

    boot = root / "boot"
    boot.mkdir(parents=True, exist_ok=True)
    copy_tree(rootfs, root)
    shutil.copy2(kernel, boot / "yumnei.elf")

    grub_dir = esp / "EFI" / "Yumnei"
    grub_dir.mkdir(parents=True, exist_ok=True)
    grub_cfg = root / "boot" / "grub" / "grub.cfg"
    grub_cfg.parent.mkdir(parents=True, exist_ok=True)
    grub_cfg.write_text(
        "set timeout=5\n"
        "set default=0\n"
        "menuentry 'Yumnei V2.2.9 (experimental x86-64 bootstrap)' {\n"
        "    multiboot2 /boot/yumnei.elf\n"
        "    boot\n"
        "}\n",
        encoding="utf-8", newline="\n",
    )

    result = subprocess.run(
            [grub_install, "--target=x86_64-efi", "--efi-directory", str(esp),
             "--boot-directory", str(boot), "--bootloader-id=Yumnei", "--no-nvram"],
            text=True, capture_output=True,
        )
    if result.returncode:
        fail("grub-install failed: " + (result.stderr.strip() or result.stdout.strip()))

    print("Yumnei files staged and GRUB EFI installed.")
    print("WARNING: this kernel build is still a Multiboot2 smoke test. It does not")
    print("mount the installed root filesystem or launch /exf/init yet; this disk")
    print("is not a usable boot-to-shell Yumnei installation.")


def main() -> None:
    parser = argparse.ArgumentParser(prog="yumn-ins", description="Install Yumnei onto mounted filesystems")
    sub = parser.add_subparsers(dest="command", required=True)
    cmd = sub.add_parser("install", help="stage files onto existing mounted root and EFI filesystems")
    cmd.add_argument("--root", type=Path, required=True, help="mounted target root filesystem")
    cmd.add_argument("--esp", type=Path, required=True, help="mounted EFI System Partition")
    cmd.add_argument("--rootfs", type=Path, required=True, help="built Yumnei rootfs staging directory")
    cmd.add_argument("--kernel", type=Path, required=True, help="built x86-64 kernel image")
    cmd.add_argument("--yes", action="store_true", help="skip interactive copy confirmation")
    cmd.set_defaults(func=install)
    args = parser.parse_args()
    args.func(args)


if __name__ == "__main__":
    main()
