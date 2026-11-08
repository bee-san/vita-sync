#!/usr/bin/env python3
"""Exercise launch-time history/deck uploads against a local, verifying HTTPS S3 stub.

Usage: python3 tools/test_sync.py build-host/vitasync_host
Only Python's standard library and the openssl command are required.
"""

import argparse
import base64
from collections import Counter
import hashlib
import hmac
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import os
from pathlib import Path
import re
import ssl
import subprocess
import tempfile
import threading
from urllib.parse import unquote, urlsplit


ACCESS_KEY = "integration-key"
SECRET_KEY = "integration-secret"
BUCKET = "test-bucket"
REGION = "test-region-1"
DECK_A = "2026-11-08_110000-2cards.apkg"
DECK_B = "2026-11-08_110001-all-1card-2.apkg"
DECK_C = "2026-11-08_110002-3cards.apkg"


class S3Server(ThreadingHTTPServer):
    daemon_threads = True

    def __init__(self, cert, key):
        super().__init__(("127.0.0.1", 0), S3Handler)
        self.requests = []
        self.objects = {}
        self.fail_paths = set()
        self.errors = []
        context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        context.minimum_version = ssl.TLSVersion.TLSv1_2
        context.maximum_version = ssl.TLSVersion.TLSv1_2
        context.load_cert_chain(cert, key)
        self.socket = context.wrap_socket(self.socket, server_side=True)
        self.thread = threading.Thread(target=self.serve_forever, daemon=True)
        self.thread.start()

    @property
    def endpoint(self):
        return f"localhost:{self.server_port}"

    def close(self):
        self.shutdown()
        self.server_close()
        self.thread.join(timeout=5)


class S3Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, *args):
        pass

    def answer(self, status, body=b"", etag=None):
        self.send_response(status)
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Connection", "close")
        if etag is not None:
            self.send_header("ETag", f'"{etag}"')
        self.end_headers()
        self.wfile.write(body)

    def do_PUT(self):
        body = self.rfile.read(int(self.headers["Content-Length"]))
        decoded_path = unquote(urlsplit(self.path).path)
        self.server.requests.append(decoded_path)
        try:
            self.verify(body)
        except (AssertionError, KeyError, ValueError) as exc:
            self.server.errors.append(f"{self.path}: {exc}")
            self.answer(403, b"<Error><Code>SignatureDoesNotMatch</Code></Error>")
            return
        if decoded_path in self.server.fail_paths:
            self.answer(403, b"<Error><Code>AccessDenied</Code></Error>")
            return
        self.server.objects[decoded_path] = body
        self.answer(200, etag=hashlib.md5(body).hexdigest())

    def verify(self, body):
        payload_hash = hashlib.sha256(body).hexdigest()
        assert self.headers["x-amz-content-sha256"] == payload_hash, "payload SHA-256 mismatch"
        md5 = base64.b64encode(hashlib.md5(body).digest()).decode()
        assert self.headers["Content-MD5"] == md5, "Content-MD5 mismatch"
        auth = self.headers["Authorization"]
        match = re.fullmatch(
            r"AWS4-HMAC-SHA256 Credential=([^/]+)/([^,]+), "
            r"SignedHeaders=([^,]+), Signature=([0-9a-f]{64})", auth
        )
        assert match is not None, "malformed Authorization"
        access, scope, signed, signature = match.groups()
        date, region, service, terminator = scope.split("/")
        assert (access, region, service, terminator) == (ACCESS_KEY, REGION, "s3", "aws4_request")
        amzdate = self.headers["x-amz-date"]
        assert amzdate[:8] == date, "credential date mismatch"
        names = signed.split(";")
        assert names == sorted(names), "canonical headers are not sorted"
        canonical_headers = "".join(f"{name}:{' '.join(self.headers[name].split())}\n" for name in names)
        url = urlsplit(self.path)
        canonical = "\n".join(("PUT", url.path, url.query, canonical_headers, signed, payload_hash))
        string_to_sign = "\n".join(("AWS4-HMAC-SHA256", amzdate, scope,
                                    hashlib.sha256(canonical.encode()).hexdigest()))
        signing_key = ("AWS4" + SECRET_KEY).encode()
        for part in (date, region, service, terminator):
            signing_key = hmac.new(signing_key, part.encode(), hashlib.sha256).digest()
        expected = hmac.new(signing_key, string_to_sign.encode(), hashlib.sha256).hexdigest()
        assert hmac.compare_digest(signature, expected), "AWS SigV4 mismatch"


