"""Server-side HTTP adapter; the C core remains the command router.

Run from server/: python3 web_gateway.py --config config/server.conf
Only HTTP APIs are exposed; the web frontend is a separate project.
Each authenticated User account owns one TCP connection to the C core.
"""
import argparse
import asyncio
import base64
import contextlib
import hashlib
import hmac
import math
from pathlib import Path
import struct
import sys
import time
from aiohttp import web

from protocol import (
    HEADER, frame, AUTH_CHALLENGE, AUTH_REQ, AUTH_RES, TAKEOFF, LAND, RTL,
    GOTO, ARM, WAYPOINT, ACK, PUSH, SUBSCRIBE, PING, PONG,
    GET_STATUS, STATUS, EVENT, ERROR,
)

class GatewayError(Exception):
    def __init__(self, message, status=503, code=None):
        super().__init__(message)
        self.status = status
        self.code = code


def read_settings(path):
    settings = {}
    for line in Path(path).read_text(encoding='utf-8').splitlines():
        line = line.strip()
        if line and not line.startswith('#'):
            key, value = line.split('=', 1)
            settings[key.strip()] = value.strip()
    return settings


def read_accounts(path):
    accounts = {}
    for line in Path(path).read_text(encoding='utf-8').splitlines():
        if not line.strip() or line.lstrip().startswith('#'):
            continue
        identity, role, salt, key = line.split()
        if role == '2':
            accounts[identity] = (bytes.fromhex(salt), bytes.fromhex(key))
    return accounts


def battery_percent(battery_mv):
    """1S LiPo 3300..4200mV, 3S 10500..12600mV; giong uav_proto_battery_percent."""
    if battery_mv == 0:
        return 0
    if battery_mv < 5000:
        pct = (battery_mv - 3300.0) / 9.0
    else:
        pct = (battery_mv - 10500.0) / 21.0
    return int(max(0.0, min(100.0, pct)) + 0.5)


def decode_telemetry(data, seq=0, home=None):
    if len(data) != 52:
        raise ValueError('invalid telemetry size')
    stamp, lat_e7, lon_e7, alt_cm = struct.unpack_from('>Qiii', data)
    roll, pitch, yaw, heading, speed, battery = struct.unpack_from('>hhHHHH', data, 20)
    mode, flags, satellites, rssi = struct.unpack_from('>BBBb', data, 32)
    temp, humidity, pressure, pm25, wind = struct.unpack_from('>hHHHH', data, 36)
    x_cm, y_cm = struct.unpack_from('>hh', data, 46)
    local_pos_valid = bool(flags & 0x10)
    lat, lon = lat_e7 / 1e7, lon_e7 / 1e7
    home_lat, home_lon = home or (0, 0)
    # mode preserves the original web's display enum; flight_mode is the v1 enum.
    legacy_mode = 2 if mode == 3 else 3 if mode == 6 else 0 if mode == 0 else 1
    if local_pos_valid:
        # Optical-flow local position in cm; GPS fields stay zero on GPS-less UAV.
        dx_cm, dy_cm = float(x_cm), float(y_cm)
    else:
        dx_cm = (lon - home_lon) * 11132000 * math.cos(math.radians(home_lat))
        dy_cm = (lat - home_lat) * 11132000
    return {
        'seq': seq, 'timestamp_ms': stamp, 'lat': lat, 'lon': lon,
        'alt': alt_cm / 100, 'roll': roll / 100, 'pitch': pitch / 100,
        'yaw': yaw / 100, 'heading': heading / 100, 'speed': speed / 100,
        'battery_mv': battery, 'battery': battery_percent(battery),
        'mode': legacy_mode, 'flight_mode': mode, 'flags': flags,
        'satellites': satellites, 'rssi': rssi, 'temperature': temp / 100,
        'humidity': humidity / 100, 'pressure_hpa': pressure / 10,
        'pm25': pm25, 'wind': wind / 100,
        'x_cm': x_cm if local_pos_valid else 0,
        'y_cm': y_cm if local_pos_valid else 0,
        'local_pos_valid': local_pos_valid,
        'dx_cm': dx_cm,
        'dy_cm': dy_cm,
    }


def number(data, name, minimum, maximum, default=None):
    value = data.get(name, default)
    if isinstance(value, bool) or not isinstance(value, (int, float)):
        raise GatewayError(f'{name} must be a number', 400)
    try:
        finite = math.isfinite(value)
    except OverflowError:
        finite = False
    if not finite or not minimum <= value <= maximum:
        raise GatewayError(f'{name} outside [{minimum}, {maximum}]', 400)
    return value


