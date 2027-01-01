#!/usr/bin/env python3
"""
mail_sync.py - Local inbox sync agent for the Cloudflare zero-knowledge
email Worker (cloudflare/README.md).

Pull mode (recommended): polls the Worker's authenticated API, downloads
each encrypted .eml.enc blob from the R2 edge buffer, decrypts it locally
with this machine's private keys (ML-KEM-768 and X25519 together, HKDF-SHA-256,
AES-256-GCM: EML1 envelope suite 0x02; 0x01, without ML-KEM, is still read), writes the raw RFC 5322 message atomically into
a local Maildir (tmp/ -> new/), and only then sends DELETE /ack.

Security rules honored:
  * Atomic local write + fsync BEFORE ack (power loss => safe re-download,
    recognised by its SHA-256).
  * Private key never leaves this machine; Cloudflare stores only opaque
    ciphertext (zero-knowledge layer on top of R2's own encryption).
  * Hard attachment cap on downloaded blobs.
  * Nothing is fetched while FrontDesk is disconnected (Ctrl+X there).

Usage:
  python tools/mail_sync.py self-test              # offline round-trip test
  python tools/mail_sync.py --key inbox_private.pem keygen   # once: new keys
  python tools/mail_sync.py --worker-url URL --token TOKEN \
      --key inbox_private.pem --maildir ~/Mail/inbox pull

Config can also come from env: FD_WORKER_URL, FD_SYNC_TOKEN,
FD_INBOX_KEY (path), FD_MAILDIR.
"""
from __future__ import annotations

import argparse
import base64
import hashlib
import json
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import time
import urllib.parse
import urllib.request
from pathlib import Path

from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric.mlkem import MLKEM768PrivateKey
from cryptography.hazmat.primitives.asymmetric.x25519 import (
    X25519PrivateKey,
    X25519PublicKey,
)
from cryptography.hazmat.primitives.ciphers.aead import AESGCM
from cryptography.hazmat.primitives.kdf.hkdf import HKDF

MAGIC = b"EML1"
SUITE_X25519 = 0x01  # what the Worker wrote until December 2026
SUITE_HYBRID = 0x02
HEADER_LEN = 72
KEM_LEN = 1088  # the ML-KEM-768 ciphertext behind the header, suite 2 only
MAX_EMAIL_BYTES = 25 * 1024 * 1024  # same cap as the Worker
HKDF_INFO_PREFIX = b"cf-email-r2-v1"
RAW = (serialization.Encoding.Raw, serialization.PublicFormat.Raw)

# (X25519 key, ML-KEM-768 key or None in a key file from before)
Keys = tuple[X25519PrivateKey, "MLKEM768PrivateKey | None"]


# --------------------------------------------------------------------------
# Envelope codec (mirrors cloudflare/worker.js encryptEmailEnvelope exactly)
# --------------------------------------------------------------------------

def load_private_keys(pem_path: str | Path) -> Keys:
    data = Path(pem_path).read_bytes()
    x = kem = None
    for pem in re.findall(rb"-----BEGIN [^-]+-----.*?-----END [^-]+-----", data, re.S):
        key = serialization.load_pem_private_key(pem, password=None)
        if isinstance(key, X25519PrivateKey):
            x = key
        elif isinstance(key, MLKEM768PrivateKey):
            kem = key
    if x is None:
        raise ValueError(f"no X25519 key in {pem_path}")
    return x, kem


def keygen(pem_path: str | Path) -> Keys:
    """Adds what is missing: mail for an X25519 key from before stays readable."""
    path = Path(pem_path)
    old = path.read_bytes() if path.exists() else b""
    x, kem = load_private_keys(path) if old else (None, None)
    pem = (serialization.Encoding.PEM, serialization.PrivateFormat.PKCS8, serialization.NoEncryption())
    new = b""
    if x is None:
        x = X25519PrivateKey.generate()
        new += x.private_bytes(*pem)
    if kem is None:
        kem = MLKEM768PrivateKey.generate()
        new += kem.private_bytes(*pem)
    if new:
        tmp = path.with_name(path.name + ".new")
        tmp.unlink(missing_ok=True)
        with open(os.open(tmp, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600), "wb") as f:
            f.write(old + (b"" if not old or old.endswith(b"\n") else b"\n") + new)
            f.flush()
            os.fsync(f.fileno())
        os.replace(tmp, path)
    return x, kem


