"""Separate UAV: telemetry 20Hz, commands, local 3-phase RTL watchdog."""
import argparse
import math
import select
import socket
import struct
import time
from protocol_v1 import *

def main():
    p = argparse.ArgumentParser()
    p.add_argument('--host', default='127.0.0.1')
    p.add_argument('--port', type=int, default=8080)
    p.add_argument('--udp-port', type=int, default=8081)
    p.add_argument('--id', default='uav01')
    p.add_argument('--secret', default='uav-demo')
    p.add_argument('--salt', default=SALT)
    p.add_argument('--battery-mv', type=int, default=12000)
    p.add_argument('--radius-m', type=float, default=500)
    p.add_argument('--drop-after', type=float, default=0, help='seconds before simulating a silent control link')
    a = p.parse_args()
    tcp, token = authenticate(a.host, a.port, 1, a.id, a.secret, a.salt)
    tcp.setblocking(False)
    udp = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    incoming = bytearray()
    outgoing = bytearray()
    lat = lon = alt = 0.0
    home = (0.0, 0.0)
    target = None
    target_alt = 0.0
    armed = False
    mode = 0
    rtl_phase = None
    mission = []
    holding_until = 0.0
    active_waypoint = None
    last_control = started = tick = time.monotonic()
    seq = 0
    dropped = False
    print('UAV authenticated; telemetry 20Hz', flush=True)

    def begin_rtl():
        nonlocal rtl_phase, target, target_alt, mode, mission
        if rtl_phase:
            return
        rtl_phase = 'CLIMB'
        target = None
        mission = []
        target_alt = max(2000.0, alt)
        mode = 3
        print('AUTO_RTL: CLIMB', flush=True)

    try:
        while True:
            now = time.monotonic()
            if a.drop_after and now-started >= a.drop_after:
                dropped = True
            if not dropped:
                readable, writable, _ = select.select([tcp], [tcp] if outgoing else [], [], max(0, tick-now))
                if readable:
                    chunk = tcp.recv(65536)
                    if not chunk:
                        dropped = True
                    incoming.extend(chunk)
                    while len(incoming) >= 12:
                        magic, version, kind, command_seq, size = HEADER.unpack(incoming[:12])
                        if magic != 0xbeef or version != 1 or size > 65535:
                            raise ValueError('bad server frame')
                        if len(incoming) < 12+size:
                            break
                        payload = bytes(incoming[12:12+size]); del incoming[:12+size]
                        last_control = time.monotonic()
                        if kind == PING:
                            outgoing.extend(frame(PONG, command_seq))
                            continue
                        if not TAKEOFF <= kind <= SET_MODE:
                            continue
                        status = 0
                        if rtl_phase and not (rtl_phase == 'LOCKED' and kind == ARM):
                            status = 12
                        elif kind == ARM:
                            if alt > 0:
                                status = 12
                            else:
                                rtl_phase = None
                                armed = not armed
                            if armed:
                                home = (lat, lon)
                        elif kind == TAKEOFF:
                            if not armed:
                                status = 12
                            else:
                                target_alt = 1500; mode = 1
                        elif kind == LAND:
                            target_alt = 0; target = None; mission = []; mode = 4
                        elif kind == RTL:
                            begin_rtl()
                        elif kind == GOTO:
                            if not armed:
                                status = 12
                            else:
                                x, y, z = struct.unpack('>iii', payload)
                                target = (float(x), float(y)); target_alt = float(z); mode = 1
                        elif kind == WAYPOINT:
                            if not armed:
                                status = 12
                            else:
                                count, = struct.unpack_from('>H', payload)
                                mission = [struct.unpack_from('>iiiHHI', payload, 2+20*i) for i in range(count)]
                                target = None; active_waypoint = None; holding_until = 0; mode = 1
                        elif kind == SET_MODE:
                            mode = (1, 2, 5)[payload[0]]
                        outgoing.extend(frame(ACK, command_seq, struct.pack('>HBI', status, kind, command_seq)))
                if writable and outgoing:
                    try:
                        sent = tcp.send(outgoing)
                        del outgoing[:sent]
                    except BlockingIOError:
                        pass
            else:
                time.sleep(max(0, min(.05, tick-now)))
            now = time.monotonic()
            if now < tick:
                continue
            dt = min(.1, max(.001, now-(tick-.05)))
            tick = now+.05
            outside = math.hypot(lat-home[0],lon-home[1])*0.011132 > a.radius_m
            if armed and (now-last_control > 3 or a.battery_mv < 10500 or outside):
                begin_rtl()
            if mode == 1 and mission and active_waypoint is None and target is None and now >= holding_until:
                active_waypoint = mission.pop(0)
                x,y,z,hold,action,radius = active_waypoint
                target = (float(x),float(y)); target_alt=float(z)
                if action == 3:
                    begin_rtl()
            if rtl_phase == 'CLIMB' and abs(alt-target_alt) < 1:
                rtl_phase = 'RETURN'; target=home
                print('AUTO_RTL: RETURN', flush=True)
            if target is not None and mode != 2:
                dx,dy=target[0]-lat,target[1]-lon
                distance=math.hypot(dx,dy)
                step=150*dt/1.1132
                if distance <= step:
                    lat,lon=target; target=None
                    if rtl_phase == 'RETURN':
                        rtl_phase='LAND'; target_alt=0
                        print('AUTO_RTL: LAND', flush=True)
                elif distance:
                    lat+=dx/distance*step; lon+=dy/distance*step
            if mode != 2:
                alt += max(-200*dt, min(200*dt, target_alt-alt))
            if active_waypoint and target is None and abs(alt-target_alt)<1:
                holding_until=now+active_waypoint[3]/1000
                if active_waypoint[4]==2:
                    target_alt=0; mode=4
                active_waypoint=None
            if alt == 0 and (rtl_phase=='LAND' or mode==4):
                armed=False; mode=6
                if rtl_phase:
                    rtl_phase='LOCKED'
                    print('AUTO_RTL: LANDED (locked)', flush=True)
            flags=2 | int(armed) | (4 if rtl_phase else 0) | (8 if a.battery_mv < 10500 else 0)
            data=telemetry(lat=round(lat),lon=round(lon),alt=round(alt),mode=mode,flags=flags,battery=a.battery_mv)
            seq=(seq+1)&0xffffffff
            udp.sendto(frame(TELEMETRY,seq,token+data),(a.host,a.udp_port))
    except KeyboardInterrupt:
        pass
    finally:
        tcp.close(); udp.close()

if __name__ == '__main__':
    main()