def encode_command(data, legacy=False):
    if not isinstance(data, dict):
        raise GatewayError('JSON object required', 400)
    ignored = []
    if legacy:
        if 'action' in data:
            action = data['action']
            if isinstance(action, bool) or not isinstance(action, int) or action not in (1, 2, 3, 4):
                raise GatewayError('action must be 1=takeoff, 2=land, 3=rtl, 4=arm', 400)
            return {1: TAKEOFF, 2: LAND, 3: RTL, 4: ARM}[action], b'', ignored
        command = 'waypoint'
        if 'speed' in data:
            number(data, 'speed', 0, 100)
            ignored.append('speed: protocol v1 waypoint has no speed field')
    else:
        command = data.get('command')
    simple = {'takeoff': TAKEOFF, 'land': LAND, 'rtl': RTL, 'arm': ARM}
    if isinstance(command, str) and command in simple:
        return simple[command], b'', ignored
    if command in ('goto', 'waypoint'):
        lat = round(number(data, 'lat', -90, 90) * 1e7)
        lon = round(number(data, 'lon', -180, 180) * 1e7)
        alt = round(number(data, 'alt', 0, 10000) * 100)
        if command == 'goto':
            return GOTO, struct.pack('>iii', lat, lon, alt), ignored
        return WAYPOINT, struct.pack('>HiiiHHI', 1, lat, lon, alt, 0, 0, 100), ignored
    raise GatewayError('unknown command', 400)


async def receive(reader):
    magic, version, kind, seq, size = HEADER.unpack(await reader.readexactly(12))
    if magic != 0xbeef or version != 1 or size > 65535:
        raise GatewayError('invalid frame from C core', 502)
    return kind, seq, await reader.readexactly(size)


