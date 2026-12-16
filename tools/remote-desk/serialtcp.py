"""The CYD's port on 127.0.0.1:7777, opened as Chrome opens it: one client.
With `reset N`: the board is reset and left N seconds to boot first, and what
it printed meanwhile is dropped - as for a page that opens the port later."""
import fcntl, os, select, socket, struct, sys, termios, time

PORT = sys.argv[1] if len(sys.argv) > 1 else "/dev/ttyUSB0"
fd = os.open(PORT, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
a = termios.tcgetattr(fd)
a[0] = a[1] = a[3] = 0
a[2] = termios.CS8 | termios.CREAD | termios.CLOCAL
a[4] = a[5] = termios.B115200
termios.tcsetattr(fd, termios.TCSANOW, a)
fcntl.ioctl(fd, 0x5417, struct.pack("I", 0x004))  # RTS down
fcntl.ioctl(fd, 0x5417, struct.pack("I", 0x002))  # then DTR
if len(sys.argv) > 2 and sys.argv[2] == "reset":
    fcntl.ioctl(fd, 0x5416, struct.pack("I", 0x004)); time.sleep(0.15)
    fcntl.ioctl(fd, 0x5417, struct.pack("I", 0x004))
    time.sleep(float(sys.argv[3]) if len(sys.argv) > 3 else 15)
srv = socket.socket()
srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
srv.bind(("127.0.0.1", 7777))
srv.listen(1)
print("listening", flush=True)
conn, _ = srv.accept()
termios.tcflush(fd, termios.TCIFLUSH)
log = open("/tmp/serialtcp.log", "wb")
t0 = time.time()
while True:
    r, _, _ = select.select([fd, conn], [], [], 1)
    if fd in r:
        try:
            b = os.read(fd, 4096)
        except BlockingIOError:
            b = b""
        if b:
            log.write(b"\n<<%.2f " % (time.time() - t0) + b)
            conn.sendall(b)
    if conn in r:
        b = conn.recv(4096)
        if not b:
            break
        log.write(b"\n>>%.2f " % (time.time() - t0) + b)
        os.write(fd, b)
    log.flush()
os.close(fd)
