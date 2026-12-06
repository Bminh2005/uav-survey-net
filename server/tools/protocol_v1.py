"""Wire helpers for the 12-byte protocol. No third-party dependencies."""
import hashlib
import socket
import struct
import time
HEADER = struct.Struct('>HBBII')
SALT = '00112233445566778899aabbccddeeff'
AUTH_CHALLENGE, AUTH_REQ, AUTH_RES = 1, 2, 3
TAKEOFF, LAND, RTL, GOTO, ARM, WAYPOINT, SET_MODE, ACK = range(0x10, 0x18)
TELEMETRY, PUSH, SUBSCRIBE, UNSUBSCRIBE = range(0x20, 0x24)
PING, PONG = 0x30, 0x31
GET_STATUS, STATUS, GET_HISTORY, HISTORY = range(0x40, 0x44)
EVENT, ERROR = 0x50, 0x7f

def frame(kind, seq=0, payload=b''):
    return HEADER.pack(0xbeef, 1, kind, seq, len(payload)) + payload

def recv_exact(sock, count):
    result = bytearray()
    while len(result) < count:
        part = sock.recv(count-len(result))
        if not part:
            raise EOFError('peer disconnected')
        result.extend(part)
    return bytes(result)

def receive(sock):
    magic, version, kind, seq, size = HEADER.unpack(recv_exact(sock, 12))
    if magic != 0xbeef or version != 1 or size > 65535:
        raise ValueError('invalid frame')
    return kind, seq, recv_exact(sock, size)

def authenticate(host='127.0.0.1', port=8080, role=2, identity='operator', password='user-demo', salt=SALT):
    sock = socket.create_connection((host, port), timeout=5)
    try:
        kind, _, nonce = receive(sock)
        if kind != AUTH_CHALLENGE or len(nonce) != 16:
            raise ValueError('missing challenge')
        key = hashlib.sha256(bytes.fromhex(salt)+password.encode()).digest()
        digest = hashlib.sha256(nonce+key).digest()
        name = identity.encode('ascii')
        if not 1 <= len(name) <= 31:
            raise ValueError('id length must be 1..31')
        sock.sendall(frame(AUTH_REQ, 1, bytes([role, len(name)])+name+digest))
        while True:
            kind, seq, payload = receive(sock)
            if kind == AUTH_RES:
                if seq != 1 or len(payload) != 18 or payload[:2] != b'\0\0':
                    raise ValueError('authentication failed')
                return sock, payload[2:]
    except BaseException:
        sock.close()
        raise

def await_message(sock, kind, seq=None):
    while True:
        t, s, p = receive(sock)
        if t == PING:
            sock.sendall(frame(PONG, s))
        elif t == kind and (seq is None or s == seq):
            return p
        elif t == ERROR:
            raise ValueError(f'server error {int.from_bytes(p[:2], "big")}: {p[3:]!r}')

def telemetry(timestamp=None, lat=0, lon=0, alt=0, mode=0, flags=2, battery=12000):
    data = bytearray(52)
    struct.pack_into('>Qiii', data, 0, int(time.time()*1000) if timestamp is None else timestamp, lat, lon, alt)
    struct.pack_into('>HH', data, 28, 150, battery)
    struct.pack_into('>BBBb', data, 32, mode, flags, 12, -45)
    struct.pack_into('>hHHHH', data, 36, 2850, 6500, 10132, 15, 120)
    return bytes(data)