class Session:
    """One User account -> one TCP connection; seq separates concurrent web requests."""
    def __init__(self, gateway, identity, key):
        self.gateway, self.identity, self.key = gateway, identity, key
        self.reader = self.writer = self.reader_task = None
        self.send_lock = asyncio.Lock()
        self.pending = {}
        self.seq = 2
        self.sample = None
        self.home = None
        self.available = False
        self.sample_at = 0
        self.last_access = time.monotonic()
        self.closed = False

    async def start(self):
        async def handshake():
            self.reader, self.writer = await asyncio.open_connection(self.gateway.host, self.gateway.port)
            kind, _, nonce = await receive(self.reader)
            if kind != AUTH_CHALLENGE or len(nonce) != 16:
                raise GatewayError('invalid authentication challenge', 502)
            name = self.identity.encode('ascii')
            payload = bytes([2, len(name)]) + name + hashlib.sha256(nonce + self.key).digest()
            await self.send(AUTH_REQ, 1, payload)
            kind, seq, payload = await receive(self.reader)
            if kind != AUTH_RES or seq != 1 or len(payload) != 18 or payload[:2] != b'\0\0':
                raise GatewayError('C core rejected User authentication', 502)
        try:
            await asyncio.wait_for(handshake(), 5)
            self.reader_task = asyncio.create_task(self.read_loop())
            await self.send(SUBSCRIBE, 2, struct.pack('>IB', 1, 0))
            await self.request(GET_STATUS, b'', STATUS)
        except BaseException:
            await self.close()
            raise

    async def send(self, kind, seq, payload=b''):
        async with self.send_lock:
            if self.closed or self.writer is None:
                raise GatewayError('C core disconnected')
            self.writer.write(frame(kind, seq, payload))
            await asyncio.wait_for(self.writer.drain(), 2)

    async def request(self, kind, payload=b'', response=ACK):
        if self.closed:
            raise GatewayError('C core disconnected')
        if len(self.pending) >= 32:
            raise GatewayError('too many pending requests', 429)
        self.seq = (self.seq + 1) & 0xffffffff or 1
        seq = self.seq
        future = asyncio.get_running_loop().create_future()
        self.pending[seq] = (response, future)
        try:
            await self.send(kind, seq, payload)
            return await asyncio.wait_for(future, self.gateway.command_timeout)
        except asyncio.TimeoutError as exc:
            raise GatewayError('no ACK/response from UAV before timeout', 504) from exc
        except (OSError, asyncio.IncompleteReadError) as exc:
            self.available = False
            raise GatewayError('C core disconnected') from exc
        finally:
            self.pending.pop(seq, None)
            if not future.done():
                future.cancel()
            elif not future.cancelled():
                # Retrieve any failure also when send() failed before awaiting future.
                future.exception()

    def update_sample(self, payload, seq=0):
        if len(payload) != 52:
            raise GatewayError('invalid telemetry payload', 502)
        lat, lon = struct.unpack_from('>ii', payload, 8)
        if payload[33] & 3 == 3 and self.home is None:
            self.home = (lat / 1e7, lon / 1e7)
        self.sample = decode_telemetry(payload, seq, self.home)
        self.available = True
        self.sample_at = time.monotonic()

    def snapshot(self):
        age = time.monotonic() - self.sample_at
        if self.closed or not self.available or self.sample is None or age > self.gateway.fresh_seconds:
            raise GatewayError('UAV offline or no fresh telemetry', 503, 11)
        return {**self.sample, 'online': True, 'age_ms': round(age * 1000)}

    async def read_loop(self):
        try:
            while True:
                kind, seq, payload = await receive(self.reader)
                if kind == PING:
                    if payload:
                        raise GatewayError('invalid heartbeat', 502)
                    await self.send(PONG, seq)
                elif kind == PUSH:
                    self.update_sample(payload, seq)
                elif kind == EVENT:
                    if len(payload) < 11 or len(payload) != 11 + payload[10]:
                        raise GatewayError('invalid event', 502)
                    code = struct.unpack_from('>H', payload)[0]
                    if code in (1, 5):
                        self.available = False
                    if code in (1, 2):
                        self.home = None
                elif kind == STATUS:
                    if len(payload) != 55:
                        raise GatewayError('invalid status', 502)
                    if payload[:2] == b'\0\0':
                        self.update_sample(payload[2:54])
                    else:
                        self.available = False
                    self.complete(seq, kind, payload)
                elif kind in (ACK, ERROR):
                    self.complete(seq, kind, payload)
        except asyncio.CancelledError:
            raise
        except (OSError, asyncio.IncompleteReadError, GatewayError, ValueError) as exc:
            print(f'[web] User {self.identity}: backend disconnected ({type(exc).__name__})', file=sys.stderr)
        finally:
            self.closed = True
            self.available = False
            for _, future in self.pending.values():
                if not future.done():
                    future.set_exception(GatewayError('C core disconnected'))
            if self.writer:
                self.writer.close()

    def complete(self, seq, kind, payload):
        entry = self.pending.get(seq)
        if not entry:
            return
        expected, future = entry
        if future.done():
            return
        if kind == ERROR:
            if len(payload) < 3 or len(payload) != 3 + payload[2]:
                future.set_exception(GatewayError('malformed backend error', 502))
                return
            code = struct.unpack_from('>H', payload)[0]
            future.set_exception(GatewayError(payload[3:].decode('ascii', errors='replace'), 503 if code == 11 else 409, code))
            return
        if kind != expected:
            return
        if kind == ACK:
            if len(payload) != 7 or struct.unpack_from('>I', payload, 3)[0] != seq:
                future.set_exception(GatewayError('invalid ACK', 502))
            else:
                status, cmd = struct.unpack_from('>HB', payload)
                if status:
                    future.set_exception(GatewayError('UAV rejected command', 409, status))
                else:
                    future.set_result({'ok': True, 'seq': seq, 'command_type': cmd, 'status': 0})
        else:
            future.set_result(payload)

    async def close(self):
        self.closed = True
        if self.writer:
            self.writer.close()
        if self.reader_task:
            self.reader_task.cancel()
            with contextlib.suppress(asyncio.CancelledError):
                await self.reader_task
        if self.writer:
            with contextlib.suppress(OSError):
                await self.writer.wait_closed()