def public_bytes(keys: Keys, suite: int = SUITE_HYBRID) -> bytes:
    x, kem = keys
    return x.public_key().public_bytes(*RAW) + (kem.public_key().public_bytes(*RAW) if suite == SUITE_HYBRID else b"")


def message_key(secret: bytes, header: bytes, recipient_pub: bytes, kem_ct: bytes) -> bytes:
    about = hashlib.sha256(recipient_pub + kem_ct).digest() if kem_ct else recipient_pub
    return HKDF(algorithm=hashes.SHA256(), length=32, salt=header[44:60],
                info=HKDF_INFO_PREFIX + header[:44] + about).derive(secret)


def decrypt_envelope(blob: bytes, keys: Keys) -> tuple[dict, bytes]:
    """Decrypt one EML1 blob -> (metadata dict, raw RFC 5322 bytes)."""
    if len(blob) < HEADER_LEN + 16:
        raise ValueError("blob too short")
    if blob[0:4] != MAGIC:
        raise ValueError("bad magic")
    suite = blob[4]
    if suite not in (SUITE_X25519, SUITE_HYBRID):
        raise ValueError(f"unsupported suite 0x{suite:02x}")
    x, kem = keys
    if suite == SUITE_HYBRID and kem is None:
        raise ValueError("the key file has no ML-KEM key: it is not the one the Worker uses")
    front = HEADER_LEN + (KEM_LEN if suite == SUITE_HYBRID else 0)
    if len(blob) < front + 16:
        raise ValueError("blob too short")
    header, kem_ct = blob[:HEADER_LEN], blob[HEADER_LEN:front]
    recipient_pub = public_bytes(keys, suite)
    if header[8:12] != hashlib.sha256(recipient_pub).digest()[:4]:
        raise ValueError("key_id mismatch (rotated key?)")

    secret = x.exchange(X25519PublicKey.from_public_bytes(header[12:44]))
    if suite == SUITE_HYBRID:
        secret = kem.decapsulate(kem_ct) + secret
    master = message_key(secret, header, recipient_pub, kem_ct)
    plaintext = AESGCM(master).decrypt(header[60:72], blob[front:], blob[:front])

    meta_len = struct.unpack("<I", plaintext[:4])[0]
    meta = json.loads(plaintext[4:4 + meta_len].decode("utf-8"))
    raw = plaintext[4 + meta_len:]
    if len(raw) > MAX_EMAIL_BYTES:
        raise ValueError("message exceeds size cap")
    return meta, raw


def encrypt_envelope_for_test(raw_eml: bytes, meta: dict, keys: Keys, suite: int) -> bytes:
    """The Worker's side again, for the self-test only."""
    recipient_pub = public_bytes(keys, suite)
    eph = X25519PrivateKey.generate()
    secret, kem_ct = eph.exchange(keys[0].public_key()), b""
    if suite == SUITE_HYBRID:
        shared, kem_ct = keys[1].public_key().encapsulate()
        secret = shared + secret
    header = (MAGIC + bytes([suite, 0, 0, 0]) + hashlib.sha256(recipient_pub).digest()[:4] +
              eph.public_key().public_bytes(*RAW) + os.urandom(16) + os.urandom(12))
    meta_bytes = json.dumps(meta).encode("utf-8")
    plaintext = struct.pack("<I", len(meta_bytes)) + meta_bytes + raw_eml
    master = message_key(secret, header, recipient_pub, kem_ct)
    return header + kem_ct + AESGCM(master).encrypt(header[60:72], plaintext, header + kem_ct)