class Fixture:
    def __init__(self, root, binary, server, cert):
        self.root, self.binary, self.server, self.cert = root, binary, server, cert
        self.data = root / "sync-data"
        self.data.mkdir(parents=True)
        self.source = root / "Rubi data" / "history.csv"
        self.source.parent.mkdir()
        self.decks = self.source.parent / "anki"
        self.decks.mkdir()
        self.key = "vita/rubi history.csv"
        self.prefix = None
        self.configure()

    def configure(self):
        settings = {
            "endpoint": self.server.endpoint,
            "region": REGION,
            "bucket": BUCKET,
            "access_key_id": ACCESS_KEY,
            "secret_access_key": SECRET_KEY,
            "key": self.key,
            "source": self.source,
            "anki_source": self.decks,
            "ca_file": self.cert,
            # An old installation's setting must not reactivate a background loop.
            "background": "on",
            "poll_seconds": 1,
        }
        if self.prefix is not None:
            settings["anki_prefix"] = self.prefix
        (self.data / "config.ini").write_text("".join(f"{key} = {value}\n" for key, value in settings.items()))

    def path(self, name=None, prefix="vita/anki/"):
        return f"/{BUCKET}/" + (prefix + name if name else self.key)

    def run(self, *, force=False, success=True):
        args = [str(self.binary), "--data", str(self.data)]
        if force:
            args.append("--force")
        result = subprocess.run(args, text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                timeout=30, env={k: v for k, v in os.environ.items() if k != "VS_CLOCK_OFFSET"})
        assert (result.returncode == 0) == success, (
            f"Unexpected exit {result.returncode} for {args}:\n{result.stdout}"
        )
        assert not self.server.errors, "\n".join(self.server.errors)
        return result.stdout


def expect_requests(server, start, expected):
    actual = Counter(server.requests[start:])
    assert actual == Counter(expected), f"Expected requests {Counter(expected)}, got {actual}"


def test_uploads(root, binary, server, cert):
    fixture = Fixture(root / "uploads", binary, server, cert)
    fixture.source.write_bytes(b"game,characters\nCLANNAD,123\n")
    deck_a = b"PK\x03\x04" + b"A" * 180_000  # Bigger than the upload streaming buffer.
    deck_b = b"PK\x03\x04one card and media"
    (fixture.decks / DECK_A).write_bytes(deck_a)
    (fixture.decks / DECK_B).write_bytes(deck_b)
    for name in ("other.apkg", "2026-11-08_110003-1card.apkg.tmp", "notes.txt",
                 "2026-11-08_110004-0cards.apkg"):
        (fixture.decks / name).write_bytes(b"must not upload")
    nested = fixture.decks / "2026-11-08_110005-4cards.apkg"
    nested.mkdir()
    (nested / DECK_C).write_bytes(b"nested must not upload")
    linked = fixture.decks / "2026-11-08_110006-5cards.apkg"
    linked.symlink_to(fixture.decks / DECK_A)
    start = len(server.requests)
    fixture.run()
    all_paths = [fixture.path(), fixture.path(DECK_A), fixture.path(DECK_B)]
    expect_requests(server, start, all_paths)
    assert server.objects[fixture.path(DECK_A)] == deck_a
    assert server.objects[fixture.path(DECK_B)] == deck_b
    assert server.objects[fixture.path()] == fixture.source.read_bytes()
    start = len(server.requests)
    fixture.run()
    expect_requests(server, start, [])

    # New stats and one new deck leave previous exports untouched.
    with fixture.source.open("ab") as stream:
        stream.write(b"CLANNAD,456\n")
    (fixture.decks / DECK_C).write_bytes(b"PK\x03\x04new export")
    start = len(server.requests)
    fixture.run()
    expect_requests(server, start, [fixture.path(), fixture.path(DECK_C)])

    # Changing one existing file only uploads that file.
    (fixture.decks / DECK_A).write_bytes(deck_a + b"changed")
    start = len(server.requests)
    fixture.run()
    expect_requests(server, start, [fixture.path(DECK_A)])

    start = len(server.requests)
    fixture.run(force=True)
    expect_requests(server, start, all_paths + [fixture.path(DECK_C)])
    print("uploads, finalized-only discovery, unchanged, changed, force: ok")

    # Moving the remote prefix sends the decks to the new destination without resending history.
    fixture.prefix = "archive/rubi decks/"
    fixture.configure()
    start = len(server.requests)
    fixture.run()
    expect_requests(server, start, [fixture.path(name, fixture.prefix) for name in (DECK_A, DECK_B, DECK_C)])
    print("custom prefix and destination-specific state: ok")
    return fixture


