#!/usr/bin/env python3
"""Upload the offline voice pack (MP3 + JSON) to an S3 base station over HTTP PUT."""

import argparse
import http.client
import json
import sys
from pathlib import Path
from urllib.parse import urlparse


def _default_pack_dir() -> Path:
    repo = Path(__file__).resolve().parents[2]
    return repo / "firmware" / "webui-dev" / "voice-pack"


def _connect(base_url: str, timeout: float) -> tuple[http.client.HTTPConnection, str]:
    url = base_url if "://" in base_url else f"http://{base_url}"
    parsed = urlparse(url)
    if parsed.scheme not in ("http", "https") or not parsed.hostname:
        raise ValueError(f"invalid host URL: {base_url}")
    conn_cls = http.client.HTTPSConnection if parsed.scheme == "https" else http.client.HTTPConnection
    conn = conn_cls(parsed.hostname, parsed.port, timeout=timeout)
    prefix = parsed.path.rstrip("/")
    return conn, prefix


def _request(
    base_url: str,
    method: str,
    path: str,
    body: bytes | None = None,
    headers: dict[str, str] | None = None,
    timeout: float = 30.0,
) -> tuple[int, dict[str, str], bytes]:
    conn, prefix = _connect(base_url, timeout)
    try:
        req_headers = dict(headers or {})
        if body is not None:
            req_headers["Content-Length"] = str(len(body))
        conn.request(method, f"{prefix}{path}", body=body, headers=req_headers)
        resp = conn.getresponse()
        data = resp.read()
        resp_headers = {k.lower(): v for k, v in resp.getheaders()}
        return resp.status, resp_headers, data
    finally:
        conn.close()


def _upload_and_verify(base_url: str, path: str, file_path: Path, content_type: str, timeout: float) -> None:
    payload = file_path.read_bytes()
    if not payload:
        raise RuntimeError(f"{file_path} is empty")

    print(f"PUT {path} ({len(payload)} B) from {file_path} ...", flush=True)
    status, _, body = _request(
        base_url,
        "PUT",
        path,
        body=payload,
        headers={"Content-Type": content_type},
        timeout=timeout,
    )
    if status != 200:
        raise RuntimeError(f"PUT {path} failed with HTTP {status}: {body.decode('utf-8', 'replace')}")
    try:
        reply = json.loads(body.decode("utf-8"))
    except (UnicodeDecodeError, json.JSONDecodeError) as exc:
        raise RuntimeError(f"PUT {path} returned non-JSON body: {body!r}") from exc
    if not reply.get("ok") or reply.get("bytes") != len(payload):
        raise RuntimeError(f"PUT {path} unexpected reply: {reply}")

    status, headers, got = _request(base_url, "GET", path, timeout=timeout)
    if status != 200:
        raise RuntimeError(f"GET {path} verification failed with HTTP {status}")
    if len(got) != len(payload) or got != payload:
        raise RuntimeError(f"GET {path} mismatch: expected {len(payload)} B, got {len(got)} B")
    etag = headers.get("etag")
    if not etag:
        raise RuntimeError(f"GET {path} missing ETag header")

    status304, _, _ = _request(base_url, "GET", path, headers={"If-None-Match": etag}, timeout=timeout)
    if status304 != 304:
        raise RuntimeError(f"GET {path} with If-None-Match={etag} returned HTTP {status304}, expected 304")

    print(f"  OK: {len(got)} B verified, ETag={etag}, 304 confirmed", flush=True)


def main(argv: list[str] | None = None) -> int:
    pack_dir = _default_pack_dir()
    parser = argparse.ArgumentParser(description="Upload offline voice pack to the S3 base station.")
    parser.add_argument("--host", default="http://192.168.7.1", help="Base station URL (default: http://192.168.7.1)")
    parser.add_argument("--voice", choices=("no", "sv", "en"), default="no", help="Which voice (default: no)")
    parser.add_argument("--mp3", type=Path, help="Path to another voice pack MP3")
    parser.add_argument("--json", dest="manifest", type=Path, help="Path to its JSON")
    parser.add_argument("--timeout", type=float, default=30.0, help="HTTP request timeout in seconds")
    args = parser.parse_args(argv)
    mp3 = args.mp3 or pack_dir / f"voice_{args.voice}.mp3"
    manifest = args.manifest or pack_dir / f"voice_{args.voice}.json"

    try:
        _upload_and_verify(args.host, "/voice/pack.mp3", mp3, "audio/mpeg", args.timeout)
        _upload_and_verify(args.host, "/voice/pack.json", manifest, "application/json", args.timeout)
    except Exception as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