# The real worker.js in Node, with a mail and a bucket made of nothing.
NODE = """
import(process.argv[1]).then(async ({ default: worker }) => {
  const mail = await new Response(process.stdin).arrayBuffer();
  await worker.email(
    { headers: new Headers({ subject: "Appointment request" }), raw: mail, from: "a@example.com", to: "b@example.com",
      setReject: (why) => { throw new Error(why); } },
    { RECIPIENT_PUBLIC_KEY_B64: process.argv[2],
      INBOX_BUCKET: { put: async (key, blob) => { process.stdout.write(Buffer.from(blob)); } } }, {});
}).catch((e) => { console.error(e); process.exit(1); });
"""


def worker_envelope(raw_eml: bytes, keys: Keys) -> bytes | None:
    """What worker.js makes of a mail; None without Node 24.7 or later."""
    node = shutil.which("node")
    if not node or subprocess.run([node, "-e", "process.exit(crypto.subtle.encapsulateBits ? 0 : 1)"],
                                  capture_output=True).returncode:
        return None
    url = (Path(__file__).resolve().parent.parent / "cloudflare" / "worker.js").as_uri()
    r = subprocess.run([node, "--no-warnings", "-e", NODE, url, base64.b64encode(public_bytes(keys)).decode()],
                       input=raw_eml, capture_output=True)
    if r.returncode:
        raise RuntimeError(r.stderr.decode())
    return r.stdout


# --------------------------------------------------------------------------
# Maildir writer (atomic tmp -> new, the same mail only once)
# --------------------------------------------------------------------------

def write_maildir(maildir: Path, raw: bytes, meta: dict) -> Path | None:
    same = hashlib.sha256(raw).hexdigest()  # of the whole mail: anybody can send one with a known Message-ID
    dedupe = maildir / "new" / f".dedupe-{same[:32]}"
    if dedupe.exists():
        return None  # already ingested
    cur = int(time.time())
    fname = f"{cur}.fdsync.{os.getpid()}.{same[:8]}"
    tmp_dir = maildir / "tmp"
    new_dir = maildir / "new"
    tmp_dir.mkdir(parents=True, exist_ok=True)
    new_dir.mkdir(parents=True, exist_ok=True)
    tmp_path = tmp_dir / fname
    tmp_path.write_bytes(raw)
    with open(tmp_path, "rb+") as f:
        f.flush()
        os.fsync(f.fileno())
    tmp_path.rename(new_dir / fname)
    dedupe.touch()
    return new_dir / fname


# --------------------------------------------------------------------------
# Worker API client (pull mode)
# --------------------------------------------------------------------------

def api(url: str, token: str, method: str, path: str) -> tuple[int, bytes]:
    req = urllib.request.Request(
        url.rstrip("/") + path,
        method=method,
        headers={"Authorization": f"Bearer {token}"},
    )
    with urllib.request.urlopen(req, timeout=30) as resp:
        return resp.status, resp.read()


def disconnected() -> bool:
    """FrontDesk's switch, Ctrl+X: a file beside the clinic's database."""
    home = Path.home()
    places = [os.environ.get("FD_OFFLINE"),
              Path(os.environ.get("LOCALAPPDATA", home)) / "fd-unified/frontdesk.db.offline",
              Path(os.environ.get("XDG_DATA_HOME", home / ".local/share")) / "frontdesk/frontdesk.db.offline",
              home / "Library/Application Support/FrontDesk/frontdesk.db.offline"]
    return any(p and Path(p).exists() for p in places)


