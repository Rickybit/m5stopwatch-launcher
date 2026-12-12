"""Scans firmware images and build artifacts for personal paths and secrets.

Used by tools/public_build.py (the launcher image uploaded to M5Burner) and
appstore/publish.py (apps published to a store) so that local usernames,
home directory paths (common in Arduino __FILE__ assertions), .env values,
or private keys do not end up in published binaries.
Python 3.10 or later, standard library only.
"""

import os
import re
from pathlib import Path

MIN_SECRET = 6  # shorter .env values are too noisy to search for in binaries
# .env settings and values that say nothing personal and do occur in clean images: the path of
# the public keys (menu/scripts/env_config.py names the default one in the header it writes),
# and addresses that are the same on every machine.
PUBLIC_SETTINGS = {"APPSTORE_PUBLIC_KEYS"}
PUBLIC_VALUES = {"0.0.0.0", "127.0.0.1", "localhost"}

# Generic home-directory path patterns across macOS, Linux and Windows.
# Negative lookbehind avoids matching URL paths like "https://example.com/home/page".
HOME_PATH_PATTERNS = (
    ("home path (/Users/...)", re.compile(rb"(?<![A-Za-z0-9.:_-])/Users/[^\x00\r\n/\\]{1,64}(?:/|\\)")),
    ("home path (/home/...)", re.compile(rb"(?<![A-Za-z0-9.:_-])/home/[^\x00\r\n/\\]{1,64}(?:/|\\)")),
    ("home path (Windows Users)", re.compile(rb"[A-Za-z]:[\\/]Users[\\/][^\x00\r\n/\\]{1,64}[\\/]")),
)

# High-specificity secret signatures.
# Private key PEM requires a newline + base64 body so mbedtls's own null-terminated
# parser strings ("-----BEGIN RSA PRIVATE KEY-----\0") do not false-positive.
SECRET_PATTERNS = (
    ("private key PEM", re.compile(rb"-----BEGIN [A-Z0-9 ]*PRIVATE KEY-----\r?\n[A-Za-z0-9+/=\r\n]{24,}")),
    ("Anthropic API key", re.compile(rb"sk-ant-[A-Za-z0-9_-]{12,}")),
    ("OpenAI API key", re.compile(rb"sk-proj-[A-Za-z0-9_-]{12,}")),
    ("GitHub token", re.compile(rb"(?:ghp_[A-Za-z0-9]{20,}|github_pat_[A-Za-z0-9_]{20,})")),
    ("Tailscale key", re.compile(rb"tskey-[A-Za-z0-9_-]{12,}")),
)


def env_values(path: Path | None, min_len: int = MIN_SECRET) -> dict[str, str]:
    """The KEY=VALUE pairs of a .env file to search for: no comments, short values, or
    settings that are not personal."""
    values: dict[str, str] = {}
    if path is None or not path.is_file():
        return values
    for line in path.read_text(encoding="utf-8", errors="replace").splitlines():
        if "=" in line and not line.lstrip().startswith("#"):
            k, v = line.split("=", 1)
            v = v.strip()
            if len(v) >= 2 and v[0] == v[-1] and v[0] in "\"'":
                v = v[1:-1]
            k = k.strip()
            if len(v) >= min_len and k not in PUBLIC_SETTINGS and v not in PUBLIC_VALUES:
                values[k] = v
    return values


def _home_literals() -> list[bytes]:
    candidates: list[str] = []
    try:
        home = Path.home()
        candidates.append(str(home))
        real = os.path.realpath(home)
        if real != str(home):
            candidates.append(real)
    except RuntimeError:
        pass
    out: list[bytes] = []
    seen: set[bytes] = set()
    for p in candidates:
        p = p.rstrip("/\\")
        if len(p) < MIN_SECRET:
            continue
        for variant in (p, p.replace("\\", "/"), p.replace("/", "\\")):
            b = variant.encode("utf-8", errors="ignore")
            if b and b not in seen:
                seen.add(b)
                out.append(b)
    return out


def scan_bytes(
    data: bytes,
    *,
    env_file: Path | None = None,
    env_files: list[Path] | None = None,
    public_url: str = "",
    check_home: bool = True,
    check_secrets: bool = True,
) -> list[str]:
    """Returns human-readable findings (never raw secret values) found in `data`. `public_url`
    belongs in `data`, so a .env value that is the same URL is not a finding."""
    findings: list[str] = []

    files: list[Path] = []
    seen_files: set[Path] = set()
    for p in ([env_file] if env_file is not None else []) + list(env_files or []):
        try:
            key = p.resolve()
        except OSError:
            key = p
        if key not in seen_files:
            seen_files.add(key)
            files.append(p)

    found_env: set[str] = set()
    for path in files:
        for k, v in env_values(path).items():
            if public_url and v.rstrip("/") == public_url.rstrip("/"):
                continue
            if v.encode("utf-8") in data:
                found_env.add(k)
    for k in sorted(found_env):
        findings.append(f".env:{k}")

    if check_home:
        matched_generic = False
        for label, pattern in HOME_PATH_PATTERNS:
            hits = pattern.findall(data)
            if hits:
                matched_generic = True
                findings.append(f"{label} (x{len(hits)})" if len(hits) > 1 else label)
        if not matched_generic:
            for literal in _home_literals():
                count = data.count(literal)
                if count:
                    findings.append(f"home path ($HOME x{count})" if count > 1 else "home path ($HOME)")
                    break

    if check_secrets:
        for label, pattern in SECRET_PATTERNS:
            hits = pattern.findall(data)
            if hits:
                findings.append(f"{label} (x{len(hits)})" if len(hits) > 1 else label)

    return findings
