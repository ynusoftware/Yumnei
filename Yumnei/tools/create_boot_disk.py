#!/usr/bin/env python3
import argparse
import os
import pathlib
import shutil
import struct
import subprocess
import tempfile
import uuid

import fat16

SECTOR_SIZE = 512
IMAGE_SIZE = 64 * 1024 * 1024
FIRST_PARTITION_LBA = 2048
PARTITION_TYPE_LINUX = 0x83
PARTITION_TYPE_FAT16 = 0x0E
# Limine cannot read ext2, so its boot files live in a FAT partition at the end.
BOOT_PARTITION_LBA = IMAGE_SIZE // SECTOR_SIZE - fat16.TOTAL_SECTORS


def run(*command: str) -> None:
    subprocess.run(command, check=True)


def write_mbr(image: pathlib.Path, root_end_lba: int) -> None:
    partition_sectors = root_end_lba - FIRST_PARTITION_LBA
    with image.open("r+b") as output:
        mbr = bytearray(SECTOR_SIZE)
        mbr[446:462] = struct.pack(
            "<B3sB3sII",
            0x80,
            b"\x00\x02\x00",
            PARTITION_TYPE_LINUX,
            b"\xfe\xff\xff",
            FIRST_PARTITION_LBA,
            partition_sectors,
        )
        if root_end_lba == BOOT_PARTITION_LBA:
            mbr[462:478] = struct.pack(
                "<B3sB3sII", 0, b"\xfe\xff\xff", PARTITION_TYPE_FAT16, b"\xfe\xff\xff",
                BOOT_PARTITION_LBA, fat16.TOTAL_SECTORS)
        mbr[510:512] = b"\x55\xaa"
        output.write(mbr)


def resolve_mke2fs() -> list[str]:
    # Prefer an explicitly configured e2fsprogs build, then the project-local
    # MSYS2 wrapper used by the Yumnei development environment.
    e2fsprogs = os.environ.get("E2FSPROGS") or shutil.which("e2fsprogs")
    if e2fsprogs:
        return [e2fsprogs, "--unpin-program=mke2fs"]

    local_tools = pathlib.Path(__file__).resolve().parents[1] / ".tools" / "bin"
    for candidate in (local_tools / "mke2fs", local_tools / "mke2fs.exe"):
        if candidate.is_file():
            # On Windows, Python cannot execute a Bash script directly (WinError
            # 193). Launch the project wrapper through the MSYS2/Git Bash shell.
            if os.name == "nt" and candidate.suffix.lower() != ".exe":
                bash = shutil.which("bash")
                if bash is None:
                    raise RuntimeError(
                        f"found {candidate}, but bash is not on PATH; "
                        "add MSYS2 CLANG64's usr/bin directory to PATH"
                    )
                return [bash, str(candidate)]
            return [str(candidate)]

    mke2fs = shutil.which("mke2fs")
    if mke2fs:
        return [mke2fs]
    raise RuntimeError(
        "mke2fs not found; install/provide e2fsprogs, add mke2fs to PATH, "
        "or place the project wrapper at .tools/bin/mke2fs inside the Yumnei directory"
    )


def format_partition(image: pathlib.Path, root: pathlib.Path, filesystem_uuid: str, end_lba: int) -> None:
    partition_blocks = (end_lba - FIRST_PARTITION_LBA) // 2
    run(
        *resolve_mke2fs(),
        "-q",
        "-F",
        "-t",
        "ext2",
        "-b",
        "1024",
        "-U",
        filesystem_uuid,
        "-E",
        f"offset={FIRST_PARTITION_LBA * SECTOR_SIZE}",
        "-d",
        str(root),
        str(image),
        str(partition_blocks),
    )