class Gateway:
    def __init__(self, config, host, port=None):
        cfg = read_settings(config)
        self.host = host
        self.port = port or int(cfg.get('tcp_port', 8080))
        self.command_timeout = int(cfg.get('command_ms', 5000)) / 1000 + 2
        self.fresh_seconds = int(cfg.get('timeout_ms', 6000)) / 1000
        self.accounts = read_accounts(cfg.get('accounts', 'config/accounts.txt'))
        self.sessions = {}
        self.lock = asyncio.Lock()

    def credentials(self, request):
        try:
            scheme, encoded = request.headers.get('Authorization', '').split(' ', 1)
            if scheme.lower() != 'basic':
                raise ValueError()
            identity, password = base64.b64decode(encoded, validate=True).decode('utf-8').split(':', 1)
            salt, key = self.accounts[identity]
            if not hmac.compare_digest(hashlib.sha256(salt + password.encode()).digest(), key):
                raise ValueError()
            return identity, key
        except (ValueError, KeyError, UnicodeError):
            raise web.HTTPUnauthorized(headers={'WWW-Authenticate': 'Basic realm="UAV server", charset="UTF-8"'}, text='User authentication required')

    async def session_for(self, request):
        # HTTP Basic is checked on every request; no separate cookie/login system.
        identity, key = self.credentials(request)
        async with self.lock:
            session = self.sessions.get(identity)
            if session and not session.closed:
                session.last_access = time.monotonic()
                return session
            if session:
                await session.close()
                self.sessions.pop(identity)
            if len(self.sessions) >= 64:
                raise GatewayError('too many connected Users', 503)
            session = Session(self, identity, key)
            try:
                await session.start()
            except (OSError, asyncio.IncompleteReadError, asyncio.TimeoutError) as exc:
                raise GatewayError('cannot connect to C core') from exc
            self.sessions[identity] = session
            return session

    async def reap(self):
        while True:
            await asyncio.sleep(30)
            now = time.monotonic()
            for sid, session in list(self.sessions.items()):
                if session.closed or now - session.last_access > 900:
                    self.sessions.pop(sid, None)
                    await session.close()


STATE = web.AppKey('uav_gateway', Gateway)


@web.middleware
async def browser_session(request, handler):
    origin = request.headers.get('Origin')
    allowed = origin and origin in (f'{request.scheme}://{request.host}', request.app[STATE].web_origin)
    try:
        if origin and not allowed:
            raise GatewayError('web origin is not allowed', 403)
        if request.method == 'OPTIONS':
            response = web.Response(status=204, headers={
                'Access-Control-Allow-Methods': 'GET, POST, OPTIONS',
                'Access-Control-Allow-Headers': 'Authorization, Content-Type',
            })
        else:
            request['session'] = await request.app[STATE].session_for(request)
            response = await handler(request)
    except GatewayError as exc:
        response = web.json_response({'ok': False, 'error': str(exc), 'code': exc.code}, status=exc.status)
    except web.HTTPException as exc:
        response = exc
    if not response.prepared:
        response.headers['Cache-Control'] = 'no-store'
        if allowed:
            response.headers['Access-Control-Allow-Origin'] = origin
            response.headers['Access-Control-Allow-Credentials'] = 'true'
            response.headers['Vary'] = 'Origin'
    return response


async def json_body(request):
    if request.content_type != 'application/json':
        raise GatewayError('Content-Type application/json required', 415)
    try:
        return await request.json()
    except (ValueError, UnicodeError) as exc:
        raise GatewayError('invalid JSON', 400) from exc


async def get_telemetry(request):
    return web.json_response(request['session'].snapshot())


async def execute(session, data, legacy=False):
    kind, payload, ignored = encode_command(data, legacy)
    result = await session.request(kind, payload)
    if ignored:
        result['warnings'] = ignored
    return result


async def command(request):
    result = await execute(request['session'], await json_body(request), request.path == '/api/waypoint')
    return web.json_response(result)


def create_app(config='config/server.conf', core_host='127.0.0.1', core_port=None, web_origin=None):
    app = web.Application(middlewares=[browser_session], client_max_size=16384)
    app[STATE] = Gateway(config, core_host, core_port)
    app[STATE].web_origin = web_origin
    app.add_routes([
        web.get('/api/telemetry', get_telemetry),
        web.post('/api/waypoint', command), web.post('/api/command', command),
    ])

    async def lifecycle(application):
        gateway = application[STATE]
        reaper = asyncio.create_task(gateway.reap())
        yield
        reaper.cancel()
        with contextlib.suppress(asyncio.CancelledError):
            await reaper
        await asyncio.gather(*(s.close() for s in gateway.sessions.values()))
        gateway.sessions.clear()

    app.cleanup_ctx.append(lifecycle)
    return app


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--config', default='config/server.conf')
    parser.add_argument('--core-host', default='127.0.0.1')
    parser.add_argument('--core-port', type=int)
    parser.add_argument('--host', default='127.0.0.1')
    parser.add_argument('--port', type=int, default=8090)
    parser.add_argument('--web-origin', help='Allowed frontend origin, e.g. http://localhost:5173')
    args = parser.parse_args()
    web.run_app(create_app(args.config, args.core_host, args.core_port, args.web_origin), host=args.host, port=args.port, access_log=None)


if __name__ == '__main__':
    main()
