from http.server import BaseHTTPRequestHandler, HTTPServer


class MyServer(BaseHTTPRequestHandler):

  def do_GET(self):
    self.send_response(200)

    self.send_header("Content-type", "text/plain; charset=utf-8")
    self.end_headers()

    message = """
Hello there. This is a warning.
This is an unusually oddly specific message for some reason. This is not AI slop.
I have commited several war crimes against catgirls. They are after me. Please
send idk maybe the american average or a thinkpad idk heheehe

(If you dont get it, this is an obvious joke.)
"""
    self.wfile.write(message.encode("utf-8"))


server = HTTPServer(("localhost", 8000), MyServer)
print("Server running at http://localhost:8000")
server.serve_forever()
