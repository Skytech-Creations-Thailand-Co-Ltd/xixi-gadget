#!/usr/bin/env python3
"""Minimal passive Agent endpoint for exercising the hub's v0 protocol."""

from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def do_POST(self):
        if self.path != "/v1/turns":
            self.send_error(404)
            return
        try:
            length = int(self.headers.get("Content-Length", "0"))
            if length < 1 or length > 65536:
                self.send_error(400)
                return
            request = json.loads(self.rfile.read(length))
            text = request["text"]
            turn_id = request["id"]
            if not isinstance(text, str) or not isinstance(turn_id, str):
                self.send_error(400)
                return
        except (ValueError, KeyError, json.JSONDecodeError):
            self.send_error(400)
            return

        # Replace this response body with the selected Agent's local API.
        response = f"Received turn {turn_id}: {text}\n".encode("utf-8")
        self.send_response(200)
        self.send_header("Content-Type", "text/plain; charset=utf-8")
        self.send_header("Content-Length", str(len(response)))
        self.end_headers()
        for offset in range(0, len(response), 12):
            self.wfile.write(response[offset : offset + 12])
            self.wfile.flush()

    def log_message(self, _format, *_args):
        # Avoid logging user transcripts.
        return


if __name__ == "__main__":
    server = ThreadingHTTPServer(("127.0.0.1", 8790), Handler)
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        pass
    finally:
        server.server_close()
