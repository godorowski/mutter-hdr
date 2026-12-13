#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Run with GSETTINGS_SCHEMA_DIR pointing to Mutter's compiled test schemas."""

import importlib.util
import os
from pathlib import Path
import struct
import unittest

os.environ["GSETTINGS_BACKEND"] = "memory"
spec = importlib.util.spec_from_file_location(
    "calibration", Path(__file__).with_name("hdr-calibrate.py"))
tool = importlib.util.module_from_spec(spec)
spec.loader.exec_module(tool)


def fixed(*values):
    return struct.pack(f">{len(values)}i", *(round(x * 65536) for x in values))


def profile(mhc, *, adapted=False, full_frame=400):
    # Synthetic display with known primaries. Optionally encode the PCS
    # using a diagonal adaptation to check recovery of the panel xy data.
    tags = {}
    factors = (1.1, 1, 0.8) if adapted else (1, 1, 1)
    if adapted:
        tags[b"chad"] = b"sf32" + bytes(4) + fixed(1.1, 0, 0, 0, 1, 0, 0, 0, 0.8)
    for name, x, y in ((b"rXYZ", .68, .32), (b"gXYZ", .265, .69),
                       (b"bXYZ", .15, .06), (b"wtpt", .3127, .329)):
        xyz = [a*b for a, b in zip((x, y, 1-x-y), factors)]
        tags[name] = b"XYZ " + bytes(4) + fixed(*xyz)
    tags[b"lumi"] = b"XYZ " + bytes(4) + fixed(0, full_frame, 0)
    if mhc is not None:
        tags[b"MHC2"] = mhc

    buf = bytearray(132 + 12 * len(tags))
    buf[8] = 4
    buf[12:24] = b"mntrRGB XYZ "
    buf[36:40] = b"acsp"
    struct.pack_into(">I", buf, 128, len(tags))
    for i, (name, value) in enumerate(tags.items()):
        struct.pack_into(">4sII", buf, 132 + 12*i, name, len(buf), len(value))
        buf.extend(value)
    struct.pack_into(">I", buf, 0, len(buf))
    return buf


def header(n=0, matrix=0, red=0, green=0, blue=0):
    return (b"MHC2" + bytes(4) + struct.pack(">I", n) + fixed(.01, 850)
            + struct.pack(">4I", matrix, red, green, blue))


def table(*values):
    return b"sf32" + bytes(4) + fixed(*values)


class TestProfile(unittest.TestCase):
    def test_preview_recovery(self):
        variant = tool.GLib.Variant
        settings = tool.get_settings()
        for key, signature, fields in [
                (tool.KEY, "a(ssssuu)", (800, 170)),
                (tool.PROFILES, tool.PROFILE_TYPE, ("ICC", (0.01, 800., 400.), [], [], []))]:
            target = ("DP-1", "ACM", "Panel", "abc", *fields)
            other = ("DP-2", *target[1:])
            previous = settings.get_value(key)
            try:
                for before, after in (([], [target]), ([target], [])):
                    data = variant("(svv)", (key, variant(signature, before), variant(signature, after)))
                    settings.set_value(key, variant(signature, [other] + after))
                    tool.restore_preview(settings, data)
                    self.assertEqual(settings.get_value(key).unpack(), [other] + before)
                    # A second recovery must leave the later change alone.
                    tool.restore_preview(settings, data)
                    self.assertEqual(settings.get_value(key).unpack(), [other] + before)
            finally:
                settings.set_value(key, previous)

    def test_metadata(self):
        for adapt in (True, False):
            lum, xy, matrix, curves = tool.parse_profile(profile(header(), adapted=adapt))
            self.assertAlmostEqual(lum[0], .01, places=4)
            self.assertEqual(lum[1:], (850, 400))
            for actual, expected in zip(xy, [.68, .32, .265, .69, .15, .06, .3127, .329]):
                self.assertAlmostEqual(actual, expected, places=4)
            self.assertEqual((matrix, curves), ([], []))

    def test_matrix_and_curves(self):
        mhc = header(3, 36, 84, 0, 104)
        mhc += fixed(1, .125, 0, 8, 0, 1, 0, 7, 0, 0, 1, 9)
        mhc += table(0, .375, .75) + table(0, .25, 1)
        _, _, matrix, curves = tool.parse_profile(profile(mhc))
        self.assertEqual(matrix, [1, .125, 0, 0, 1, 0, 0, 0, 1])
        self.assertEqual(curves, [0, 24576, 49152, 0, 32768, 65536, 0, 16384, 65536])

    def test_lcms_216(self):
        for matrix in (False, True):
            start = 88 if matrix else 40
            tag = header(3, 40 if matrix else 0, start, start + 12, start + 24)
            tag = tag[:8] + bytes(4) + tag[8:]
            if matrix:
                tag += fixed(1, .05, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0)
            tag += fixed(0, .375, .75, 0, .5, 1, 0, .25, 1)
            lum, _, xyz, curves = tool.parse_profile(profile(tag))
            self.assertEqual(lum[1], 850)
            self.assertEqual(bool(xyz), matrix)
            self.assertEqual(curves, [0, 24576, 49152, 0, 32768, 65536, 0, 16384, 65536])
            with self.assertRaises(ValueError):
                tool.parse_profile(profile(tag[:-4]))

    def test_reject_invalid(self):
        for mhc in (None, b"MHC2" + bytes(12), header(1), header(4097),
                    header(matrix=36), header(matrix=36) + bytes(48),
                    header(2, red=0xfffffffc), header(2, red=36) + bytes(16),
                    header(3, red=36) + table(0, .75, .5),
                    header(2, red=36) + table(0, 1.1)):
            with self.subTest(mhc=mhc), self.assertRaises(ValueError):
                tool.parse_profile(profile(mhc))
        for data in (profile(header(), full_frame=900), profile(header())[:-1]):
            with self.assertRaises(ValueError):
                tool.parse_profile(data)
        broken = profile(header())
        struct.pack_into(">I", broken, 136, len(broken))
        with self.assertRaises(ValueError):
            tool.parse_profile(broken)

    def test_assign_and_remove(self):
        settings = tool.get_settings()
        a = ("DP-1", "A", "B", "1")
        b = ("DP-2", "A", "B", "2")
        mhc = header(4096, red=36) + table(*(i / 8192 for i in range(4096)))
        data = ("panel.icc", *tool.parse_profile(profile(mhc)))
        tool.update(settings, a, (600, 175))
        tool.update_profile(settings, a, data)
        tool.update_profile(settings, b, data)
        tool.update_profile(settings, a, None)
        self.assertEqual(settings.get_value(tool.PROFILES).unpack(), [(*b, *data)])
        self.assertEqual(settings.get_value(tool.KEY).unpack(), [(*a, 600, 175)])
        tool.update_profile(settings, b, None)
        tool.update(settings, a, None)


if __name__ == "__main__":
    unittest.main()
