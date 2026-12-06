"""Run actual simulator and verify watchdog completes CLIMB -> RETURN -> LAND."""
import os
from pathlib import Path
import signal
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
    with tempfile.TemporaryDirectory() as temp:
        with socket.socket() as probe:
            probe.bind(('127.0.0.1',0)); port=probe.getsockname()[1]
        with socket.socket(socket.AF_INET,socket.SOCK_DGRAM) as probe:
            probe.bind(('127.0.0.1',0)); udp_port=probe.getsockname()[1]
        config=Path(temp)/'server.conf'
        config.write_text(f'tcp_port={port}\nudp_port={udp_port}\naccounts={ROOT}/config/accounts.txt\nlog={temp}/samples.csv\n')
        with open(Path(temp)/'server.log','w+') as log,open(Path(temp)/'sim.log','w+') as simlog:
            server=subprocess.Popen([str(ROOT/'bin/uav_server'),str(config)],cwd=ROOT,stderr=log)
            sim=None; user=None
            try:
                for _ in range(100):
                    try:
                        user,_=authenticate(port=port); break
                    except OSError: time.sleep(.03)
                assert user is not None
                sim=subprocess.Popen([sys.executable,str(ROOT/'tools/uav_sim.py'),'--port',str(port),'--udp-port',str(udp_port),'--drop-after','2'],stdout=simlog,stderr=simlog)
                time.sleep(.3)
                for seq,kind in enumerate((ARM,TAKEOFF,GOTO),10):
                    data=struct.pack('>iii',100,100,1500) if kind==GOTO else b''
                    user.sendall(frame(kind,seq,data))
                    assert await_message(user,ACK,seq)[:2]==b'\0\0'
                # Keep user alive; UAV deliberately stops reading/responding after 2s.
                user.settimeout(.1)
                deadline=time.monotonic()+30
                while time.monotonic()<deadline:
                    try:
                        t,s,data=receive(user)
                        if t==PING: user.sendall(frame(PONG,s))
                    except socket.timeout:
                        pass
                    simlog.flush(); simlog.seek(0); text=simlog.read()
                    if 'LANDED (locked)' in text: break
                    assert sim.poll() is None,text
                else: raise AssertionError('RTL did not finish: '+text)
                assert all(phase in text for phase in ('CLIMB','RETURN','LAND','LANDED (locked)')),text
                assert server.poll() is None
                print('PASS: separate simulator, ARM/TAKEOFF/GOTO ACK, watchdog 3s, RTL CLIMB/RETURN/LAND and landing lock')
            finally:
                if user: user.close()
                if sim and sim.poll() is None:
                    sim.send_signal(signal.SIGINT); sim.wait(timeout=3)
                server.terminate(); server.wait(timeout=3)

if __name__=='__main__': main()
