"""The store's public keys (appstore/store_keys.pem) and their ids.

A key's id is the SHA-256 (64 hex digits) of its DER SubjectPublicKeyInfo, which is the
base64 body of its PEM block. The menu build (menu/scripts/env_config.py) compiles each
key with its id, and catalog.json names revoked keys by id
(docs/spec/app-manager.md, Revoking a signing key).

The order of the keys in store_keys.pem matters: a catalog signed with a key can revoke
only keys listed before it. Add new keys at the end and never reorder the file.

No packages and no openssl needed.
"""

import base64
import binascii
import hashlib
import re

PEM_RE = re.compile(r"-----BEGIN PUBLIC KEY-----.+?-----END PUBLIC KEY-----", re.S)
ID_RE = re.compile(r"^[0-9a-f]{64}$")
SHORT = 12  # hex digits of an id shown to people (and used in the watch's NVS keys)


def parse(text: str) -> list[str]:
    """The PEM blocks of public keys in `text`, in order."""
    return [m.strip() for m in PEM_RE.findall(text)]


def key_id(pem: str) -> str:
    """The id of a public key (PEM)."""
    lines = [line.strip() for line in pem.strip().splitlines()]
    body = "".join(line for line in lines if line and not line.startswith("-----"))
    try:
        der = base64.b64decode(body, validate=True)
    except (binascii.Error, ValueError) as e:
        raise ValueError(f"not a PEM public key: {e}") from None
    return hashlib.sha256(der).hexdigest()


def short(kid: str) -> str:
    return kid[:SHORT]
