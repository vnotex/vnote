#!/usr/bin/env python3
"""Exercise the deployed vnote-cli headlessly, without a desktop or user profile."""

import argparse
from http.server import BaseHTTPRequestHandler, HTTPServer
import json
import os
from pathlib import Path
import secrets
import subprocess
import tempfile
import threading


def environment(home, library_dir):
    # Start empty: no developer Qt, loader paths, API credentials, proxies or display.
    env = dict.fromkeys(("HOME", "CFFIXED_USER_HOME", "USERPROFILE", "APPDATA", "LOCALAPPDATA",
                         "XDG_CONFIG_HOME", "XDG_DATA_HOME", "XDG_CACHE_HOME", "XDG_RUNTIME_DIR",
                         "TMPDIR", "TEMP", "TMP"), home)
    if os.name == "nt":
        root = os.environ["SystemRoot"]
        env.update(SystemRoot=root, WINDIR=root, PATH=os.path.join(root, "System32"))
    else:
        env["PATH"] = "/usr/bin:/bin"
    if library_dir:
        env["LD_LIBRARY_PATH"] = str(library_dir.resolve(strict=True))
    env["QT_QPA_PLATFORM"] = "vnote-no-gui"
    env["QTWEBENGINEPROCESS_PATH"] = os.path.join(home, "no-webengine")
    return env


def run(cli, env, command, expected=0, payload=b""):
    child = subprocess.run([str(cli), command], cwd=env["HOME"], env=env, input=payload,
                           capture_output=True, timeout=20)
    # Never echo child output, even on error.
    token = env.get("VNOTE_API_TOKEN")
    if token and any(token.split(".")[1].encode() in stream
                     for stream in (child.stdout, child.stderr)):
        raise SystemExit("CLI exposed the client secret")
    if child.returncode != expected:
        raise SystemExit(f"{command}: expected exit {expected}, got {child.returncode}")
    if any(marker in child.stderr.lower() for marker in (b"qt.qpa", b"webengine")):
        raise SystemExit(f"{command}: unexpected GUI or WebEngine diagnostics")
    return child.stdout


def rpc(cli, env, request_id, expected):
    request = {"version": 1, "id": request_id, "method": "info", "params": {}}
    raw = run(cli, env, "rpc", expected, json.dumps(request).encode())
    if len(raw) > 1048576 or not raw.endswith(b"\n"):
        raise SystemExit("rpc: invalid response framing")
    reply = json.loads(raw.decode("utf-8"))
    if (not isinstance(reply, dict) or reply.get("version") != 1 or
            reply.get("id") != request_id or reply.get("ok") is not (expected == 0)):
        raise SystemExit("rpc: invalid or uncorrelated response")
    return reply


def smoke_rpc(cli, env):
    token = secrets.token_hex(16) + "." + secrets.token_urlsafe(32)
    info = {
        "apiVersion": "1", "instanceId": secrets.token_hex(16), "capabilities": ["savedContent"],
        "limits": {"requestBodyBytes": 1048576, "listItems": 200, "searchItems": 50,
                   "contentBytes": 1048576, "backendDeadlineSeconds": 30, "activeOperations": 16,
                   "activeOperationsPerToken": 4, "retainedOperations": 256,
                   "operationRetentionSeconds": 900, "activeAndQueuedSearches": 3},
    }
    contacts = []

    class Discovery(BaseHTTPRequestHandler):
        timeout = 3

        def log_message(self, format, *args):
            # Do not log request details, including a token accidentally sent in the URL.
            pass

        def do_GET(self):
            authorized = (self.path == "/api/v1/info" and
                          self.headers.get_all("Authorization") == ["Bearer " + token])
            contacts.append(authorized)
            if not authorized:
                self.send_error(403)
                return
            body = json.dumps(info).encode()
            self.send_response(200)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)

    with HTTPServer(("127.0.0.1", 0), Discovery) as server:
        env["VNOTE_API_URL"] = f"http://127.0.0.1:{server.server_port}/api/v1"
        worker = threading.Thread(target=server.serve_forever, args=(0.05,), daemon=True)
        worker.start()
        try:
            denied = rpc(cli, env, "missing-token", 3)
            if (denied.get("error", {}).get("code") != "invalid_token" or
                    "data" in denied or contacts):
                raise SystemExit("rpc: missing token did not fail before discovery")
            reply = rpc(cli, dict(env, VNOTE_API_TOKEN=token), 9007199254740991, 0)
            if (contacts != [True] or reply.get("backend") != "http" or
                    reply.get("data") != info or "error" in reply):
                raise SystemExit("rpc: authenticated HTTP discovery failed")
        finally:
            server.shutdown()
            worker.join()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cli", type=Path, required=True, help="Path to the packaged vnote-cli")
    parser.add_argument("--library-dir", type=Path, help="Extracted AppDir/usr/lib on Linux")
    args = parser.parse_args()
    cli = args.cli.resolve(strict=True)
    with tempfile.TemporaryDirectory(prefix="vnote-cli-package-") as home:
        env = environment(home, args.library_dir)
        if b"--auth" not in run(cli, env, "--help"):
            raise SystemExit("Missing CLI help")
        if b"." not in run(cli, env, "--version"):
            raise SystemExit("Missing CLI version")
        smoke_rpc(cli, env)
    print("PASS: packaged vnote-cli headless help, version and authenticated HTTP RPC")


if __name__ == "__main__":
    main()
