"""Slow subscriber must not block another client or grow its queue without bound."""
from pathlib import Path
import select
import socket
import struct
import subprocess
import sys
import tempfile
import time
sys.path.insert(0,str(Path(__file__).resolve().parents[1]/'tools'))
from protocol_v1 import *
ROOT=Path(__file__).resolve().parents[1]

def main():
    sockets=[]
    with tempfile.TemporaryDirectory() as temp:
        with socket.socket() as s:
            s.bind(('127.0.0.1',0)); port=s.getsockname()[1]
        with socket.socket(socket.AF_INET,socket.SOCK_DGRAM) as s:
            s.bind(('127.0.0.1',0)); udp_port=s.getsockname()[1]
        config=Path(temp)/'server.conf'
        config.write_text(f'tcp_port={port}\nudp_port={udp_port}\nping_ms=2000\ntimeout_ms=30000\naccounts={ROOT}/config/accounts.txt\nlog={temp}/samples.csv\n')
        with open(Path(temp)/'server.log','w+') as log:
            proc=subprocess.Popen([str(ROOT/'bin/uav_server'),str(config)],cwd=ROOT,stderr=log)
            try:
                for _ in range(100):
                    try:
                        user,_=authenticate(port=port); sockets.append(user); break
                    except OSError: time.sleep(.03)
                uav,token=authenticate(port=port,role=1,identity='uav01',password='uav-demo'); sockets.append(uav)
                slow,_=authenticate(port=port); sockets.append(slow)
                slow.setsockopt(socket.SOL_SOCKET,socket.SO_RCVBUF,1024)
                slow.sendall(frame(SUBSCRIBE,1,struct.pack('>IB',1,0)))
                udp=socket.socket(socket.AF_INET,socket.SOCK_DGRAM); sockets.append(udp)
                payload=token+telemetry()
                found=False
                for seq in range(1,70001):
                    udp.sendto(frame(TELEMETRY,seq,payload),('127.0.0.1',udp_port))
                    if seq%100==0:
                        if select.select([uav],[],[],0)[0]:
                            t,s,p=receive(uav)
                            if t==PING: uav.sendall(frame(PONG,s))
                        time.sleep(.001)
                    if seq%2000==0:
                        log.flush(); log.seek(0)
                        if 'SLOW_CLIENT' in log.read(): found=True; break
                assert found,'did not exercise output queue limit'
                user.sendall(frame(GET_STATUS,77)); response=await_message(user,STATUS,77)
                assert response[:2]==b'\0\0'
                assert proc.poll() is None
                print('PASS: slow subscriber unsubscribed at bounded queue limit; healthy client still receives status')
            finally:
                for s in sockets: s.close()
                proc.terminate(); assert proc.wait(timeout=5)==0

if __name__=='__main__': main()
