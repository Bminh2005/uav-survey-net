#!/usr/bin/env python3
"""Mock server v1 test uav_bridge (auth, PING/PONG, lệnh, telemetry UDP)."""
import socket, struct, hashlib, threading, time, sys, os

MAGIC = 0xBEEF; VER = 0x01
HDR = ">HBBII"; HDR_LEN = 12

MT_AUTH_CHALLENGE = 0x01; MT_AUTH_REQ = 0x02; MT_AUTH_RES = 0x03
MT_CMD_TAKEOFF = 0x10; MT_CMD_LAND = 0x11; MT_CMD_RTL = 0x12
MT_CMD_GOTO = 0x13; MT_CMD_ARM = 0x14; MT_CMD_SET_MODE = 0x16
MT_CMD_ACK = 0x17; MT_TELEMETRY = 0x20; MT_PING = 0x30; MT_PONG = 0x31

SALT = bytes.fromhex("00112233445566778899aabbccddeeff")
SECRET = b"sim-demo"; DEVICE_ID = b"uav01-sim"
TELE_FMT = ">QiiihhhhhHBBBbhHHHH6x"    # 52 byte

_tx = 0
def nseq():
    global _tx; _tx += 1; return _tx

def frame(mt, pl=b"", seq=None):
    if seq is None: seq = nseq()
    return struct.pack(HDR, MAGIC, VER, mt, seq, len(pl)) + pl

def recv_exact(s, n):
    buf = b""
    while len(buf) < n:
        c = s.recv(n - len(buf))
        if not c: raise ConnectionError
        buf += c
    return buf

def read_frame(s):
    magic, ver, mt, seq, plen = struct.unpack(HDR, recv_exact(s, HDR_LEN))
    if magic != MAGIC or ver != VER: raise ValueError(f"bad hdr {magic:#x}/{ver:#x}")
    return mt, seq, recv_exact(s, plen) if plen else b""

def parse_tele(pl):
    if len(pl) != 52: return None
    v = struct.unpack(TELE_FMT, pl)
    return dict(lat=v[1]/1e7, lon=v[2]/1e7, alt=v[3]/100.0,
                roll=v[4]/100.0, pitch=v[5]/100.0, yaw=v[6]/100.0,
                hdg=v[7]/100.0, gs=v[8]/100.0, batt=v[9]/1000.0,
                mode=v[10], flags=v[11], sats=v[12], rssi=v[13],
                temp=v[14]/100.0, hum=v[15]/100.0, pres=v[16]/10.0,
                pm25=v[17], wind=v[18]/100.0)

def auth(sock):
    nonce = os.urandom(16)
    sock.sendall(frame(MT_AUTH_CHALLENGE, nonce))
    mt, req_seq, pl = read_frame(sock)
    if mt != MT_AUTH_REQ: raise ValueError(f"expected AUTH_REQ got {mt:#x}")
    role, idl = pl[0], pl[1]
    dev, dig = pl[2:2+idl], pl[2+idl:2+idl+32]
    key = hashlib.sha256(SALT + SECRET).digest()
    ok = role == 1 and dev == DEVICE_ID and dig == hashlib.sha256(nonce + key).digest()
    token = os.urandom(16)
    sock.sendall(frame(MT_AUTH_RES, struct.pack(">H", 0 if ok else 1) + (token if ok else b""), req_seq))
    if not ok: raise ValueError("auth denied")
    print(f"[auth] OK device={dev.decode()} token={token.hex()}")
    return token

def parse_cmd(line):
    p = line.split()
    if not p: return None, b""
    c = p[0].lower()
    if c == "arm":     return MT_CMD_ARM, b""
    if c == "takeoff": return MT_CMD_TAKEOFF, b""
    if c == "land":    return MT_CMD_LAND, b""
    if c == "rtl":     return MT_CMD_RTL, b""
    if c == "mode" and len(p) >= 2: return MT_CMD_SET_MODE, struct.pack("B", int(p[1]))
    if c == "goto" and len(p) >= 4:
        return MT_CMD_GOTO, struct.pack(">iii",
            int(float(p[1])*1e7), int(float(p[2])*1e7), int(float(p[3])*100))
    if c == "mission" and len(p) >= 1:
        # 2 waypoint: gần home, cao 10m và 15m
        wps = [
            (int(47.3978 * 1e7), int(8.5456 * 1e7), 1000, 0, 0, 300),
            (int(47.3980 * 1e7), int(8.5458 * 1e7), 1500, 0, 0, 300),
        ]
        pl = struct.pack(">H", len(wps))
        for lat, lon, alt, hold, action, radius in wps:
            pl += struct.pack(">iiiHH i", lat, lon, alt, hold, action, radius)
        return MT_CMD_WAYPOINT, pl
    return None, b""

def main():
    port_tcp = int(sys.argv[1]) if len(sys.argv) > 1 else 8080
    port_udp = int(sys.argv[2]) if len(sys.argv) > 2 else 8081
    ls = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    ls.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    ls.bind(("0.0.0.0", port_tcp)); ls.listen(1)
    udp = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    udp.bind(("0.0.0.0", port_udp))
    print(f"[server] TCP:{port_tcp} UDP:{port_udp} chờ UAV...")
    conn, addr = ls.accept(); print(f"[server] UAV từ {addr}")
    token = auth(conn)

    stop = threading.Event()
    def ping():
        while not stop.is_set():
            try: conn.sendall(frame(MT_PING))
            except OSError: break
            time.sleep(2.0)
    def tcp_rx():
        while not stop.is_set():
            try: mt, seq, pl = read_frame(conn)
            except (ConnectionError, OSError): break
            if mt == MT_PONG: print("[←PONG]")
            elif mt == MT_CMD_ACK:
                st, ct, cs = struct.unpack(">HBI", pl[:7])
                print(f"[←ACK] cmd={ct:#04x} status={st} cmd_seq={cs}")
            else: print(f"[←] type={mt:#04x} len={len(pl)}")
    def udp_rx():
        while not stop.is_set():
            try: data, _ = udp.recvfrom(2048)
            except OSError: break
            _, _, mt, _, plen = struct.unpack(HDR, data[:HDR_LEN])
            if mt != MT_TELEMETRY: continue
            body = data[HDR_LEN:HDR_LEN+plen]
            if len(body) != 16 + 52 or body[:16] != token: continue
            t = parse_tele(body[16:])
            if t: print(f"[TELE] lat={t['lat']:.7f} lon={t['lon']:.7f} alt={t['alt']:.2f}m "
                        f"batt={t['batt']:.2f}V mode={t['mode']} sats={t['sats']} flags={t['flags']:#04x}")

    threading.Thread(target=ping, daemon=True).start()
    threading.Thread(target=tcp_rx, daemon=True).start()
    threading.Thread(target=udp_rx, daemon=True).start()

    print("\nLệnh: arm | takeoff | land | rtl | mode <n> | goto <lat> <lon> <alt_m> | q\n")
    try:
        while True:
            line = sys.stdin.readline().strip()
            if not line: continue
            if line == "q": break
            mt, pl = parse_cmd(line)
            if mt is None: print(f"? {line}"); continue
            conn.sendall(frame(mt, pl)); print(f"[→] cmd={mt:#04x}")
    finally:
        stop.set(); conn.close(); ls.close()

if __name__ == "__main__": main()
