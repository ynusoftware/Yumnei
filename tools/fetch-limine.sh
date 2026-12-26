#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
LIMINE_VERSION="12.11.3"
LIMINE_DIR="${ROOT_DIR}/tools/limine"
ARCHIVE="${ROOT_DIR}/tools/limine-binary.tar.gz"
URL="https://github.com/limine-bootloader/limine/releases/download/v${LIMINE_VERSION}/limine-binary.tar.gz"

mkdir -p "${ROOT_DIR}/tools"
if [[ ! -f "${LIMINE_DIR}/limine-bios.sys" || ! -f "${LIMINE_DIR}/limine-bios-cd.bin" || ! -f "${LIMINE_DIR}/limine-uefi-cd.bin" ]]; then
    rm -rf "${LIMINE_DIR}"
    mkdir -p "${LIMINE_DIR}"
    if command -v curl >/dev/null 2>&1; then
        curl -fL "${URL}" -o "${ARCHIVE}"
    elif command -v wget >/dev/null 2>&1; then
        wget -O "${ARCHIVE}" "${URL}"
    else
        echo "error: curl or wget is required to download Limine" >&2
        exit 1
    fi
    tar -xzf "${ARCHIVE}" -C "${LIMINE_DIR}"
fi

ASSET_DIR="$(dirname "$(find "${LIMINE_DIR}" -type f -name limine-bios.sys -print -quit)")"
if [[ -z "${ASSET_DIR}" || "${ASSET_DIR}" == "." ]]; then
    echo "error: limine-bios.sys was not found in the Limine archive" >&2
    exit 1
fi

for file in limine-bios.sys limine-bios-cd.bin limine-uefi-cd.bin BOOTX64.EFI; do
    source_file="$(find "${ASSET_DIR}" -type f -name "${file}" -print -quit)"
    if [[ -z "${source_file}" ]]; then
        echo "error: Limine binary release is missing ${file}" >&2
        exit 1
    fi
    target_file="${LIMINE_DIR}/${file}"
    if [[ "${source_file}" != "${target_file}" ]]; then
        cp "${source_file}" "${target_file}"
    fi
done

optional_ia32_efi="$(find "${ASSET_DIR}" -type f -name BOOTIA32.EFI -print -quit)"
if [[ -n "${optional_ia32_efi}" && "${optional_ia32_efi}" != "${LIMINE_DIR}/BOOTIA32.EFI" ]]; then
    cp "${optional_ia32_efi}" "${LIMINE_DIR}/BOOTIA32.EFI"
fi

# The extracted archive may contain a directory named "limine". Never
# use -x alone here: directories are executable on POSIX systems.
tool="$(find "${ASSET_DIR}" -type f \\( -name limine -o -name limine.exe \\) -print -quit)"
if [[ -z "${tool}" ]]; then
    make -C "${ASSET_DIR}"
    tool="$(find "${ASSET_DIR}" -type f \\( -name limine -o -name limine.exe \\) -print -quit)"
fi
if [[ -z "${tool}" ]]; then
    echo "error: Limine host utility was not found after building the release sources" >&2
    exit 1
fi
cp "${tool}" "${ROOT_DIR}/tools/limine-host.exe"

echo "Limine ${LIMINE_VERSION} is ready in tools/limine."