def test_missing_and_partial(root, binary, server, cert):
    fixture = Fixture(root / "missing-history", binary, server, cert)
    (fixture.decks / DECK_A).write_bytes(b"only a deck")
    start = len(server.requests)
    fixture.run()
    expect_requests(server, start, [fixture.path(DECK_A)])

    fixture = Fixture(root / "empty-decks", binary, server, cert)
    fixture.source.write_bytes(b"history without decks\n")
    start = len(server.requests)
    fixture.run()
    expect_requests(server, start, [fixture.path()])
    fixture.decks.rmdir()
    with fixture.source.open("ab") as stream:
        stream.write(b"changed with no deck directory\n")
    start = len(server.requests)
    fixture.run()
    expect_requests(server, start, [fixture.path()])
    print("missing history, empty/missing deck directory: ok")

    fixture = Fixture(root / "partial-failure", binary, server, cert)
    fixture.source.write_bytes(b"history\n")
    (fixture.decks / DECK_A).write_bytes(b"first deck")
    (fixture.decks / DECK_B).write_bytes(b"second deck")
    server.fail_paths.add(fixture.path(DECK_A))
    start = len(server.requests)
    fixture.run(success=False)
    expect_requests(server, start, [fixture.path(), fixture.path(DECK_A), fixture.path(DECK_B)])
    server.fail_paths.clear()
    start = len(server.requests)
    fixture.run()
    expect_requests(server, start, [fixture.path(DECK_A)])
    print("partial failures preserve successes and retry next launch: ok")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("binary", type=Path)
    args = parser.parse_args()
    binary = args.binary.resolve()
    assert binary.is_file(), f"Host executable not found: {binary}"
    with tempfile.TemporaryDirectory(prefix="vita-sync-tests-") as temporary:
        root = Path(temporary)
        cert, key = root / "server.pem", root / "server.key"
        subprocess.run(["openssl", "req", "-x509", "-newkey", "rsa:2048", "-nodes", "-days", "2",
                        "-subj", "/CN=localhost", "-addext", "subjectAltName=DNS:localhost",
                        "-addext", "basicConstraints=critical,CA:TRUE", "-keyout", str(key),
                        "-out", str(cert)], check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        server = S3Server(cert, key)
        second = None
        try:
            fixture = test_uploads(root, binary, server, cert)
            test_missing_and_partial(root, binary, server, cert)
            second = S3Server(cert, key)
            fixture.server = second
            fixture.configure()
            fixture.run()
            expect_requests(second, 0, [fixture.path()] + [fixture.path(name, fixture.prefix)
                                                          for name in (DECK_A, DECK_B, DECK_C)])
            print("endpoint port changes invalidate upload state: ok")
            print("INTEGRATION: ok (HTTPS, SigV4 and payload hashes verified)")
        finally:
            if second is not None:
                second.close()
            server.close()


if __name__ == "__main__":
    main()
