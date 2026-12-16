"""Reset the board on the cable, as its reset button does: RTS up alone, then down."""
import fcntl, os, struct, sys, termios, time
fd = os.open(sys.argv[1] if len(sys.argv) > 1 else "/dev/ttyUSB0", os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
fcntl.ioctl(fd, 0x5417, struct.pack("I", 0x004))  # RTS down
fcntl.ioctl(fd, 0x5417, struct.pack("I", 0x002))  # DTR down (IO0 stays high: a normal boot)
time.sleep(0.05)
fcntl.ioctl(fd, 0x5416, struct.pack("I", 0x004)); time.sleep(0.15)
fcntl.ioctl(fd, 0x5417, struct.pack("I", 0x004))
time.sleep(0.05)
os.close(fd)
print("reset")