def pull_once(worker_url: str, token: str, keys: Keys,
              maildir: Path) -> int:
    if not worker_url.startswith("https://"):
        raise RuntimeError("the worker's address must be https://")
    items, cursor = [], ""
    while True:  # 50 at a time: those that cannot be read stay, and must not hide the others
        status, body = api(worker_url, token, "GET", "/list" + (f"?cursor={urllib.parse.quote(cursor, safe='')}" if cursor else ""))
        if status != 200:
            raise RuntimeError(f"/list -> {status}")
        page = json.loads(body)
        items += page.get("items", [])
        cursor = page.get("cursor")
        if not cursor:
            break
    ingested = 0
    for item in items:
        if disconnected():
            break
        key = item["key"]
        if item.get("size", 0) > MAX_EMAIL_BYTES:
            print(f"skip oversized {key}")
            continue
        _, blob = api(worker_url, token, "GET", f"/raw?key={key}")
        try:
            meta, raw = decrypt_envelope(blob, keys)
        except Exception as exc:  # noqa: BLE001
            print(f"decrypt failed for {key}: {exc}")
            continue  # do NOT ack; retry later
        path = write_maildir(maildir, raw, meta)
        # Atomic-write-before-ack: fsync done inside write_maildir. One that is here already is
        # acknowledged too, or 50 of them would fill /list for good and hide all newer mail.
        api(worker_url, token, "DELETE", f"/ack?key={key}")
        if path:
            ingested += 1
            print(f"ingested {key} -> {path} ({meta.get('subject', '')!r})")  # !r: no control characters of a stranger
    return ingested


# --------------------------------------------------------------------------
# Self test: full encrypt -> decrypt -> maildir round-trip, offline.
# --------------------------------------------------------------------------

