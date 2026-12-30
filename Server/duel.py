"""Matchmaking and UDP relay for two-player duels."""
import asyncio
import os
import hashlib
import hmac
import json
import re
import secrets
import sqlite3
import ssl
import time

db = None
rooms, quick, routes, active, attempts = {}, {}, {}, {}, {}


def account(name, token):
    if not re.fullmatch(r"[a-zA-Z0-9_]{3,15}", name) or not re.fullmatch(r"[0-9a-f]{64}", token):
        raise ValueError("Pseudo ou clé non valide")
    fingerprint = hashlib.sha256(bytes.fromhex(token)).digest()
    row = db.execute("SELECT id, credential FROM accounts WHERE name=? COLLATE NOCASE", (name,)).fetchone()
    if row:
        if not hmac.compare_digest(row[1], fingerprint):
            raise ValueError("Pseudo déjà réservé")
        return row[0]
    with db:
        return db.execute("INSERT INTO accounts(name,credential) VALUES (?,?)", (name, fingerprint)).lastrowid


class Player:
    def __init__(self, uid, name, writer, build):
        self.uid, self.name, self.writer, self.build = uid, name, writer, build
        self.peer = self.address = None
        self.route, self.key = secrets.token_bytes(8), secrets.token_bytes(32)
        self.last = self.budget = 0
        self.second = -1
        self.room = None
        self.private = False

    def send(self, **data):
        self.writer.write((json.dumps(data, ensure_ascii=False) + "\n").encode())

    def match(self, other, private):
        secret = secrets.token_hex(32)
        for side, (me, peer) in enumerate(((self, other), (other, self))):
            me.peer, me.private = peer, private
            routes[me.route] = me
            me.send(event="match", side=side, peer=peer.name, secret=secret,
                    route=me.route.hex(), key=me.key.hex(), direct=private)

    def close(self):
        if active.get(self.uid) is self:
            active.pop(self.uid)
        if quick.get(self.build) is self:
            quick.pop(self.build)
        if rooms.get(self.room) is self:
            rooms.pop(self.room)
        routes.pop(self.route, None)
        if self.peer:
            peer, self.peer = self.peer, None
            routes.pop(peer.route, None)
            peer.peer = None
            peer.writer.close()


class Relay(asyncio.DatagramProtocol):
    def connection_made(self, transport):
        self.transport = transport

    def datagram_received(self, data, addr):
        # 8 byte random route, monotonic counter, opaque signed controller packet, MAC.
        if len(data) != 160:
            return
        me = routes.get(data[:8])
        if not me or not me.peer:
            return
        second = int(time.monotonic())
        if second != me.second:
            me.second, me.budget = second, 180
        if me.budget <= 0 or not hmac.compare_digest(hmac.digest(me.key, data[:-16], "sha256")[:16], data[-16:]):
            return
        counter = int.from_bytes(data[8:16], "little")
        if counter <= me.last:
            return
        me.last = counter
        me.budget -= 1
        if me.address != addr:
            me.address = addr
            if me.private:
                me.peer.send(event="endpoint", ip=addr[0], port=addr[1])
        if me.peer.address:
            self.transport.sendto(data[16:-16], me.peer.address)


async def client(reader, writer):
    player = None
    try:
        ip = writer.get_extra_info("peername")[0]
        now = int(time.monotonic() // 60)
        if len(attempts) > 4096:
            for k, v in list(attempts.items()):
                if v[0] != now:
                    del attempts[k]
            if len(attempts) > 4096:
                return
        window, count = attempts.get(ip, (now, 0))
        attempts[ip] = (now, count + 1 if window == now else 1)
        if attempts[ip][1] > 30 or len(active) >= 128:
            raise ValueError("Réessayez dans une minute")
        info = json.loads(await asyncio.wait_for(reader.readline(), 10))
        if not isinstance(info, dict) or not all(isinstance(info.get(k), str) for k in ("name", "token", "mode", "build", "code")):
            return
        name, build, mode = info["name"], info["build"], info["mode"]
        if not re.fullmatch("[0-9a-f]{64}", build) or mode not in ("create", "code", "quick"):
            raise ValueError("Version non reconnue")
        uid = account(name, info["token"])
        if uid in active:
            raise ValueError("Compte déjà connecté")
        player = active[uid] = Player(uid, name, writer, build)
        player.send(event="account", id=uid, name=name)
        if mode == "create":
            while True:
                code = secrets.token_hex(5).upper()
                if code not in rooms:
                    break
            rooms[code] = player
            player.room = code
            player.send(event="room", code=code)
        elif mode == "code":
            host = rooms.get(info["code"].upper())
            if not host:
                raise ValueError("Salon introuvable")
            if host.build != build:
                raise ValueError("Versions incompatibles")
            rooms.pop(host.room)
            host.match(player, True)
        elif build in quick:
            quick.pop(build).match(player, False)
        else:
            quick[build] = player
            player.send(event="waiting")
        await writer.drain()
        # A session owns its two routes only while both TLS connections live.
        for _ in range(360):
            line = await asyncio.wait_for(reader.readline(), 35)
            if line != b"ping\n":
                break
            player.send(event="pong")
            await writer.drain()
    except (ConnectionError, asyncio.TimeoutError, ssl.SSLError):
        pass
    except (ValueError, UnicodeError, RecursionError) as e:
        msg = str(e) if type(e) is ValueError and len(str(e)) < 60 else "Requête invalide"
        writer.write((json.dumps(dict(event="error", message=msg)) + "\n").encode())
    finally:
        if player:
            player.close()
        writer.close()


async def main():
    global db
    db = sqlite3.connect(os.environ.get("ITACHI_DB", "accounts.sqlite"))
    db.execute("CREATE TABLE IF NOT EXISTS accounts (id INTEGER PRIMARY KEY, name TEXT UNIQUE COLLATE NOCASE, credential BLOB NOT NULL)")
    tls = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    tls.minimum_version = ssl.TLSVersion.TLSv1_3
    tls.load_cert_chain(os.environ["ITACHI_CERT"], os.environ["ITACHI_KEY"])
    udp, _ = await asyncio.get_running_loop().create_datagram_endpoint(Relay, local_addr=("0.0.0.0", 39763))
    try:
        server = await asyncio.start_server(
            client, "0.0.0.0", 39762, ssl=tls, limit=2048, ssl_handshake_timeout=6
        )
        async with server:
            await server.serve_forever()
    finally:
        udp.close()


if __name__ == "__main__":
    asyncio.run(main())
