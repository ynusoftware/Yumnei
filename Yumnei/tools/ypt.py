#!/usr/bin/env python3
"""Yumnei package manager bootstrap client.

Host-side staging client for the YPKG v1 archive and signed YumneiPKG index.
This is not represented as the native Yumnei executable: native syscalls,
credentials, VFS, and process execution are kernel/userland milestones.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import os
from pathlib import Path, PurePosixPath
import shutil
import subprocess
import sys
import tarfile
import tempfile
from urllib.error import URLError, HTTPError
from urllib.parse import urljoin, urlparse
from urllib.request import Request, urlopen

MANIFEST = "YUMNEI-PACKAGE.json"
YPKG_MANIFEST = "ypkgmft.ymft"
DB = Path("var/lib/ypt/installed.json")
FORMAT = "yumnei-ypkg"
VERSION = 1
INDEX_FORMAT = "yumnei-repository"
MAX_INDEX = 16 * 1024 * 1024
MAX_ARCHIVE = 2 * 1024 * 1024 * 1024
DEFAULT_REPO_CONFIG = Path("etc/ypt/repos.d/stable.conf")
DEFAULT_CACHE = Path("var/cache/ypt")


def fail(message: str) -> "NoReturn":
    raise SystemExit(f"ypt: error: {message}")


def safe_relative(value: str) -> PurePosixPath:
    if not isinstance(value, str):
        fail("package path must be a string")
    path = PurePosixPath(value)
    if path.is_absolute() or not path.parts or any(p in ("", ".", "..") for p in path.parts):
        fail(f"unsafe package path: {value!r}")
    if "\\" in value or "\0" in value or ":" in value:
        fail(f"invalid package path: {value!r}")
    return path


def sha256_bytes(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def read_manifest(raw: bytes) -> dict:
    try:
        data = json.loads(raw)
    except (UnicodeDecodeError, json.JSONDecodeError) as exc:
        fail(f"invalid package manifest: {exc}")
    if not isinstance(data, dict) or data.get("format") != FORMAT or data.get("format_version") != VERSION:
        fail("unsupported package format/version")
    for key in ("name", "version", "architecture", "files"):
        if key not in data:
            fail(f"manifest is missing {key!r}")
    if (not isinstance(data["name"], str) or not data["name"] or
            any(not (c.islower() or c.isdigit() or c in "-+._") for c in data["name"])):
        fail("invalid package name")
    if not isinstance(data["version"], str) or not data["version"]:
        fail("invalid package version")
    if data["architecture"] not in ("i686", "x86_64", "any"):
        fail("unsupported package architecture")
    if not isinstance(data["files"], list) or not data["files"]:
        fail("manifest files must be a non-empty list")
    seen = set()
    for item in data["files"]:
        if not isinstance(item, dict) or not {"path", "sha256", "mode"} <= item.keys():
            fail("each file entry needs path, sha256, and mode")
        rel = str(safe_relative(item["path"]))
        if rel in seen:
            fail(f"duplicate package path: {rel}")
        seen.add(rel)
        if (not isinstance(item["sha256"], str) or len(item["sha256"]) != 64 or
                any(c not in "0123456789abcdef" for c in item["sha256"].lower())):
            fail(f"invalid checksum for {rel}")
        if (not isinstance(item["mode"], int) or isinstance(item["mode"], bool) or
                item["mode"] < 0 or item["mode"] > 0o755):
            fail(f"invalid mode for {rel}")
    deps = data.get("dependencies", [])
    if not isinstance(deps, list) or any(not isinstance(x, str) or not x for x in deps):
        fail("dependencies must be an array of package names")
    return data


def read_package(archive: Path) -> tuple[dict, dict[str, tuple[bytes, int]]]:
    # YPKG v1 container: fixed integrity header + gzip tar payload.
    raw = archive.read_bytes()
    if raw.startswith(b"YPKG"):
        import io
        import struct
        header = struct.Struct("<4sHHIQ32s")
        if len(raw) < header.size:
            fail("truncated YPKG container")
        magic, version, flags, manifest_size, payload_size, digest = header.unpack_from(raw)
        payload_bytes = raw[header.size:]
        if (magic != b"YPKG" or version != 1 or flags != 0 or manifest_size != 0
                or payload_size != len(payload_bytes)
                or hashlib.sha256(payload_bytes).digest() != digest):
            fail("invalid YPKG container header or integrity digest")
        try:
            with tarfile.open(fileobj=io.BytesIO(payload_bytes), mode="r:gz") as tar:
                member_list = tar.getmembers()
                members = {}
                for member in member_list:
                    if not member.isfile():
                        fail(f"unsupported YPKG archive entry type: {member.name}")
                    if member.name in members:
                        fail(f"duplicate YPKG archive entry: {member.name}")
                    members[member.name] = member
                if YPKG_MANIFEST not in members:
                    fail(f"{archive}: missing {YPKG_MANIFEST}")
                stream = tar.extractfile(members[YPKG_MANIFEST])
                assert stream is not None
                manifest = json.loads(stream.read())
                if (manifest.get("format") != FORMAT or manifest.get("format_version") != VERSION
                        or manifest.get("architecture") not in ("i686", "x86_64", "any")):
                    fail("unsupported YPKG manifest")
                payload = {}
                expected = {YPKG_MANIFEST}
                if not isinstance(manifest.get("files"), list) or not manifest["files"]:
                    fail("YPKG manifest files must be a non-empty array")
                for item in manifest["files"]:
                    if not isinstance(item, dict):
                        fail("invalid YPKG file record")
                    arc = str(safe_relative(item.get("archive_path", "")))
                    dest = str(safe_relative(item.get("install_path", "")))
                    parts = PurePosixPath(arc).parts
                    if parts[0] == "exp" and len(parts) == 2:
                        required_dest = "exf/" + parts[1]
                    elif parts[0] == "ext":
                        if parts[1] == "yinclude" and len(parts) == 3:
                            required_dest = "ess/yinclude/" + parts[2]
                        elif parts[1] == "ylib" and len(parts) == 3:
                            required_dest = "ess/ylib/" + parts[2]
                        else:
                            fail(f"unsupported YPKG extension location: {arc}")
                    else:
                        fail(f"unsupported YPKG payload directory: {arc}")
                    if dest != required_dest:
                        fail(f"manifest destination does not match payload location: {arc}")
                    if arc in expected:
                        fail(f"duplicate YPKG manifest path: {arc}")
                    expected.add(arc)
                    member = members.get(arc)
                    if member is None:
                        fail(f"missing YPKG payload: {arc}")
                    file_stream = tar.extractfile(member)
                    assert file_stream is not None
                    content = file_stream.read()
                    if len(content) != item.get("size") or sha256_bytes(content) != item.get("sha256"):
                        fail(f"checksum mismatch: {arc}")
                    mode = item.get("mode", 0o644)
                    if not isinstance(mode, int) or isinstance(mode, bool) or mode < 0 or mode > 0o755:
                        fail(f"invalid mode for {arc}")
                    payload[dest] = (content, mode)
                if set(members) != expected:
                    fail("YPKG archive entries do not match its manifest")
                return manifest, payload
        except (tarfile.TarError, OSError, json.JSONDecodeError) as exc:
            fail(f"cannot read {archive}: {exc}")
    try:
        with tarfile.open(archive, "r:gz") as tar:
            members = tar.getmembers()
            by_name = {}
            for member in members:
                if member.name in by_name:
                    fail(f"duplicate archive entry: {member.name}")
                if not member.isfile():
                    fail(f"unsupported archive entry type: {member.name}")
                by_name[member.name] = member
            if MANIFEST not in by_name:
                fail(f"{archive}: missing {MANIFEST}")
            manifest_stream = tar.extractfile(by_name[MANIFEST])
            assert manifest_stream is not None
            manifest = read_manifest(manifest_stream.read())
            expected = {str(safe_relative(x["path"])): x for x in manifest["files"]}
            allowed = {MANIFEST} | {"payload/" + name for name in expected}
            if set(by_name) != allowed:
                fail(f"{archive}: archive entries do not match manifest")
            payload = {}
            for name, record in expected.items():
                member = by_name["payload/" + name]
                if member.size > MAX_ARCHIVE:
                    fail(f"payload file too large: {name}")
                stream = tar.extractfile(member)
                assert stream is not None
                content = stream.read()
                if sha256_bytes(content) != record["sha256"]:
                    fail(f"checksum mismatch: {name}")
                payload[name] = (content, record["mode"])
            return manifest, payload
    except (tarfile.TarError, OSError) as exc:
        fail(f"cannot read {archive}: {exc}")


def destination_for(root: Path, relative: str) -> Path:
    rel = safe_relative(relative)
    current = root
    for part in rel.parts[:-1]:
        current = current / part
        if current.is_symlink():
            fail(f"refusing symlink in package path: /{relative}")
    destination = root.joinpath(*rel.parts)
    if destination.is_symlink():
        fail(f"refusing symlink in package path: /{relative}")
    resolved_parent = destination.parent.resolve()
    if resolved_parent != root and root not in resolved_parent.parents:
        fail(f"package path escapes target root: /{relative}")
    return destination


def load_db(root: Path) -> dict:
    path = root / DB
    if not path.exists():
        return {"format": "yumnei-ypt-db", "version": 1, "packages": {}}
    try:
        data = json.loads(path.read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError) as exc:
        fail(f"cannot read package database: {exc}")
    if data.get("format") != "yumnei-ypt-db" or data.get("version") != 1:
        fail("unsupported package database")
    return data


def save_db(root: Path, db: dict) -> None:
    path = root / DB
    path.parent.mkdir(parents=True, exist_ok=True)
    fd, temporary = tempfile.mkstemp(prefix="installed.", dir=path.parent)
    try:
        with os.fdopen(fd, "w", encoding="utf-8") as stream:
            json.dump(db, stream, indent=2, sort_keys=True)
            stream.write("\n")
            stream.flush()
            os.fsync(stream.fileno())
        os.replace(temporary, path)
    finally:
        if os.path.exists(temporary):
            os.unlink(temporary)


def install_archive(archive: Path, root: Path, replace: bool = False) -> dict:
    root = root.resolve()
    manifest, payload = read_package(archive)
    db = load_db(root)
    name = manifest["name"]
    previous = db["packages"].get(name)
    if previous and not replace:
        fail(f"{name} is already installed (use --replace)")
    if previous:
        for rel in previous.get("files", []):
            safe_relative(rel)
    owners = {}
    for owner, item in db["packages"].items():
        if owner == name:
            continue
        for rel in item.get("files", []):
            owners[rel] = owner
    for rel in payload:
        if rel in owners:
            fail(f"/{rel} is already owned by package {owners[rel]}")
        destination = destination_for(root, rel)
        if destination.exists() and not (previous and rel in previous.get("files", [])):
            fail(f"refusing to overwrite unowned file: /{rel}")

    backup = {}
    written = []
    try:
        if previous:
            for rel in previous.get("files", []):
                path = root.joinpath(*safe_relative(rel).parts)
                if path.is_file() and not path.is_symlink():
                    backup[rel] = (path.read_bytes(), path.stat().st_mode & 0o777)
        for rel, (content, mode) in payload.items():
            destination = destination_for(root, rel)
            destination.parent.mkdir(parents=True, exist_ok=True)
            written.append(rel)
            destination.write_bytes(content)
            os.chmod(destination, mode & 0o755)
        if previous:
            for rel in previous.get("files", []):
                if rel not in payload:
                    stale = destination_for(root, rel)
                    if stale.is_file():
                        stale.unlink()
        db["packages"][name] = {
            "version": manifest["version"],
            "architecture": manifest["architecture"],
            "files": sorted(payload),
            "dependencies": manifest.get("dependencies", []),
        }
        save_db(root, db)
    except Exception:
        for rel in written:
            path = root.joinpath(*safe_relative(rel).parts)
            if path.is_file() and not path.is_symlink():
                path.unlink()
        for rel, (content, mode) in backup.items():
            path = root.joinpath(*safe_relative(rel).parts)
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(content)
            os.chmod(path, mode)
        raise
    print(f"installed {name} {manifest['version']} into {root}")
    return manifest


def cmd_pack(args: argparse.Namespace) -> None:
    source = args.directory.resolve()
    try:
        metadata = json.loads((source / "package.json").read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError) as exc:
        fail(f"cannot read package.json: {exc}")
    contents = {}
    records = []
    for value in metadata.get("files", []):
        rel = safe_relative(value)
        if str(rel) in contents:
            fail(f"duplicate package path: {rel}")
        file_path = source.joinpath(*rel.parts)
        if file_path.is_symlink() or not file_path.is_file():
            fail(f"not a regular package file: {value}")
        content = file_path.read_bytes()
        mode = 0o755 if (file_path.stat().st_mode & 0o111) or str(rel).startswith("exf/") else 0o644
        contents[str(rel)] = (content, mode)
        records.append({"path": str(rel), "sha256": sha256_bytes(content), "mode": mode})
    if not records:
        fail("package.json must list at least one file")
    architecture = metadata.get("architecture", "x86_64")
    if architecture not in ("i686", "x86_64", "any"):
        fail(f"unsupported package architecture: {architecture!r}")
    manifest = {
        "format": FORMAT, "format_version": VERSION,
        "name": metadata.get("name", ""), "version": metadata.get("version", ""),
        "architecture": architecture,
        "description": metadata.get("description", ""),
        "dependencies": metadata.get("dependencies", []),
        "files": sorted(records, key=lambda x: x["path"]),
    }
    read_manifest(json.dumps(manifest, sort_keys=True).encode("utf-8"))
    output = args.output or Path(f'{manifest["name"]}-{manifest["version"]}.ypkg')
    output.parent.mkdir(parents=True, exist_ok=True)
    import io
    with tarfile.open(output, "w:gz") as tar:
        encoded = json.dumps(manifest, indent=2, sort_keys=True).encode()
        info = tarfile.TarInfo(MANIFEST); info.size = len(encoded); info.mode = 0o644
        tar.addfile(info, io.BytesIO(encoded))
        for name, (content, mode) in sorted(contents.items()):
            info = tarfile.TarInfo("payload/" + name); info.size = len(content); info.mode = mode
            tar.addfile(info, io.BytesIO(content))
    print(f"created {output} ({manifest['name']} {manifest['version']})")


def load_repositories(root: Path, config: Path | None) -> list[dict]:
    path = (root / config) if config and not config.is_absolute() else config
    path = path or (root / DEFAULT_REPO_CONFIG)
    if not path.is_file():
        fail(f"repository configuration not found: {path}")
    repositories = []
    current = {}
    for raw in path.read_text(encoding="utf-8").splitlines():
        line = raw.strip()
        if not line or line.startswith("#"):
            continue
        if "=" not in line:
            fail(f"invalid repository config line: {raw}")
        key, value = line.split("=", 1)
        current[key.strip()] = value.strip()
    required = ("name", "base_url", "index", "signature")
    if not all(current.get(k) for k in required):
        fail(f"repository config must define {', '.join(required)}")
    parsed = urlparse(current["base_url"])
    if parsed.scheme != "https" or not parsed.netloc:
        fail("package repositories must use HTTPS")
    current["base_url"] = current["base_url"].rstrip("/") + "/"
    repositories.append(current)
    return repositories


def fetch_url(url: str, limit: int) -> bytes:
    request = Request(url, headers={"User-Agent": "Yumnei-ypt/0.1", "Accept": "application/json, application/octet-stream"})
    try:
        with urlopen(request, timeout=30) as response:
            if response.status != 200:
                fail(f"HTTP {response.status} while fetching {url}")
            data = response.read(limit + 1)
    except (URLError, HTTPError, TimeoutError) as exc:
        fail(f"download failed for {url}: {exc}")
    if len(data) > limit:
        fail(f"download exceeds size limit: {url}")
    return data


def verify_signature(index_data: bytes, signature: bytes, public_key: Path) -> None:
    openssl = shutil.which("openssl")
    if not openssl:
        fail("OpenSSL with Ed25519 support is required to verify repository signatures")
    with tempfile.TemporaryDirectory(prefix="ypt-verify-") as temp:
        index_path = Path(temp) / "index.json"
        sig_path = Path(temp) / "index.sig"
        index_path.write_bytes(index_data); sig_path.write_bytes(signature)
        result = subprocess.run(
            [openssl, "pkeyutl", "-verify", "-pubin", "-inkey", str(public_key),
             "-sigfile", str(sig_path), "-rawin", "-in", str(index_path)],
            text=True, capture_output=True,
        )
        if result.returncode:
            fail("repository index signature is invalid or public key is not trusted")


def update_indexes(args: argparse.Namespace) -> list[tuple[dict, dict]]:
    root = args.root.resolve()
    repos = load_repositories(root, args.repo_config)
    key = args.public_key or (root / "etc/ypt/repo.pub")
    if not key.is_file():
        fail(f"trusted repository public key not found: {key}")
    cache = root / DEFAULT_CACHE
    cache.mkdir(parents=True, exist_ok=True)
    result = []
    for repo in repos:
        index_url = urljoin(repo["base_url"], repo["index"])
        sig_url = urljoin(repo["base_url"], repo["signature"])
        index_data = fetch_url(index_url, MAX_INDEX)
        signature = fetch_url(sig_url, 1024 * 1024)
        verify_signature(index_data, signature, key)
        try:
            index = json.loads(index_data)
        except json.JSONDecodeError as exc:
            fail(f"invalid signed repository index: {exc}")
        if index.get("format") != INDEX_FORMAT or index.get("format_version") != 1:
            fail("unsupported repository index format")
        if index.get("architecture") not in (args.arch, "any"):
            fail(f"repository architecture mismatch: {index.get('architecture')}")
        if not isinstance(index.get("packages"), list):
            fail("repository index packages must be an array")
        for item in index["packages"]:
            if item.get("architecture") not in (args.arch, "any"):
                continue
            safe_relative(item.get("archive", ""))
            if not isinstance(item.get("sha256"), str) or len(item["sha256"]) != 64:
                fail(f"invalid index checksum for {item.get('name')}")
        cache_name = repo["name"].lower().replace(" ", "-")
        (cache / (cache_name + ".json")).write_bytes(index_data)
        result.append((repo, index))
    print(f"updated {len(result)} signed repository index(es)")
    return result


def cached_indexes(args: argparse.Namespace) -> list[tuple[dict, dict]]:
    root = args.root.resolve()
    repos = load_repositories(root, args.repo_config)
    cache = root / DEFAULT_CACHE
    result = []
    for repo in repos:
        cache_name = repo["name"].lower().replace(" ", "-")
        path = cache / (cache_name + ".json")
        if not path.is_file():
            fail("no cached repository index; run 'ypt update' first")
        result.append((repo, json.loads(path.read_text(encoding="utf-8"))))
    return result


def catalog(args: argparse.Namespace, refresh: bool = False) -> tuple[list[dict], list[dict]]:
    indexes = update_indexes(args) if refresh else cached_indexes(args)
    packages = []
    repos = []
    for repo, index in indexes:
        repos.append(repo)
        for item in index["packages"]:
            if item.get("architecture") in (args.arch, "any"):
                packages.append({**item, "_repo": repo})
    return packages, repos


def cmd_update(args: argparse.Namespace) -> None:
    update_indexes(args)


def cmd_search(args: argparse.Namespace) -> None:
    packages, _ = catalog(args)
    term = args.term.lower()
    matches = [p for p in packages if term in p["name"].lower() or term in p.get("description", "").lower()]
    for p in sorted(matches, key=lambda x: x["name"]):
        print(f'{p["name"]} {p["version"]} [{p["architecture"]}] - {p.get("description", "")}')
    if not matches:
        print("No matching packages.")


def resolve_dependencies(name: str, packages: list[dict], visiting=None, resolved=None) -> list[dict]:
    if visiting is None:
        visiting = set()
    if resolved is None:
        resolved = []
    by_name = {}
    for item in packages:
        by_name.setdefault(item["name"], item)
    if name in visiting:
        fail(f"dependency cycle involving {name}")
    if any(p["name"] == name for p in resolved):
        return resolved
    package = by_name.get(name)
    if package is None:
        fail(f"package not found in configured repositories: {name}")
    visiting.add(name)
    for dependency in package.get("dependencies", []):
        resolved = resolve_dependencies(dependency, packages, visiting, resolved)
    visiting.remove(name)
    resolved.append(package)
    return resolved


def download_package(entry: dict, destination: Path) -> Path:
    repo = entry["_repo"]
    url = urljoin(repo["base_url"], repo["index"])
    base = url.rsplit("/", 1)[0] + "/"
    archive_url = urljoin(base, entry["archive"])
    data = fetch_url(archive_url, min(MAX_ARCHIVE, int(entry.get("size", MAX_ARCHIVE))))
    if len(data) != entry["size"] or sha256_bytes(data) != entry["sha256"]:
        fail(f"archive integrity check failed: {entry['name']}")
    destination.parent.mkdir(parents=True, exist_ok=True)
    destination.write_bytes(data)
    manifest, _ = read_package(destination)
    for key in ("name", "version", "architecture"):
        if manifest.get(key) != entry.get(key):
            fail(f"repository/archive metadata mismatch: {entry['name']} ({key})")
    return destination


def cmd_ins(args: argparse.Namespace) -> None:
    source = Path(args.package)
    if source.is_file():
        install_archive(source, args.root, args.replace)
        return
    packages, _ = catalog(args, refresh=args.refresh)
    plan = resolve_dependencies(args.package, packages)
    db = load_db(args.root.resolve())
    for entry in plan:
        installed = db["packages"].get(entry["name"])
        if installed and installed["version"] == entry["version"]:
            continue
        archive = download_package(entry, args.root.resolve() / DEFAULT_CACHE / "packages" /
                                  f'{entry["name"]}-{entry["version"]}.ypkg')
        install_archive(archive, args.root, replace=bool(installed) or args.replace)
        db = load_db(args.root.resolve())


def cmd_remove(args: argparse.Namespace) -> None:
    root = args.root.resolve()
    db = load_db(root)
    name = args.name
    package = db["packages"].get(name)
    if package is None:
        fail(f"{name} is not installed")
    dependents = [n for n, p in db["packages"].items() if name in p.get("dependencies", [])]
    if dependents and not args.force:
        fail(f"required by: {', '.join(sorted(dependents))}")
    for rel in package["files"]:
        path = destination_for(root, rel)
        if path.is_file():
            path.unlink()
    del db["packages"][name]
    save_db(root, db)
    print(f"removed {name}")


def cmd_list(args: argparse.Namespace) -> None:
    db = load_db(args.root.resolve())
    if not db["packages"]:
        print("No packages installed.")
        return
    for name, item in sorted(db["packages"].items()):
        print(f'{name} {item["version"]} [{item["architecture"]}]')


def version_key(value: str):
    import re
    return tuple((0, int(part)) if part.isdigit() else (1, part.lower())
                 for part in re.findall(r"\d+|[A-Za-z]+", value))


def cmd_upgrade(args: argparse.Namespace) -> None:
    packages, _ = catalog(args, refresh=True)
    db = load_db(args.root.resolve())
    changed = 0
    for name, installed in sorted(db["packages"].items()):
        candidates = [p for p in packages if p["name"] == name]
        if not candidates:
            continue
        latest = max(candidates, key=lambda p: version_key(p["version"]))
        if latest["version"] == installed["version"]:
            continue
        archive = download_package(latest, args.root.resolve() / DEFAULT_CACHE / "packages" /
                                  f'{name}-{latest["version"]}.ypkg')
        install_archive(archive, args.root, replace=True)
        changed += 1
    print(f"upgraded {changed} package(s)")


def add_repo_options(parser):
    parser.add_argument("--root", type=Path, required=True, help="selected Yumnei root filesystem")
    parser.add_argument("--repo-config", type=Path)
    parser.add_argument("--public-key", type=Path)
    parser.add_argument("--arch", default="x86_64")


def build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(prog="ypt", description="Yumnei package manager")
    sub = parser.add_subparsers(dest="command", required=True)
    pack = sub.add_parser("pack", help="build a .ypkg archive from a package directory")
    pack.add_argument("directory", type=Path); pack.add_argument("-o", "--output", type=Path)
    pack.set_defaults(func=cmd_pack)
    for name, func in (("verify", None), ("info", None)):
        item = sub.add_parser(name); item.add_argument("package", type=Path)
        item.set_defaults(func=(lambda a: print(json.dumps(read_package(a.package)[0], indent=2))) if name == "info" else
                          (lambda a: print(f'verified {read_package(a.package)[0]["name"]}')))
    ins = sub.add_parser("ins", help="install a local .ypkg or a repository package name")
    ins.add_argument("package"); ins.add_argument("--root", type=Path, required=True)
    ins.add_argument("--replace", action="store_true"); ins.add_argument("--refresh", action="store_true")
    ins.add_argument("--repo-config", type=Path); ins.add_argument("--public-key", type=Path); ins.add_argument("--arch", default="x86_64")
    ins.set_defaults(func=cmd_ins)
    remove = sub.add_parser("remove"); remove.add_argument("name"); remove.add_argument("--root", type=Path, required=True); remove.add_argument("--force", action="store_true"); remove.set_defaults(func=cmd_remove)
    listing = sub.add_parser("list"); listing.add_argument("--root", type=Path, required=True); listing.set_defaults(func=cmd_list)
    update = sub.add_parser("update"); add_repo_options(update); update.set_defaults(func=cmd_update)
    upd = sub.add_parser("upd", help="alias for upgrade"); add_repo_options(upd); upd.set_defaults(func=cmd_upgrade)
    search = sub.add_parser("search"); search.add_argument("term"); add_repo_options(search); search.set_defaults(func=cmd_search)
    upgrade = sub.add_parser("upgrade"); add_repo_options(upgrade); upgrade.set_defaults(func=cmd_upgrade)
    return parser


def main() -> None:
    args = build_parser().parse_args()
    args.func(args)


if __name__ == "__main__":
    main()
