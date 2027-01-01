#!/usr/bin/env python3
"""Import a PEM CA bundle into a Yumnei tls-certificates package recipe."""
from __future__ import annotations

import argparse
import json
from pathlib import Path
import re
import shutil
import subprocess


def fail(message: str) -> None:
    raise SystemExit("import-ca-bundle: error: " + message)


def main() -> None:
    parser = argparse.ArgumentParser(description="Create a Yumnei CA bundle package from a PEM bundle")
    parser.add_argument("bundle", type=Path, help="trusted PEM bundle from a reviewed CA distribution")
    parser.add_argument("--output", type=Path, required=True, help="package recipe output directory")
    parser.add_argument("--version", required=True, help="source bundle release/version")
    args = parser.parse_args()

    raw = args.bundle.read_bytes()
    blocks = re.findall(rb"-----BEGIN CERTIFICATE-----.*?-----END CERTIFICATE-----", raw, re.S)
    if not blocks:
        fail("input contains no PEM certificates")
    openssl = shutil.which("openssl")
    if not openssl:
        fail("OpenSSL is required to validate certificates")
    for number, block in enumerate(blocks, 1):
        result = subprocess.run([openssl, "x509", "-noout"], input=block,
                                capture_output=True)
        if result.returncode:
            fail(f"invalid PEM certificate at position {number}")

    output = args.output.resolve()
    target = output / "ess/share/ca-certificates/yumnei-ca-bundle.pem"
    target.parent.mkdir(parents=True, exist_ok=True)
    target.write_bytes(b"\n".join(blocks) + b"\n")
    manifest = {
        "name": "tls-certificates",
        "version": args.version,
        "architecture": "any",
        "description": "Imported PEM trust anchors for Yumnei TLS clients",
        "dependencies": [],
        "files": ["ess/share/ca-certificates/yumnei-ca-bundle.pem"]
    }
    (output / "package.json").write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8", newline="\n")
    print(f"created tls-certificates recipe with {len(blocks)} PEM certificates at {output}")
    print("Review the source bundle and its license before publishing this package.")


if __name__ == "__main__":
    main()
