# Runs in Linux: SocketCAN, no other package. Listens to can0 and sends NodeStatus (DroneCAN) as node 50 once a second.
import socket, struct, subprocess, sys, time
can = socket.socket(socket.AF_CAN, socket.SOCK_RAW, socket.CAN_RAW)
can.bind(("can0",))		# before the interface is up, so that no frame is missed
can.getsockopt(socket.SOL_SOCKET, socket.SO_ERROR)
subprocess.check_call("ip link set can0 up type can bitrate 1000000", shell=True)
frames, sent, following = [], 0, time.monotonic()
end = following + float(sys.argv[1])
while time.monotonic() < end:
    if time.monotonic() >= following:
        status = struct.pack("<IBHB", int(time.monotonic()), 0, 0, 0xC0 | (sent & 31))
        can.send(struct.pack("=IB3x8s", 0x80000000 | (16 << 24) | (341 << 8) | 50, 8, status))
        sent += 1
        following += 1
    can.settimeout(max(0.001, following - time.monotonic()))
    try:
        frames.append(can.recv(16))
    except socket.timeout:
        pass
for frame in frames:
    number, length, data = struct.unpack("=IB3x8s", frame)
    print("RX %08x %s" % (number & 0x1FFFFFFF, data[:length].hex()))
print(subprocess.check_output("ip -details -statistics link show can0", shell=True, text=True))
print("SENT", sent, "RECEIVED", len(frames))
