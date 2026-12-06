"""Exercise server-side HTTP/WS against the real C core and a fake protocol peer.

Only server code is under test; no ESP32 firmware or web source is modified.
"""
import asyncio
import base64
import hashlib
from pathlib import Path
import socket
import struct
import subprocess
import sys
import tempfile
from aiohttp import ClientSession, CookieJar, web

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
from web_gateway import create_app, STATE
from tools.protocol_v1 import (
    HEADER, frame, AUTH_CHALLENGE, AUTH_REQ, AUTH_RES, TAKEOFF, LAND, ARM,
    WAYPOINT, ACK, TELEMETRY, PING, PONG, telemetry, SALT,
)
AUTH = {'Authorization': 'Basic ' + base64.b64encode(b'operator:user-demo').decode()}


def free_port(kind):
    with socket.socket(socket.AF_INET, kind) as sock:
        sock.bind(('127.0.0.1', 0))
        return sock.getsockname()[1]


async def receive(reader):
    magic, version, kind, seq, size = HEADER.unpack(await reader.readexactly(12))
    assert magic == 0xbeef and version == 1 and size <= 65535
    return kind, seq, await reader.readexactly(size)


async def main():
    tcp_port, udp_port = free_port(socket.SOCK_STREAM), free_port(socket.SOCK_DGRAM)
    page_hash = hashlib.sha256((ROOT / 'web/web_client.html').read_bytes()).digest()
    with tempfile.TemporaryDirectory() as temp:
        config = Path(temp) / 'server.conf'
        config.write_text(f'tcp_port={tcp_port}\nudp_port={udp_port}\nping_ms=200\ntimeout_ms=1600\ncommand_ms=500\naccounts={ROOT}/config/accounts.txt\nlog={temp}/telemetry.csv\n')
        with open(Path(temp) / 'core.log', 'w') as log:
            proc = subprocess.Popen([str(ROOT / 'bin/uav_server'), str(config)], cwd=ROOT, stderr=log)
            runner = None
            peer_writer = None
            uav_task = None
            udp = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
            try:
                for _ in range(100):
                    try:
                        peer_reader, peer_writer = await asyncio.open_connection('127.0.0.1', tcp_port)
                        break
                    except OSError:
                        await asyncio.sleep(.03)
                kind, _, nonce = await receive(peer_reader)
                assert kind == AUTH_CHALLENGE
                key = hashlib.sha256(bytes.fromhex(SALT) + b'uav-demo').digest()
                payload = b'\x01\x05uav01' + hashlib.sha256(nonce + key).digest()
                peer_writer.write(frame(AUTH_REQ, 1, payload)); await peer_writer.drain()
                kind, _, response = await receive(peer_reader)
                assert kind == AUTH_RES and response[:2] == b'\0\0'
                token = response[2:]
                received_commands = []
                async def uav_peer():
                    try:
                        while True:
                            kind, seq, payload = await receive(peer_reader)
                            if kind == PING:
                                peer_writer.write(frame(PONG, seq))
                            else:
                                received_commands.append((kind, seq, payload))
                                # Deliberately reject LAND to verify no fake success.
                                status = 12 if kind == LAND else 0
                                peer_writer.write(frame(ACK, seq, struct.pack('>HBI', status, kind, seq)))
                            await peer_writer.drain()
                    except (asyncio.IncompleteReadError, ConnectionError):
                        pass
                uav_task = asyncio.create_task(uav_peer())
                app = create_app(str(config), core_port=tcp_port)
                runner = web.AppRunner(app)
                await runner.setup()
                site = web.TCPSite(runner, '127.0.0.1', 0)
                await site.start()
                port = site._server.sockets[0].getsockname()[1]
                base = f'http://127.0.0.1:{port}'
                async with ClientSession(cookie_jar=CookieJar(unsafe=True)) as client:
                    async with client.get(base) as response:
                        assert response.status == 401 and 'WWW-Authenticate' in response.headers
                    async with client.get(base, headers={'Authorization': 'Basic '+base64.b64encode(b'operator:wrong').decode()}) as response:
                        assert response.status == 401
                    async with client.get(base, headers=AUTH) as response:
                        assert response.status == 200
                        assert hashlib.sha256(await response.read()).digest() == page_hash
                        cookie = response.headers.get('Set-Cookie', '')
                        assert 'HttpOnly' in cookie and 'SameSite=Strict' in cookie
                    async with client.get(base+'/api/telemetry') as response:
                        assert response.status == 503, await response.text()
                    # No telemetry fabricated by the gateway; inject exactly one real sample.
                    data = telemetry(timestamp=1234, lat=100, lon=200, alt=1500, flags=3)
                    udp.sendto(frame(TELEMETRY, 1, token+data), ('127.0.0.1', udp_port))
                    for _ in range(50):
                        async with client.get(base+'/api/telemetry') as response:
                            if response.status == 200:
                                sample = await response.json(); break
                        await asyncio.sleep(.02)
                    else: raise AssertionError('telemetry did not reach HTTP')
                    assert sample['alt'] == 15 and sample['lat'] == .00001 and sample['battery_mv'] == 12000
                    # Existing HTML endpoints remain usable without editing its JS.
                    async with client.post(base+'/api/waypoint', json={'lat':.00003,'lon':.00004,'alt':20,'speed':1.2}) as response:
                        assert response.status == 200, await response.text()
                        result = await response.json()
                        assert result['ok'] and 'warnings' in result
                    assert received_commands[-1][0] == WAYPOINT
                    assert struct.unpack('>HiiiHHI', received_commands[-1][2]) == (1,300,400,2000,0,0,100)
                    async with client.post(base+'/api/command', json={'command':'arm'}) as response:
                        assert response.status == 200
                    assert received_commands[-1][0] == ARM
                    async with client.post(base+'/api/waypoint', json={'action':2}) as response:
                        assert response.status == 409
                        assert (await response.json())['code'] == 12
                    before = len(received_commands)
                    for body in ({'lat':91,'lon':0,'alt':1}, {'action':True}, [], {'lat':0,'lon':0,'alt':float('nan')}):
                        async with client.post(base+'/api/waypoint', json=body) as response:
                            assert response.status == 400
                    assert len(received_commands) == before
                    async with client.post(base+'/api/command', json={'command':'arm'}, headers={'Origin':'http://other.invalid'}) as response:
                        assert response.status == 403
                    async with client.get(base+'/api/history') as response:
                        assert response.status == 200
                        samples = (await response.json())['samples']
                        assert len(samples) == 1 and samples[0]['timestamp_ms'] == 1234
                    # Two simultaneous browser sessions; no shared ACK futures.
                    async with ClientSession(cookie_jar=CookieJar(unsafe=True)) as second:
                        async with second.get(base, headers=AUTH) as response:
                            assert response.status == 200
                        assert len(app[STATE].sessions) == 2
                        first_reply, second_reply = await asyncio.gather(
                            client.post(base+'/api/command', json={'command':'takeoff'}),
                            second.post(base+'/api/command', json={'command':'arm'}),
                        )
                        async with first_reply, second_reply:
                            assert first_reply.status == second_reply.status == 200
                            assert (await first_reply.json())['command_type'] == TAKEOFF
                            assert (await second_reply.json())['command_type'] == ARM
                    async with client.ws_connect(base+'/ws', origin=base) as ws:
                        message = await ws.receive_json(timeout=2)
                        assert message['type'] == 'connected'
                        await ws.send_json({'id':'takeoff-1','command':'takeoff'})
                        for _ in range(10):
                            message = await ws.receive_json(timeout=2)
                            if message['type'] == 'ack': break
                        assert message['id'] == 'takeoff-1' and message['status'] == 0
                        udp.sendto(frame(TELEMETRY,2,token+telemetry(timestamp=2222,alt=1600)),('127.0.0.1',udp_port))
                        for _ in range(10):
                            message = await ws.receive_json(timeout=2)
                            if message['type']=='telemetry' and message['data']['timestamp_ms']==2222: break
                        assert message['data']['alt']==16
                        await ws.send_str('invalid json')
                        message=await ws.receive_json(timeout=2)
                        assert message['type']=='error'
                    # PONG survives across multiple heartbeat periods.
                    await asyncio.sleep(.8)
                    async with client.get(base+'/api/status') as response:
                        assert response.status == 200
                    peer_writer.close(); await peer_writer.wait_closed()
                    await asyncio.sleep(.05)
                    async with client.get(base+'/api/telemetry') as response:
                        assert response.status == 503
                    async with client.post(base+'/api/waypoint', json={'action':1}) as response:
                        assert response.status == 503 and (await response.json())['code']==11
                    # Core restart/failure invalidates sessions and never returns stale data.
                    proc.terminate(); assert await asyncio.to_thread(proc.wait,3)==0
                    await asyncio.sleep(.05)
                    async with client.get(base+'/api/telemetry') as response:
                        assert response.status in (401,503)
                print('PASS: unchanged web HTML, login, per-browser sessions, HTTP telemetry, command/ACK/rejection, validation, history, WebSocket push/ACK, heartbeat, UAV/core offline')
            finally:
                udp.close()
                if peer_writer: peer_writer.close()
                if uav_task:
                    uav_task.cancel()
                    try: await uav_task
                    except asyncio.CancelledError: pass
                if runner: await runner.cleanup()
                if proc.poll() is None:
                    proc.terminate(); await asyncio.to_thread(proc.wait,3)
        assert hashlib.sha256((ROOT/'web/web_client.html').read_bytes()).digest()==page_hash

if __name__ == '__main__':
    asyncio.run(main())
