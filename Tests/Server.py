import hashlib
import hmac
from pathlib import Path
import sqlite3
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "Server"))
import duel


class Sink:
    def __init__(self):
        self.items = []

    def write(self, line):
        self.items.append(line)

    def sendto(self, msg, addr):
        self.items.append((msg, addr))

    def close(self):
        pass


class ServerTest(unittest.TestCase):
    def test_identity(self):
        duel.db = sqlite3.connect(":memory:")
        self.addCleanup(duel.db.close)
        duel.db.execute(
            "CREATE TABLE accounts (id INTEGER PRIMARY KEY, name TEXT UNIQUE "
            "COLLATE NOCASE, credential BLOB NOT NULL)"
        )
        token = "a" * 64
        self.assertEqual(duel.account("Tester", token), duel.account("tester", token))
        with self.assertRaises(ValueError):
            duel.account("Tester", "b" * 64)
        with self.assertRaises(ValueError):
            duel.account("x", token)

    def test_routes(self):
        a, b = [duel.Player(i, str(i), Sink(), "abc") for i in (1, 2)]
        a.match(b, True)
        relay = duel.Relay()
        sink = Sink()
        relay.connection_made(sink)

        def packet(player, n):
            body = player.route + n.to_bytes(8, "little") + bytes(128)
            return body + hmac.digest(player.key, body, hashlib.sha256)[:16]

        relay.datagram_received(packet(a, 1), ("127.0.0.1", 1))
        relay.datagram_received(packet(b, 1), ("127.0.0.1", 2))
        self.assertEqual(sink.items, [(bytes(128), ("127.0.0.1", 1))])
        for invalid in [packet(a, 1), packet(a, 2)[:-1], packet(a, 2)[:-16] + bytes(16)]:
            relay.datagram_received(invalid, ("127.0.0.1", 3))
        self.assertEqual(len(sink.items), 1)
        self.assertEqual(a.address[1], 1)
        a.close()
        self.assertFalse(duel.routes)
        self.assertIsNone(b.peer)


if __name__ == "__main__":
    unittest.main()