def self_test() -> int:
    sample = (
        b"From: patient@example.com\r\n"
        b"To: appointments@yourdomain.com\r\n"
        b"Subject: Appointment request\r\n"
        b"Message-ID: <test-001@example.com>\r\n"
        b"\r\n"
        b"I would like to book a cleaning next week.\r\n"
    )
    meta = {
        "from": "patient@example.com",
        "to": "appointments@yourdomain.com",
        "subject": "Appointment request",
        "receivedAt": "2026-12-13T00:00:00Z",
    }
    with tempfile.TemporaryDirectory() as td:  # a key file from before gets the second key, and keeps the first
        path = Path(td) / "k.pem"
        x = X25519PrivateKey.generate()
        path.write_bytes(x.private_bytes(serialization.Encoding.PEM, serialization.PrivateFormat.PKCS8,
                                         serialization.NoEncryption()))
        old = load_private_keys(path)
        keys = keygen(path)
        again = keygen(path)
        assert old[1] is None and keys[1] is not None, "keygen"
        assert public_bytes(keys) == public_bytes(again) == public_bytes(load_private_keys(path)), "keygen twice"
        assert public_bytes(old, SUITE_X25519) == public_bytes(keys, SUITE_X25519), "the old key is gone"
    other = X25519PrivateKey.generate(), MLKEM768PrivateKey.generate()

    blobs = {"suite 1": encrypt_envelope_for_test(sample, meta, keys, SUITE_X25519),
             "suite 2": encrypt_envelope_for_test(sample, meta, keys, SUITE_HYBRID),
             "worker.js": worker_envelope(sample, keys)}
    if blobs["worker.js"] is None:
        print("worker.js NOT CHECKED: that needs Node 24.7 or later")
        del blobs["worker.js"]
    for name, blob in blobs.items():
        out_meta, out_raw = decrypt_envelope(blob, keys)
        assert out_raw == sample and out_meta["subject"] == "Appointment request", f"{name}: round trip"
        assert b"cleaning" not in blob and b"Appointment" not in blob, f"{name}: readable"
        assert name == "suite 1" or blob[4] == SUITE_HYBRID, f"{name}: not quantum-safe"
        # a changed byte anywhere: suite, header, ML-KEM ciphertext, content
        for at in (4, 9, 20, 50, 65, HEADER_LEN + 5, len(blob) - 1):
            bad = bytearray(blob)
            bad[at] ^= 0x03
            try:
                decrypt_envelope(bytes(bad), keys)
            except Exception:  # noqa: BLE001
                continue
            raise AssertionError(f"{name}: a changed byte {at} went unnoticed")
        # both halves count: another key for either of them opens nothing
        for wrong in (other, (keys[0], other[1]), (other[0], keys[1])):
            if name == "suite 1" and wrong[0] is keys[0]:
                continue
            try:
                decrypt_envelope(blob, wrong)
            except Exception:  # noqa: BLE001
                continue
            raise AssertionError(f"{name}: a wrong key opened it")

    # Maildir writer + dedupe.
    with tempfile.TemporaryDirectory() as td:
        md = Path(td) / "inbox"
        p1 = write_maildir(md, sample, meta)
        p2 = write_maildir(md, sample, meta)  # the same once more
        assert p1 is not None and p2 is None, "dedupe failed"
        p3 = write_maildir(md, sample + b"Other words\r\n", meta)  # a stranger who knows the Message-ID
        assert p3 is not None, "another mail with the same Message-ID was dropped"
        assert (md / "new" / p1.name).read_bytes() == sample

    # A mailbox of two pages: a mail that is here already is acknowledged, one that cannot be read is not.
    global api
    real, blob = api, blobs["suite 2"]
    box = {"pending/a.eml.enc": blob, "pending/b.eml.enc": blob, "pending/c.eml.enc": b"damaged" * 20,
           "pending/d.eml.enc": encrypt_envelope_for_test(sample + b"Second page\r\n", meta, keys, SUITE_HYBRID)}

    def fake(_url: str, _token: str, method: str, path: str) -> tuple[int, bytes]:
        if path.startswith("/list"):
            names = sorted(box)
            part = names[3:] if "cursor=" in path else names[:3]
            return 200, json.dumps({"items": [{"key": k, "size": 1} for k in part],
                                    "cursor": "" if "cursor=" in path else "x"}).encode()
        name = path.split("key=")[1]
        return (200, box[name]) if method == "GET" else (200, box.pop(name)[:0])

    try:
        api = fake
        with tempfile.TemporaryDirectory() as td:
            assert pull_once("https://x", "t", keys, Path(td)) == 2 or disconnected(), "two different mails"
            assert list(box) == ["pending/c.eml.enc"] or disconnected(), "what stays in the mailbox"
    finally:
        api = real

    print("mail_sync self-test: ALL PASS")
    return 0


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("command", choices=["self-test", "keygen", "pull"])
    ap.add_argument("--worker-url", default=os.environ.get("FD_WORKER_URL"))
    ap.add_argument("--token", default=os.environ.get("FD_SYNC_TOKEN"))
    ap.add_argument("--key", default=os.environ.get("FD_INBOX_KEY",
                                                    "inbox_private.pem"))
    ap.add_argument("--maildir", default=os.environ.get("FD_MAILDIR",
                                                        str(Path.home() / "Mail" / "inbox")))
    ap.add_argument("--db", help="the clinic's database, if it is not in its usual place: Ctrl+X there counts here too")
    ap.add_argument("--interval", type=int, default=60,
                    help="poll interval seconds for pull mode")
    args = ap.parse_args()
    if args.db:
        os.environ["FD_OFFLINE"] = args.db + ".offline"

    if args.command == "self-test":
        return self_test()

    if args.command == "keygen":
        keys = keygen(args.key)
        print(f"private keys: {args.key} (keep a copy elsewhere: without it nobody can read the mail)\n"
              f"public key, store as RECIPIENT_PUBLIC_KEY_B64:\n{base64.b64encode(public_bytes(keys)).decode()}")
        return 0

    if not args.worker_url or not args.token:
        ap.error("pull mode needs --worker-url and --token")
    keys = load_private_keys(args.key)
    if keys[1] is None:
        print("this key file is not quantum-safe yet: run keygen, then give the Worker the new public key")
    while True:
        try:
            n = 0 if disconnected() else pull_once(args.worker_url, args.token, keys, Path(args.maildir))
            if n:
                print(f"ingested {n} message(s)")
        except Exception as exc:  # noqa: BLE001
            print(f"pull error (will retry): {exc}")
        time.sleep(args.interval)


if __name__ == "__main__":
    sys.exit(main())
