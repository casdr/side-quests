#!/usr/bin/env python3
"""A made-up Home Assistant for trying the Mac build and taking screenshots.

    python3 dev/mock-ha.py                 # listens on 127.0.0.1:8124
    HA_CONFIG=dev/demo.ini build/mac/ha-dashboard

It serves dashboard.yaml as /local/ps4-dashboard.yaml and makes up a state
for every entity in it, by domain: lights, speakers playing music,
thermostats, covers, the weather and its forecast, a made-up agenda, and
coloured squares for album covers and camera pictures. Lights, fans,
switches, covers and play/pause respond to the buttons, and every change
goes out over the websocket. Standard library only; nothing is real.
"""
import base64
import colorsys
import hashlib
import json
import struct
import sys
import threading
import zlib
from datetime import datetime, timedelta
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from zoneinfo import ZoneInfo

PORT = int(sys.argv[1]) if len(sys.argv) > 1 else 8124
ROOT = Path(__file__).resolve().parent.parent
TZ = ZoneInfo("Europe/Amsterdam")

TRACKS = [
    ("Blue in Green", "Miles Davis", "Kind of Blue"),
    ("Clair de Lune", "Claude Debussy", "Suite bergamasque"),
    ("Teardrop", "Massive Attack", "Mezzanine"),
    ("Harvest Moon", "Neil Young", "Harvest Moon"),
]
STATIONS = ["Radio Jazz", "Classic FM", "Indie Mix", "Lo-fi Beats"]

states = {}
lock = threading.Lock()
sockets = []  # open websockets, for pushing changes


def now():
    return datetime.now(TZ)


def compact(obj):
    """JSON without spaces, as Home Assistant sends it."""
    return json.dumps(obj, separators=(",", ":"), ensure_ascii=False).encode()


def iso(t):
    return t.isoformat(timespec="seconds")


def made_up(entity_id, n):
    """A believable state and attributes for entity_id; n varies the choice."""
    domain, name = entity_id.split(".", 1)
    a = {"friendly_name": name.replace("_", " ").capitalize()}
    if domain == "light":
        return ("on" if n % 3 != 1 else "off"), {**a, "brightness": 180}
    if domain in ("fan", "switch", "input_boolean"):
        return "off", a
    if domain == "cover":
        return ("open", {**a, "current_position": 100}) if n % 2 == 0 else ("closed", {**a, "current_position": 0})
    if domain == "climate":
        return "heat", {**a, "current_temperature": 20.5 + n % 3 * 0.5, "temperature": 21,
                        "hvac_action": "heating" if n % 2 == 0 else "idle", "current_humidity": 48,
                        "hvac_modes": ["off", "heat"], "preset_modes": ["home", "away", "sleep"],
                        "preset_mode": "home", "target_temp_step": 0.5, "min_temp": 5, "max_temp": 30}
    if domain == "media_player":
        title, artist, album = TRACKS[n % len(TRACKS)]
        playing = n % 2 == 0
        return ("playing" if playing else "paused"), {
            **a, "media_title": title, "media_artist": artist, "media_album_name": album,
            "volume_level": 0.25, "source_list": STATIONS, "shuffle": False, "repeat": "off",
            "group_members": [entity_id], "entity_picture": f"/api/media_player_proxy/{entity_id}",
            "media_duration": 312, "media_position": 95, "media_position_updated_at": iso(now())}
    if domain == "weather":
        return "partlycloudy", {**a, "temperature": 7.4}
    if domain == "sensor" and "rain" in name:
        return iso(now() + timedelta(hours=2)), {**a, "device_class": "timestamp"}
    if domain == "sensor" and "humidity" in name:
        return "48", {**a, "unit_of_measurement": "%"}
    if domain == "sensor":
        return "9.1", {**a, "unit_of_measurement": "°C"}
    if domain in ("event", "input_button"):
        return iso(now() - timedelta(days=1)), a
    if domain == "lock":
        return "locked", a
    if domain == "camera":
        return "idle", {**a, "entity_picture": f"/api/camera_proxy/{entity_id}"}
    return "on", a


def state(entity_id):
    with lock:
        if entity_id not in states:
            s, a = made_up(entity_id, len(states))
            states[entity_id] = {"entity_id": entity_id, "state": s, "attributes": a,
                                 "last_changed": iso(now()), "last_updated": iso(now())}
        return states[entity_id]


