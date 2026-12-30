import argparse
import base64
import os
import subprocess
import sys
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer


class GitHandler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"
    project_root = ""
    credentials = None
    log_path = None

    def log_message(self, format, *args):
        if self.log_path:
            with open(self.log_path, "a") as log:
                log.write("%s %s\n" % (self.command, self.path))

    def read_body(self):
        if self.headers.get("Transfer-Encoding", "").lower() == "chunked":
            body = b""
            while True:
                size = int(self.rfile.readline().strip(), 16)
                if size == 0:
                    self.rfile.readline()
                    return body
                body += self.rfile.read(size)
                self.rfile.readline()
        length = int(self.headers.get("Content-Length", "0"))
        return self.rfile.read(length) if length else b""

    def authorized_user(self):
        if self.credentials is None:
            return "anonymous"
        header = self.headers.get("Authorization", "")
        if not header.startswith("Basic "):
            return None
        try:
            decoded = base64.b64decode(header[6:]).decode()
        except ValueError:
            return None
        return decoded.split(":", 1)[0] if decoded == self.credentials else None

    def send_simple(self, status, body=b"", headers=None):
        self.send_response(status)
        for name, value in (headers or {}).items():
            self.send_header(name, value)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def handle_git(self):
        body = self.read_body() if self.command == "POST" else b""
        path, _, query = self.path.partition("?")

        if path.startswith("/moved/"):
            target = path[len("/moved"):] + ("?" + query if query else "")
            self.send_simple(301, headers={"Location": target})
            return
        if path.startswith("/forbidden/"):
            self.send_simple(403, b"forbidden\n")
            return

        user = self.authorized_user()
        if user is None:
            self.send_simple(401, b"auth required\n", {"WWW-Authenticate": 'Basic realm="gitty-test"'})
            return

        environment = dict(os.environ)
        environment.update({
            "GIT_PROJECT_ROOT": self.project_root,
            "GIT_HTTP_EXPORT_ALL": "1",
            "PATH_INFO": path,
            "QUERY_STRING": query,
            "REQUEST_METHOD": self.command,
            "CONTENT_TYPE": self.headers.get("Content-Type", ""),
            "CONTENT_LENGTH": str(len(body)),
            "REMOTE_USER": user,
            "REMOTE_ADDR": "127.0.0.1",
            "GATEWAY_INTERFACE": "CGI/1.1",
            "SERVER_PROTOCOL": "HTTP/1.1",
        })
        encoding = self.headers.get("Content-Encoding")
        if encoding:
            environment["HTTP_CONTENT_ENCODING"] = encoding
        protocol = self.headers.get("Git-Protocol")
        if protocol:
            environment["GIT_PROTOCOL"] = protocol

        result = subprocess.run(["git", "http-backend"], input=body, capture_output=True, env=environment)
        raw = result.stdout
        separator = raw.find(b"\r\n\r\n")
        separator_length = 4
        if separator < 0:
            separator = raw.find(b"\n\n")
            separator_length = 2
        if separator < 0:
            self.send_simple(500, result.stderr)
            return

        status = 200
        headers = {}
        for line in raw[:separator].decode("latin-1").splitlines():
            name, _, value = line.partition(":")
            if name.lower() == "status":
                status = int(value.strip().split()[0])
            elif name:
                headers[name.strip()] = value.strip()
        self.send_simple(status, raw[separator + separator_length:], headers)

    def do_GET(self):
        self.handle_git()

    def do_POST(self):
        self.handle_git()


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("root")
    parser.add_argument("--auth")
    parser.add_argument("--log")
    arguments = parser.parse_args()

    GitHandler.project_root = arguments.root
    GitHandler.credentials = arguments.auth
    GitHandler.log_path = arguments.log

    server = ThreadingHTTPServer(("127.0.0.1", 0), GitHandler)
    sys.stdout.write("%d\n" % server.server_address[1])
    sys.stdout.flush()
    server.serve_forever()


if __name__ == "__main__":
    main()
