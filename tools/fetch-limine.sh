#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
LIMINE_VERSION="12.11.3"
LIMINE_DIR="${ROOT_DIR}/tools/limine"
EXTRACT_DIR="${ROOT_DIR}/tools/limine-release"
ARCHIVE="${ROOT_DIR}/tools/limine-binary.tar.gz"
URL="https://github.com/limine-bootloader/limine/releases/download/v${LIMINE_VERSION}/limine-binary.tar.gz"

case "$(uname -s 2>/dev/null || true)" in
    MINGW*|MSYS*|CYGWIN*) HOST_TOOL_NAME="limine.exe" ;;
    *)                    HOST_TOOL_NAME="limine" ;;
esac
HOST_TOOL="${LIMINE_DIR}/${HOST_TOOL_NAME}"

mkdir -p "${ROOT_DIR}/tools" "${LIMINE_DIR}"

# Keep the extracted release separate from the normalized files consumed by
# the Makefiles. This makes repeated runs safe: copied files in LIMINE_DIR can
# never be mistaken for the original release directory.
need_extract=0
for file in limine-bios.sys limine-bios-cd.bin limine-uefi-cd.bin BOOTX64.EFI; do
    [[ -f "${LIMINE_DIR}/${file}" ]] || need_extract=1
done
[[ -f "${HOST_TOOL}" ]] || need_extract=1

if [[ "${need_extract}" == 1 ]]; then
    if [[ ! -f "${ARCHIVE}" ]]; then
        if command -v curl >/dev/null 2>&1; then
            curl -fL "${URL}" -o "${ARCHIVE}"
        elif command -v wget >/dev/null 2>&1; then
            wget -O "${ARCHIVE}" "${URL}"
        else
            echo "error: curl or wget is required to download Limine" >&2
            exit 1
        fi
    fi

    rm -rf "${EXTRACT_DIR}"
    mkdir -p "${EXTRACT_DIR}"
    tar -xzf "${ARCHIVE}" -C "${EXTRACT_DIR}"

    ASSET_DIR="$(dirname "$(find "${EXTRACT_DIR}" -type f -name limine-bios.sys -print -quit)")"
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
        cp "${source_file}" "${LIMINE_DIR}/${file}"
    done

    optional_ia32_efi="$(find "${ASSET_DIR}" -type f -name BOOTIA32.EFI -print -quit)"
    if [[ -n "${optional_ia32_efi}" ]]; then
        cp "${optional_ia32_efi}" "${LIMINE_DIR}/BOOTIA32.EFI"
    fi

    # Select the native host utility for this machine. Do not let find choose
    # a Windows PE .exe on Linux (or a POSIX binary on Windows/MSYS2).
    tool="$(find "${EXTRACT_DIR}" -type f -name "${HOST_TOOL_NAME}" -print -quit)"
    if [[ -z "${tool}" ]]; then
        make -C "${ASSET_DIR}"
        tool="$(find "${EXTRACT_DIR}" -type f -name "${HOST_TOOL_NAME}" -print -quit)"
    fi
    if [[ -z "${tool}" ]]; then
        echo "error: native Limine host utility (${HOST_TOOL_NAME}) was not found" >&2
        exit 1
    fi
    cp "${tool}" "${HOST_TOOL}"
    chmod +x "${HOST_TOOL}"
fi

if [[ ! -x "${HOST_TOOL}" ]]; then
    echo "error: Limine host utility is not executable: ${HOST_TOOL}" >&2
    exit 1
fi

echo "Limine ${LIMINE_VERSION} is ready (host utility: ${HOST_TOOL_NAME})."
