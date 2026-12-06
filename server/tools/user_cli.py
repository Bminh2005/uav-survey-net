"""Small user client for protocol v1; responds to heartbeat while watching."""
import argparse
import struct
from protocol_v1 import *
p=argparse.ArgumentParser()
p.add_argument('--host',default='127.0.0.1')
p.add_argument('--port',type=int,default=8080)
p.add_argument('--id',default='operator')
p.add_argument('--password',default='user-demo')
p.add_argument('--salt',default=SALT)
p.add_argument('command',choices=('watch','status','history','arm','takeoff','land','rtl','goto','mode'))
p.add_argument('values',nargs='*',type=int)
a=p.parse_args()
sock,_=authenticate(a.host,a.port,2,a.id,a.password,a.salt)
try:
    seq=10
    if a.command=='watch':
        sock.sendall(frame(SUBSCRIBE,seq,struct.pack('>IB',1,0)))
        while True:
            t,s,data=receive(sock)
            if t==PING: sock.sendall(frame(PONG,s))
            elif t==PUSH:
                stamp,lat,lon,alt=struct.unpack_from('>Qiii',data)
                print(f'seq={s} time={stamp} lat={lat/1e7:.7f} lon={lon/1e7:.7f} alt={alt/100:.2f}m mode={data[32]} flags={data[33]}',flush=True)
            elif t==EVENT: print('EVENT',data[11:].decode(),flush=True)
    elif a.command=='status':
        sock.sendall(frame(GET_STATUS,seq)); print(await_message(sock,STATUS,seq).hex())
    elif a.command=='history':
        sock.sendall(frame(GET_HISTORY,seq,struct.pack('>QQI',0,2**64-1,4096)))
        total=0
        while True:
            data=await_message(sock,HISTORY,seq); count=struct.unpack_from('>H',data,2)[0]
            if not count: break
            total+=count
        print('history samples:',total)
    else:
        kind={'arm':ARM,'takeoff':TAKEOFF,'land':LAND,'rtl':RTL,'goto':GOTO,'mode':SET_MODE}[a.command]
        data=b''
        if kind==GOTO:
            if len(a.values)!=3: p.error('goto requires lat_e7 lon_e7 alt_cm')
            data=struct.pack('>iii',*a.values)
        if kind==SET_MODE:
            if len(a.values)!=1: p.error('mode requires 0, 1 or 2')
            data=bytes(a.values)
        sock.sendall(frame(kind,seq,data)); print('ACK:',await_message(sock,ACK,seq).hex())
except KeyboardInterrupt:
    pass
finally:
    sock.close()
