"""Runtime wire definitions shared by the HTTP gateway and the C server protocol."""
import struct

HEADER = struct.Struct('>HBBII')
AUTH_CHALLENGE, AUTH_REQ, AUTH_RES = 1, 2, 3
TAKEOFF, LAND, RTL, GOTO, ARM, WAYPOINT = range(0x10, 0x16)
ACK = 0x17
PUSH, SUBSCRIBE = 0x21, 0x22
PING, PONG = 0x30, 0x31
GET_STATUS, STATUS = 0x40, 0x41
EVENT, ERROR = 0x50, 0x7f


def frame(kind, seq=0, payload=b''):
    return HEADER.pack(0xbeef, 1, kind, seq, len(payload)) + payload
