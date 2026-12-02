"""The client recognises a --pty server's end marker however notifications split it.

The same cases as tests/end_marker_test.c for the C client: both clients must agree.
"""
import random
import unittest

from ble_ssh_client.cli import PTY_END_MARKER, EndMarkerTail


def fed(*chunks: bytes) -> EndMarkerTail:
    tail = EndMarkerTail()
    for chunk in chunks:
        tail.feed(chunk)
    return tail


class EndMarkerTests(unittest.TestCase):
    def test_marker_matches_the_c_header(self):
        self.assertEqual(PTY_END_MARKER, b"\r\n[ble-ssh: session ended]\r\n")

    def test_whole(self):
        self.assertFalse(EndMarkerTail().ended())
        self.assertTrue(fed(PTY_END_MARKER).ended())

    def test_after_output_in_one_notification(self):
        self.assertTrue(fed(b"$ exit\r\nlogout" + PTY_END_MARKER).ended())

    def test_every_split(self):
        for split in range(len(PTY_END_MARKER) + 1):
            with self.subTest(split=split):
                tail = fed(b"some output before the end", PTY_END_MARKER[:split], PTY_END_MARKER[split:])
                self.assertTrue(tail.ended())

    def test_one_byte_at_a_time(self):
        tail = fed(b"x")
        for i in range(len(PTY_END_MARKER)):
            self.assertFalse(tail.ended())
            tail.feed(PTY_END_MARKER[i:i + 1])
        self.assertTrue(tail.ended())

    def test_empty_notifications(self):
        self.assertTrue(fed(PTY_END_MARKER[:5], b"", PTY_END_MARKER[5:], b"").ended())

    def test_followed_by_more(self):
        self.assertFalse(fed(PTY_END_MARKER, b"$ ").ended())
        self.assertFalse(fed(b"cat log\r\n" + PTY_END_MARKER + b"next line\r\n").ended())

    def test_partial_and_lookalikes(self):
        self.assertFalse(fed(PTY_END_MARKER[:-1]).ended())
        self.assertFalse(fed(PTY_END_MARKER[2:]).ended())
        self.assertFalse(fed(b"\r\n[ble-ssh: session ended]\n").ended())

    def test_random_splits(self):
        rng = random.Random(20261202)
        output = b"".join(b"line %d of the session\r\n" % i for i in range(50))
        for round_ in range(500):
            marker = round_ % 2 == 0
            text = output + PTY_END_MARKER if marker else output
            tail = EndMarkerTail()
            offset = 0
            while offset < len(text):
                n = rng.randint(1, 40)
                tail.feed(text[offset:offset + n])
                offset += n
            self.assertEqual(tail.ended(), marker)


if __name__ == "__main__":
    unittest.main()
