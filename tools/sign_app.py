"""Sign an official cydOS Lua app (ECDSA P-256 / SHA-256).

Usage:
    python tools/sign_app.py app.lua [more.lua ...] [--key PATH] [--verify]

The private key defaults to %USERPROFILE%/Documents/cydos-signing/app_signing_key.pem
(or $CYDOS_SIGNING_KEY). Never commit it: anyone holding it can mark apps as official.

Signing removes any existing "-- @signature:" line, hashes the remaining bytes exactly as
they are, and appends "-- @signature: <base64 DER>" as the last line. Sign the final file
you ship (after minifying): any later edit invalidates the signature, and the device then
runs the app sandboxed again.
"""
import argparse, base64, os, sys
from pathlib import Path

from cryptography.exceptions import InvalidSignature
from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import ec

PREFIX = b"-- @signature:"
DEFAULT_KEY = Path(os.environ.get("CYDOS_SIGNING_KEY",
                   Path.home() / "Documents" / "cydos-signing" / "app_signing_key.pem"))


def split_signed(data: bytes):
    """Return (canonical bytes without signature lines, list of signature values)."""
    body, sigs = [], []
    # split on "\n" only (the firmware does the same; splitlines() would also split on \r etc.)
    parts = data.split(b"\n")
    lines = [p + b"\n" for p in parts[:-1]] + ([parts[-1]] if parts[-1] else [])
    for line in lines:
        if line.startswith(PREFIX):
            sigs.append(line[len(PREFIX):].strip())
        else:
            body.append(line)
    return b"".join(body), sigs


def sign(path: Path, key):
    data = path.read_bytes()
    body, _ = split_signed(data)
    sig = key.sign(body, ec.ECDSA(hashes.SHA256()))
    nl = b"\r\n" if b"\r\n" in body else b"\n"
    if body and not body.endswith(b"\n"):
        body += nl
    path.write_bytes(body + PREFIX + b" " + base64.b64encode(sig) + nl)
    print(f"signed   {path}")


def verify(path: Path, pub) -> bool:
    body, sigs = split_signed(path.read_bytes())
    if len(sigs) != 1:
        print(f"UNSIGNED {path}" if not sigs else f"INVALID  {path} (multiple signature lines)")
        return False
    try:
        pub.verify(base64.b64decode(sigs[0]), body, ec.ECDSA(hashes.SHA256()))
        print(f"valid    {path}")
        return True
    except (InvalidSignature, ValueError):
        print(f"INVALID  {path}")
        return False


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("files", nargs="+", type=Path)
    ap.add_argument("--key", type=Path, default=DEFAULT_KEY)
    ap.add_argument("--verify", action="store_true", help="only check signatures")
    args = ap.parse_args()

    key = serialization.load_pem_private_key(args.key.read_bytes(), password=None)
    ok = True
    for f in args.files:
        if not args.verify:
            sign(f, key)
        ok &= verify(f, key.public_key())
    sys.exit(0 if ok else 1)


if __name__ == "__main__":
    main()