def change(entity_id, new_state, **attrs):
    s = state(entity_id)
    with lock:
        s["state"] = new_state
        s["attributes"].update(attrs)
        event = {"c": {entity_id: {"+": {"s": new_state, "a": attrs}}}}
        for ws in list(sockets):
            ws.event(event)


def call(service, body):
    domain, action = service.split("/", 1)
    ids = body.get("entity_id", [])
    for eid in [ids] if isinstance(ids, str) else ids:
        cur = state(eid)["state"]
        if action in ("turn_on", "turn_off", "toggle"):
            on = action == "turn_on" or (action == "toggle" and cur == "off")
            change(eid, "on" if on else "off")
        elif action in ("open_cover", "close_cover"):
            opened = action == "open_cover"
            change(eid, "open" if opened else "closed", current_position=100 if opened else 0)
        elif action == "media_play_pause":
            change(eid, "paused" if cur == "playing" else "playing")
        elif action == "volume_set":
            change(eid, cur, volume_level=body.get("volume_level", 0.25))


def agenda(body):
    """Made-up events over the asked days, on the asked calendars."""
    cals = body.get("entity_id", [])
    start = datetime.fromisoformat(body["start_date_time"]).replace(tzinfo=TZ)
    plan = [  # day, start, hours, summary, which calendar
        (0, None, 0, "Market day", 0), (0, "10:00", 1, "Yoga in the park", 0),
        (0, "13:00", 1, "Lunch with Sam", 0), (0, "19:30", 2, "Pizza night", 0),
        (1, None, 0, "Paper bin out", 0), (1, "09:00", 0.5, "Standup", 1),
        (1, "11:30", 1, "Design review", 1), (1, "15:00", 1, "Dentist", 0),
        (2, "08:45", 1, "Coffee with Alex", 1), (2, "17:30", 1.5, "Gym", 0),
        (3, "21:00", 2, "Movie night", 0), (4, "12:00", 2, "Birthday lunch", 0),
        (5, "10:00", 3, "Bike ride", 0), (6, None, 0, "Family visit", 0),
    ]
    out = {c: {"events": []} for c in cals}
    for week in range(0, 14, 7):
        for day, at, hours, summary, cal in plan:
            if not cals:
                break
            d = start + timedelta(days=week + day)
            if at:
                h, m = map(int, at.split(":"))
                t = d.replace(hour=h, minute=m)
                ev = {"start": iso(t), "end": iso(t + timedelta(hours=hours))}
            else:
                ev = {"start": d.date().isoformat(), "end": (d + timedelta(days=1)).date().isoformat()}
            out[cals[min(cal, len(cals) - 1)]]["events"].append({**ev, "summary": summary})
    return {"changed_states": [], "service_response": out}


def forecast(body):
    eid = body.get("entity_id", "weather.home")
    eid = eid[0] if isinstance(eid, list) else eid
    t = now().replace(minute=0, second=0, microsecond=0)
    if body.get("type") == "hourly":
        conds = ["partlycloudy", "cloudy", "rainy", "pouring", "rainy", "cloudy"] + ["clear-night"] * 6 + ["partlycloudy"] * 12
        rain = [0, 0, 0.6, 2.4, 1.1, 0.1] + [0] * 18
        items = [{"datetime": iso(t + timedelta(hours=i)), "condition": c, "temperature": 7 - i // 3,
                  "precipitation": r} for i, (c, r) in enumerate(zip(conds, rain))]
    else:
        week = [("rainy", 9, 3, 80), ("partlycloudy", 8, 2, 20), ("sunny", 10, 1, 0), ("cloudy", 7, 3, 30),
                ("snowy", 2, -2, 60), ("lightning-rainy", 11, 6, 90), ("fog", 6, 2, 10)]
        t = t.replace(hour=12)
        items = [{"datetime": iso(t + timedelta(days=i)), "condition": c, "temperature": hi, "templow": lo,
                  "precipitation_probability": p} for i, (c, hi, lo, p) in enumerate(week)]
    return {"changed_states": [], "service_response": {eid: {"forecast": items}}}


def picture(key, size=320):
    """A PNG square in a colour picked from key, lighter towards the top."""
    hue = int(hashlib.md5(key.encode()).hexdigest()[:4], 16) / 0xFFFF
    rows = []
    for y in range(size):
        r, g, b = colorsys.hls_to_rgb(hue, 0.65 - 0.35 * y / size, 0.55)
        rows.append(b"\0" + bytes((int(r * 255), int(g * 255), int(b * 255))) * size)
    def chunk(kind, data):
        c = kind + data
        return struct.pack(">I", len(data)) + c + struct.pack(">I", zlib.crc32(c))
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", size, size, 8, 2, 0, 0, 0))
            + chunk(b"IDAT", zlib.compress(b"".join(rows))) + chunk(b"IEND", b""))


