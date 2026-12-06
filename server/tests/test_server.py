"""Integration checks against the actual compiled C server (Linux/WSL)."""
import hashlib
import os
from pathlib import Path
import signal
import shlex
import socket
import struct
import subprocess
import sys
import tempfile
import time
sys.path.insert(0, str(Path(__file__).resolve().parents[1]/'tools'))
from protocol_v1 import *
ROOT=Path(__file__).resolve().parents[1]

def free_port(kind):
    with socket.socket(socket.AF_INET,kind) as s:
        s.bind(('127.0.0.1',0))
        return s.getsockname()[1]

def check(condition, message):
    if not condition: raise AssertionError(message)

def main():
    tcp_port,udp_port=free_port(socket.SOCK_STREAM),free_port(socket.SOCK_DGRAM)
    sockets=[]
    with tempfile.TemporaryDirectory() as temp:
        config=Path(temp)/'server.conf'
        csv=Path(temp)/'telemetry.csv'
        config.write_text(f'tcp_port={tcp_port}\nudp_port={udp_port}\nping_ms=200\ntimeout_ms=1200\nauth_ms=700\ncommand_ms=500\naccounts={ROOT}/config/accounts.txt\nlog={csv}\n')
        log=open(Path(temp)/'stderr.log','w+')
        command=shlex.split(os.environ.get('SERVER_PREFIX',''))+[str(ROOT/'bin/uav_server'),str(config)]
        proc=subprocess.Popen(command,cwd=ROOT,stderr=log)
        def auth(role=2):
            s,token=authenticate(port=tcp_port,role=role,identity='uav01' if role==1 else 'operator',password='uav-demo' if role==1 else 'user-demo')
            sockets.append(s); return s,token
        try:
            deadline=time.monotonic()+5
            while True:
                try:
                    probe=socket.create_connection(('127.0.0.1',tcp_port),timeout=.1); probe.close(); break
                except OSError:
                    if time.monotonic()>deadline: raise
                    time.sleep(.02)
            # Invalid framing closes only that client.
            for bad in (struct.pack('>HBBII',0,1,1,1,0),struct.pack('>HBBII',0xbeef,2,1,1,0),struct.pack('>HBBII',0xbeef,1,1,1,65536)):
                s=socket.create_connection(('127.0.0.1',tcp_port)); s.settimeout(2); receive(s); s.sendall(bad)
                check(s.recv(1)==b'', 'malformed client not closed'); s.close()
            # Unauthenticated request and bad password.
            s=socket.create_connection(('127.0.0.1',tcp_port)); s.settimeout(2); receive(s); s.sendall(frame(GET_STATUS,2))
            t,_,p=receive(s); check(t==ERROR and get_status(p)==2,'unauthenticated access'); s.close()
            try:
                authenticate(port=tcp_port,password='wrong')
                raise AssertionError('wrong password accepted')
            except ValueError:
                pass
            idle=socket.create_connection(('127.0.0.1',tcp_port)); idle.settimeout(2); receive(idle)
            check(idle.recv(1)==b'', 'auth timeout'); idle.close()
            uav,token=auth(1)
            users=[auth()[0] for _ in range(20)]
            user=users[0]
            # Coalesced requests and fragmented maximum mission.
            user.sendall(frame(SUBSCRIBE,3,struct.pack('>IB',1,0))+frame(GET_STATUS,4))
            status=await_message(user,STATUS,4); check(len(status)==55,'status length')
            mission=struct.pack('>H',50)+struct.pack('>iiiHHI',100,200,1500,0,0,100)*50
            packet=frame(WAYPOINT,42,mission)
            for offset in range(0,len(packet),7): user.sendall(packet[offset:offset+7])
            while True:
                t,wire,p=receive(uav)
                if t==PING: uav.sendall(frame(PONG,wire))
                if t==WAYPOINT: break
            check(p==mission,'fragmented waypoint mismatch')
            uav.sendall(frame(ACK,wire,struct.pack('>HBI',0,WAYPOINT,wire)))
            ack=await_message(user,ACK,42)
            check(ack==struct.pack('>HBI',0,WAYPOINT,42),'ACK route sequence')
            # Same request seq from another user must have a distinct UAV seq.
            for c in users[:2]: c.sendall(frame(TAKEOFF,99))
            forwarded=[]
            while len(forwarded)<2:
                t,w,p=receive(uav)
                if t==PING: uav.sendall(frame(PONG,w))
                elif t==TAKEOFF: forwarded.append(w)
            check(forwarded[0]!=forwarded[1],'sequence collision')
            for w in reversed(forwarded): uav.sendall(frame(ACK,w,struct.pack('>HBI',0,TAKEOFF,w)))
            for c in users[:2]: check(await_message(c,ACK,99)==struct.pack('>HBI',0,TAKEOFF,99),'ACK wrong user')
            # Invalid lengths/count/coordinate/role/type.
            for kind,payload,expected in [(WAYPOINT,b'\0\0',9),(WAYPOINT,struct.pack('>H',51),9),(GOTO,struct.pack('>iii',1000000000,0,0),10),(SET_MODE,b'\x03',7),(0x66,b'',8),(ACK,b'\0'*7,3)]:
                user.sendall(frame(kind,66,payload)); check(get_status(await_message_raw(user,ERROR,66))==expected,'validation error')
            udp=socket.socket(socket.AF_INET,socket.SOCK_DGRAM); sockets.append(udp)
            data=telemetry(timestamp=1000,lat=100,lon=200,alt=300)
            # Wrong token/length must not generate a push.
            udp.sendto(frame(TELEMETRY,1,b'x'*16+data),('127.0.0.1',udp_port))
            udp.sendto(frame(TELEMETRY,1,token+data+b'x'),('127.0.0.1',udp_port))
            udp.sendto(frame(TELEMETRY,1,token+data),('127.0.0.1',udp_port))
            check(await_message(user,PUSH,1)==data,'telemetry fanout')
            udp.sendto(frame(TELEMETRY,3,token+telemetry(timestamp=2000)),('127.0.0.1',udp_port))
            await_message(user,PUSH,3)
            udp.sendto(frame(TELEMETRY,2,token+data),('127.0.0.1',udp_port))
            user.sendall(frame(GET_HISTORY,70,struct.pack('>QQI',0,3000,10)))
            history=await_message(user,HISTORY,70)
            check(struct.unpack_from('>H',history,2)[0]==2,'history count/order')
            check(await_message(user,HISTORY,70)==b'\0'*4,'history terminator')
            # Disconnect UAV; server must survive and reject further commands.
            uav.close(); time.sleep(.05)
            user.sendall(frame(TAKEOFF,71)); check(get_status(await_message_raw(user,ERROR,71))==11,'offline command accepted')
            # Repeated connect/disconnect does not leak fds.
            before=len(os.listdir(f'/proc/{proc.pid}/fd'))
            for _ in range(30):
                short,_=auth(); short.close()
            time.sleep(.1)
            after=len(os.listdir(f'/proc/{proc.pid}/fd'))
            check(after<=before,'fd leak')
            # A UAV that never answers PING is evicted even while sending no commands.
            silent,_=auth(1)
            stop=time.monotonic()+3
            while time.monotonic()<stop:
                try:
                    t,seq,p=receive(silent)
                except (EOFError,ConnectionResetError):
                    break
            else: raise AssertionError('heartbeat timeout not enforced')
            # Configuration reload, still responsive afterwards.
            proc.send_signal(signal.SIGHUP)
            fresh,_=auth(); fresh.sendall(frame(GET_STATUS,88)); await_message(fresh,STATUS,88)
            check(proc.poll() is None,'server stopped after client failure')
            proc.send_signal(signal.SIGTERM); check(proc.wait(timeout=3)==0,'unclean shutdown')
            check(len(csv.read_text().splitlines())==3,'CSV samples not persisted')
            log.seek(0); output=log.read()
            check('lost=1' in output,'UDP gap not counted')
            if os.environ.get('SERVER_PREFIX'):
                print(output)
            print('PASS: auth, 20 users, framing, 50 waypoints, ACK routing, validation, UDP token/order, fanout, history, CSV, timeout, fd lifecycle, reload, shutdown')
        finally:
            for s in sockets: s.close()
            if proc.poll() is None:
                proc.terminate(); proc.wait(timeout=3)
            log.seek(0)
            if proc.returncode: print(log.read(), file=sys.stderr)
            log.close()

def get_status(p): return struct.unpack_from('>H',p)[0]
def await_message_raw(sock, kind, seq):
    while True:
        t,s,p=receive(sock)
        if t==PING: sock.sendall(frame(PONG,s))
        elif t==kind and s==seq: return p

if __name__=='__main__': main()
