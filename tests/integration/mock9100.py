#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Mock raw 9100 printer: stores every received job as <outdir>/job-N.bin."""
import socket, sys, os, threading

port = int(sys.argv[1]); outdir = sys.argv[2]
os.makedirs(outdir, exist_ok=True)
srv = socket.socket(); srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
srv.bind(("127.0.0.1", port)); srv.listen(4)
n = 0
lock = threading.Lock()

def handle(c, idx):
    data = bytearray()
    while True:
        b = c.recv(65536)
        if not b:
            break
        data += b
    c.close()
    with open(os.path.join(outdir, "job-%d.bin" % idx), "wb") as f:
        f.write(data)
    print("job-%d.bin: %d bytes" % (idx, len(data)), flush=True)

while True:
    c, _ = srv.accept()
    with lock:
        n += 1; idx = n
    threading.Thread(target=handle, args=(c, idx), daemon=True).start()
