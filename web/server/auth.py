"""Password and session checks for the Grenville playtest. Only Caddy connects."""
import os
import secrets
import sys
from collections import deque
from getpass import getpass
from http.cookies import CookieError, SimpleCookie
from pathlib import Path
from threading import Lock
from time import monotonic
from urllib.parse import parse_qs

from argon2 import PasswordHasher
from argon2.exceptions import VerifyMismatchError
from waitress import serve

ORIGIN = "https://fieldwork.mynetgear.com"
COOKIE = "__Host-grenville"
LIFETIME = 12 * 60 * 60
HASHER = PasswordHasher(time_cost=2, memory_cost=19456, parallelism=1, hash_len=32)


def set_password():
    password = getpass("New playtest password: ")
    if not password or len(password) > 128:
        raise SystemExit("Enter a password of 1 to 128 characters.")
    if password != getpass("Confirm password: "):
        raise SystemExit("Passwords do not match.")
    target = Path("/etc/grenville-auth/password.hash")
    os.umask(0o077)
    tmp = target.with_suffix(".new")
    tmp.write_text(HASHER.hash(password))
    tmp.replace(target)


def session_id(environ):
    cookies = SimpleCookie()
    try:
        cookies.load(environ.get("HTTP_COOKIE", ""))
    except CookieError:
        return ""
    return cookies[COOKIE].value if COOKIE in cookies else ""


class Playtest:
    def __init__(self):
        self.verifier = (Path(os.environ["CREDENTIALS_DIRECTORY"]) / "password.hash").read_text().strip()
        self.page = Path(__file__).with_name("invite.html").read_bytes()
        self.sessions = {}
        self.attempts = deque()
        self.lock = Lock()

    def allow_attempt(self, ip):
        now = monotonic()
        with self.lock:
            while self.attempts and self.attempts[0][0] <= now - 60:
                self.attempts.popleft()
            if len(self.attempts) >= 60 or sum(addr == ip for _, addr in self.attempts) >= 5:
                return False
            self.attempts.append((now, ip))
            return True

    def __call__(self, env, respond):
        method, path = env["REQUEST_METHOD"], env["PATH_INFO"]
        token = session_id(env)

        def reply(status, body=b"", headers=()):
            respond(status, [("Content-Type", "text/html; charset=utf-8"), *headers])
            return [b"" if method == "HEAD" else body]

        def redirect(location, session=None):
            headers = [("Location", location)]
            if session is not None:
                age = LIFETIME if session else 0
                headers.append(("Set-Cookie", f"{COOKIE}={session}; Max-Age={age}; Path=/; Secure; HttpOnly; SameSite=Lax"))
            return reply("303 See Other", headers=headers)

        now = monotonic()
        with self.lock:
            for expired in [key for key, expiry in self.sessions.items() if expiry <= now]:
                del self.sessions[expired]
            signed_in = token in self.sessions

        if method in ("GET", "HEAD"):
            if path == "/check":
                return reply("200 OK") if signed_in else redirect("/")
            if path == "/":
                return redirect("/download/") if signed_in else reply("200 OK", self.page)
        if method != "POST" or path not in ("/", "/logout"):
            return reply("404 Not Found")
        if env.get("HTTP_ORIGIN") != ORIGIN and env.get("HTTP_SEC_FETCH_SITE") != "same-origin":
            return reply("403 Forbidden", b"Open the Grenville homepage and try again.")
        if path == "/logout":
            with self.lock:
                self.sessions.pop(token, None)
            return redirect("/", "")

        if env.get("CONTENT_TYPE", "").split(";")[0] != "application/x-www-form-urlencoded":
            return reply("415 Unsupported Media Type")
        if not self.allow_attempt(env["HTTP_X_LOGIN_IP"]):
            return reply("429 Too Many Requests", self.page.replace(
                b"<!--LOGIN_MESSAGE-->", b"Too many attempts. Wait a minute and try again."
            ), [("Retry-After", "60")])

        body = env["wsgi.input"].read(2049)
        if len(body) > 2048:
            return reply("413 Content Too Large")
        try:
            fields = parse_qs(body.decode("utf-8"), max_num_fields=1, errors="strict")
            password = fields["password"][0]
            HASHER.verify(self.verifier, password)
        except (ValueError, KeyError, VerifyMismatchError):
            return reply("401 Unauthorized", self.page.replace(
                b"<!--LOGIN_MESSAGE-->", b"Incorrect password. Check with your host and try again."
            ))

        session = secrets.token_urlsafe(32)
        with self.lock:
            self.sessions.pop(token, None)
            if len(self.sessions) >= 1024:
                self.sessions.pop(next(iter(self.sessions)))
            self.sessions[session] = monotonic() + LIFETIME
        return redirect("/download/", session)


if __name__ == "__main__":
    if sys.argv[1:] == ["--set-password"]:
        set_password()
    else:
        serve(Playtest(), unix_socket="/run/grenville-auth/auth.sock", unix_socket_perms="660",
              threads=3, max_request_body_size=2048, max_request_header_size=16384)