def main() -> int:
    parser = argparse.ArgumentParser(description="Build a bootable Yumnei hard-drive image.")
    parser.add_argument("--overwrite", action="store_true", help="replace the generated output image")
    parser.add_argument("--data-only", action="store_true", help="create an ext2 root disk for an already-booted kernel")
    parser.add_argument("--limine", action="store_true", help="install Limine BIOS boot files and boot code instead of GRUB")
    parser.add_argument("--limine-dir", type=pathlib.Path, help="directory containing Limine BIOS files")
    parser.add_argument("--limine-tool", type=pathlib.Path, help="path to the staged Limine host executable")
    parser.add_argument("--limine-config", type=pathlib.Path, help="Limine configuration to install as /boot/limine.conf")
    parser.add_argument("--rootfs", type=pathlib.Path, help="copy this staged Yumnei root filesystem into the ext2 partition")
    parser.add_argument("output", type=pathlib.Path)
    parser.add_argument("kernel", type=pathlib.Path)
    parser.add_argument("grub_config", type=pathlib.Path)
    args = parser.parse_args()

    if args.limine:
        limine_config = args.limine_config or args.grub_config
        if args.limine_dir is None:
            parser.error("--limine requires --limine-dir")
        limine_tool = args.limine_tool
        if limine_tool is None:
            candidates = [p for p in args.limine_dir.rglob("*") if p.is_file() and p.name.lower() in ("limine", "limine.exe")]
            if len(candidates) != 1:
                parser.error("could not uniquely locate Limine host utility; pass --limine-tool")
            limine_tool = candidates[0]
        if not limine_tool.is_file():
            parser.error(f"Limine host utility not found: {limine_tool}")
        bios_file = args.limine_dir / "limine-bios.sys"
        if not bios_file.is_file():
            parser.error(f"Limine BIOS file not found: {bios_file}")
        if not limine_config.is_file():
            parser.error(f"Limine configuration not found: {limine_config}")
    else:
        required_tools = ("grub-install",) if not args.data_only else ()
        missing = [tool for tool in required_tools if shutil.which(tool) is None]
        if missing:
            parser.error("missing required tools: " + ", ".join(missing))
        if not args.grub_config.is_file():
            parser.error(f"input file not found: {args.grub_config}")
    if not args.kernel.is_file():
        parser.error(f"input file not found: {args.kernel}")
    if args.rootfs is not None and not args.rootfs.is_dir():
        parser.error(f"root filesystem directory not found: {args.rootfs}")
    if args.output.exists() and not args.overwrite:
        parser.error(f"refusing to overwrite existing image: {args.output}")

    args.output.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=args.output.parent) as temp_dir:
        temp = pathlib.Path(temp_dir)
        image = temp / "disk.img"
        root = temp / "root"
        root.mkdir()
        if args.rootfs is not None:
            shutil.copytree(args.rootfs, root, dirs_exist_ok=True)
        boot = root / "boot"
        grub_dir = boot / "grub"
        grub_dir.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(args.kernel, boot / "krnl.elf")
        if not args.limine:
            shutil.copyfile(args.grub_config, grub_dir / "grub.cfg")
        root_end = BOOT_PARTITION_LBA if args.limine else IMAGE_SIZE // SECTOR_SIZE

        with image.open("wb") as output:
            output.truncate(IMAGE_SIZE)
        write_mbr(image, root_end)

        filesystem_uuid = str(uuid.uuid4())
        format_partition(image, root, filesystem_uuid, root_end)
        if args.limine:
            volume = fat16.build({
                "limine-bios.sys": (args.limine_dir / "limine-bios.sys").read_bytes(),
                "limine.conf": (args.limine_config or args.grub_config).read_bytes(),
                "krnl.elf": args.kernel.read_bytes(),
            }, BOOT_PARTITION_LBA)
            with image.open("r+b") as output:
                output.seek(BOOT_PARTITION_LBA * SECTOR_SIZE)
                output.write(volume)
            run(str(limine_tool), "bios-install", str(image))
        elif not args.data_only:
            run(
                "grub-install",
                "--target=i386-pc",
                f"--boot-directory={boot}",
                "--modules=part_msdos ext2 multiboot2",
                "--recheck",
                "--skip-fs-probe",
                "--force",
                str(image),
            )
            # grub-install adds its modules and configuration to the staged /boot tree.
            format_partition(image, root, filesystem_uuid, root_end)
        os.replace(image, args.output)

    print(f"Created bootable disk image: {args.output}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