class Socket:
    """One websocket: Home Assistant's auth, subscribe_entities and ping."""

    def __init__(self, handler):
        self.r, self.w = handler.rfile, handler.wfile
        self.send_lock = threading.Lock()

    def send(self, obj):
        data = compact(obj)
        n = len(data)
        head = bytes([0x81, n]) if n < 126 else (
            bytes([0x81, 126]) + struct.pack(">H", n) if n < 65536 else bytes([0x81, 127]) + struct.pack(">Q", n))
        with self.send_lock:
            self.w.write(head + data)
            self.w.flush()

    def event(self, ev):
        try:
            self.send({"id": 1, "type": "event", "event": ev})
        except OSError:
            pass

    def recv(self):
        head = self.r.read(2)
        if len(head) < 2:
            return None
        op, n = head[0] & 15, head[1] & 127
        if n == 126:
            n = struct.unpack(">H", self.r.read(2))[0]
        elif n == 127:
            n = struct.unpack(">Q", self.r.read(8))[0]
        mask = self.r.read(4) if head[1] & 128 else b"\0\0\0\0"
        data = bytes(b ^ mask[i & 3] for i, b in enumerate(self.r.read(n)))
        if op == 8:
            return None
        return json.loads(data) if op == 1 else {}

    def run(self):
        self.send({"type": "auth_required", "ha_version": "2026.12.0"})
        while (msg := self.recv()) is not None:
            kind = msg.get("type")
            if kind == "auth":
                self.send({"type": "auth_ok", "ha_version": "2026.12.0"})
            elif kind == "subscribe_entities":
                self.send({"id": msg["id"], "type": "result", "success": True, "result": None})
                full = {eid: {"s": s["state"], "a": s["attributes"]}
                        for eid in msg.get("entity_ids", []) for s in [state(eid)]}
                with lock:
                    sockets.append(self)
                self.event({"a": full})
            elif kind == "ping":
                self.send({"id": msg["id"], "type": "pong"})
        with lock:
            if self in sockets:
                sockets.remove(self)


class Handler(BaseHTTPRequestHandler):
    def log_message(self, fmt, *args):
        sys.stderr.write("mock-ha: " + fmt % args + "\n")

    def reply(self, body, kind="application/json", status=200):
        if not isinstance(body, bytes):
            body = compact(body)
        self.send_response(status)
        self.send_header("Content-Type", kind)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self):
        path = self.path.split("?")[0]
        if path == "/api/websocket":
            key = self.headers.get("Sec-WebSocket-Key", "")
            accept = base64.b64encode(hashlib.sha1((key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11").encode()).digest())
            self.wfile.write(b"HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\n"
                             b"Connection: Upgrade\r\nSec-WebSocket-Accept: " + accept + b"\r\n\r\n")
            self.wfile.flush()
            Socket(self).run()
            self.close_connection = True
        elif path == "/api/config":
            self.reply({"time_zone": "Europe/Amsterdam", "version": "2026.12.0"})
        elif path.startswith("/api/states/"):
            self.reply(state(path.rsplit("/", 1)[1]))
        elif path.startswith(("/api/media_player_proxy/", "/api/camera_proxy/")):
            self.reply(picture(path), "image/png")
        elif path == "/local/ps4-dashboard.yaml":
            self.reply((ROOT / "dashboard.yaml").read_bytes(), "text/yaml")
        else:
            self.reply({"message": "Not found"}, status=404)

    def do_POST(self):
        path = self.path.split("?")[0]
        body = json.loads(self.rfile.read(int(self.headers.get("Content-Length", 0))) or b"{}")
        if path == "/api/services/calendar/get_events":
            self.reply(agenda(body))
        elif path == "/api/services/weather/get_forecasts":
            self.reply(forecast(body))
        elif path.startswith("/api/services/"):
            call(path[len("/api/services/"):], body)
            self.reply([])
        else:
            self.reply({"message": "Not found"}, status=404)


if __name__ == "__main__":
    print(f"mock Home Assistant on http://127.0.0.1:{PORT}")
    ThreadingHTTPServer(("127.0.0.1", PORT), Handler).serve_forever()
