from http.server import BaseHTTPRequestHandler, HTTPServer


class MyServer(BaseHTTPRequestHandler):

  def do_GET(self):
    self.send_response(200)

    self.send_header("Content-type", "text/plain; charset=utf-8")
    self.end_headers()

    message = """
I am steve
"""
    self.wfile.write(message.encode("utf-8"))


server = HTTPServer(("localhost", 8000), MyServer)
print("Server running at http://localhost:8000")
server.serve_forever()
