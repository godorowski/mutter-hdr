#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Inspect and edit this fork's per-monitor HDR calibration."""

import argparse
from pathlib import Path
import select
import stat
import time
import struct
import sys

from gi.repository import Gio, GLib

SCHEMA = "org.gnome.mutter"
KEY = "hdr-calibration"
PROFILES = "hdr-profiles"
PROFILE_TYPE = "a(sssss(ddd)adadai)"
MAX_ICC_SIZE = 16 * 1024 * 1024
INTERFACE = "org.gnome.Mutter.DisplayConfig"
BT2100 = 1


def get_displays():
    bus = Gio.bus_get_sync(Gio.BusType.SESSION)
    state = bus.call_sync(
        INTERFACE, "/org/gnome/Mutter/DisplayConfig", INTERFACE,
        "GetCurrentState", None, None, Gio.DBusCallFlags.NO_AUTO_START, 5000,
    )
    return [(spec, props) for spec, _modes, props in state.unpack()[1]]


def get_settings():
    schema = Gio.SettingsSchemaSource.get_default().lookup(SCHEMA, True)
    if not schema or not schema.has_key(KEY):
        raise ValueError("This session needs the HDR fork's GSettings schema.")
    return Gio.Settings.new_full(schema, None, None)


def update(settings, spec, values):
    """Replace only the selected monitor's entry, or remove it on reset."""
    rows = settings.get_value(KEY).unpack()
    updated = [row for row in rows if row[:4] != spec]
    if values is not None:
        peak, white = values
        if not 1 <= white <= peak <= 10000:
            raise ValueError("Expected 1 ≤ paper white ≤ peak ≤ 10000 nits.")
        updated.append((*spec, peak, white))
    if updated != rows:
        if not settings.set_value(KEY, GLib.Variant("a(ssssuu)", updated)):
            raise ValueError("The HDR calibration setting is locked.")
        Gio.Settings.sync()


def inverse(matrix):
    a, b, c, d, e, f, g, h, i = matrix
    adj = (e*i - f*h, c*h - b*i, b*f - c*e,
           f*g - d*i, a*i - c*g, c*d - a*f,
           d*h - e*g, b*g - a*h, a*e - b*d)
    det = a * adj[0] + b * adj[3] + c * adj[6]
    if det <= 0.0001 or any(abs(x) > 4 for x in matrix):
        raise ValueError("Invalid ICC correction or adaptation matrix.")
    return [x / det for x in adj]


def panel_xy(tags):
    # ICC colorants are in the profile connection space. Undo chromatic
    # adaptation before using them to describe the physical display.
    adapt = None
    if b"chad" in tags:
        chad = tags[b"chad"]
        if len(chad) != 44 or chad[:4] != b"sf32":
            raise ValueError("Invalid ICC chromatic adaptation tag.")
        adapt = inverse([v / 65536 for v in struct.unpack_from(">9i", chad, 8)])

    pairs = []
    for key in (b"rXYZ", b"gXYZ", b"bXYZ", b"wtpt"):
        xyz = read_xyz(tags, key)
        if adapt:
            xyz = [sum(a*b for a, b in zip(adapt[i:i+3], xyz))
                   for i in (0, 3, 6)]
        total = sum(xyz)
        if total <= 0:
            raise ValueError("Invalid ICC primary or white point.")
        x, y = xyz[0] / total, xyz[1] / total
        if not (x > 0 and y > 0 and x + y <= 1.001):
            raise ValueError("Invalid ICC chromaticity.")
        pairs.extend((x, y))

    rx, ry, gx, gy, bx, by, wx, wy = pairs
    area = (rx-bx)*(gy-by) - (ry-by)*(gx-bx)
    red = (wx-bx)*(gy-by) - (wy-by)*(gx-bx)
    green = (rx-bx)*(wy-by) - (ry-by)*(wx-bx)
    if area < 0.01 or min(red, green, area-red-green) <= 0.01 * area:
        raise ValueError("Invalid ICC display gamut or white point.")
    return pairs


def read_xyz(tags, key):
    tag = tags.get(key, b"")
    if len(tag) != 20 or tag[:4] != b"XYZ ":
        raise ValueError(f"Missing or invalid ICC {key.decode()} tag.")
    return [v / 65536 for v in struct.unpack_from(">3i", tag, 8)]


def parse_profile(data):
    """Extract MHC2 display measurements and corrections, ignoring SDR TRCs."""
    if (not 132 <= len(data) <= MAX_ICC_SIZE or data[36:40] != b"acsp"
            or data[8] not in (2, 4) or data[12:24] != b"mntrRGB XYZ "
            or struct.unpack_from(">I", data)[0] != len(data)):
        raise ValueError("Expected an ICC v2 or v4 RGB display profile with XYZ PCS.")
    count, = struct.unpack_from(">I", data, 128)
    end = 132 + count * 12
    if end > len(data) or count > 4096:
        raise ValueError("Invalid ICC tag directory.")
    tags = {}
    for key, offset, size in struct.iter_unpack(">4sII", data[132:end]):
        if (key in tags or offset % 4 or offset < end or size < 8
                or offset + size > len(data)):
            raise ValueError("Invalid or duplicate ICC tag.")
        tags[key] = memoryview(data)[offset:offset+size]

    tag = tags.get(b"MHC2", b"")
    if len(tag) < 36 or tag[:8] != b"MHC2" + bytes(4):
        raise ValueError("This display profile needs an MHC2 calibration tag.")
    n, low, high, matrix, *channels = struct.unpack_from(">Iii4I", tag, 8)
    # Little CMS 2.16's MHC2 writer adds a second reserved word and
    # stores three consecutive bare fixed-point arrays. Only recognize
    # this variant when every offset and the total size agree.
    bare = False
    if n == 0 and len(tag) >= 40 and 2 <= low <= 4096:
        count, lo, hi, mat, r, g, b = struct.unpack_from(">Iii4I", tag, 12)
        start = 88 if mat else 40
        if (mat in (0, 40) and r == start and g == r + 4 * count
                and b == g + 4 * count and len(tag) == b + 4 * count):
            n, low, high, matrix, channels = count, lo, hi, mat, (r, g, b)
            bare = True

    black, peak = low / 65536, high / 65536
    sustained = read_xyz(tags, b"lumi")[1]
    if not (0 <= black < sustained <= peak and 1 <= peak <= 10000):
        raise ValueError("Invalid HDR black level, sustained brightness or peak.")

    def section(start, length):
        if start < 36 or start % 4 or start + length > len(tag):
            raise ValueError("Invalid MHC2 data offset or length.")
        return tag[start:start+length]

    xyz = []
    if matrix:
        # Windows ignores the fourth column of the 3x4 adjustment.
        rows = struct.unpack(">12i", section(matrix, 48))
        xyz = [v / 65536 for i, v in enumerate(rows) if i % 4 != 3]
        inverse(xyz)
        if xyz == [1, 0, 0, 0, 1, 0, 0, 0, 1]:
            xyz = []

    curves = []
    if not (n == 0 or 2 <= n <= 4096):
        raise ValueError("MHC2 curves need 2 to 4096 entries or zero for identity.")
    if n:
        for start in channels:
            if start == 0:
                curve = [round(i * 65536 / (n - 1)) for i in range(n)]
            else:
                prefix = 0 if bare else 8
                table = section(start, prefix + n * 4)
                if not bare and table[:8] != b"sf32" + bytes(4):
                    raise ValueError("Invalid MHC2 curve type.")
                curve = struct.unpack_from(f">{n}i", table, prefix)
                if (not 0 <= curve[0] < curve[-1] <= 65536
                        or any(a > b for a, b in zip(curve, curve[1:]))):
                    raise ValueError("MHC2 curves must increase within [0, 1].")
            curves.extend(curve)
        if all(v == round((i % n) * 65536 / (n - 1)) for i, v in enumerate(curves)):
            curves = []
    return (black, peak, sustained), panel_xy(tags), xyz, curves


def read_profile(path):
    if not stat.S_ISREG(path.stat().st_mode):
        raise ValueError("Select a regular ICC profile file.")
    with path.open("rb") as stream:
        data = stream.read(MAX_ICC_SIZE + 1)
    if len(data) > MAX_ICC_SIZE:
        raise ValueError("ICC profiles larger than 16 MiB are unsupported.")
    return (path.name, *parse_profile(data))


def update_profile(settings, spec, profile):
    if not settings.props.settings_schema.has_key(PROFILES):
        raise ValueError("Install the matching HDR profile schema first.")
    rows = settings.get_value(PROFILES).unpack()
    updated = [row for row in rows if row[:4] != spec]
    if profile is not None:
        updated.append((*spec, *profile))
    if updated != rows:
        if not settings.set_value(PROFILES, GLib.Variant(PROFILE_TYPE, updated)):
            raise ValueError("The HDR profile setting is locked.")
        Gio.Settings.sync()


def describe_profile(profile):
    name, (black, peak, sustained), _xy, matrix, curves = profile
    return (f"{name!r}, black {black:.5g}, peak {peak:g}, full-frame "
            f"{sustained:g} nits, matrix {'yes' if matrix else 'no'}, "
            f"{len(curves) // 3} curve entries per channel")


def restore_preview(settings, payload):
    if not payload.is_normal_form():
        raise ValueError("Invalid HDR preview data.")
    key, before, after = payload.unpack()
    signature = {KEY: "a(ssssuu)", PROFILES: PROFILE_TYPE}.get(key)
    if not signature or any(payload.get_child_value(i).get_variant().get_type_string() != signature
                            for i in (1, 2)):
        raise ValueError("Unexpected HDR preview type.")
    rows = before + after
    if not rows or any(row[:4] != rows[0][:4] for row in rows):
        raise ValueError("Expected one display in HDR preview.")
    monitor = rows[0][:4]
    current = settings.get_value(key).unpack()
    if [row for row in current if row[:4] == monitor] != after:
        return
    restored = [row for row in current if row[:4] != monitor] + before
    if not settings.set_value(key, GLib.Variant(signature, restored)):
        raise ValueError("Could not restore the display.")
    Gio.Settings.sync()


def guard_preview():
    # The parent terminates this child after Keep or a normal rollback.
    # Parent loss closes stdin. A hung UI also gets a bounded preview.
    with open(3, "rb") as file:
        data = file.read(256 * 1024 + 1)
    if not data or len(data) > 256 * 1024:
        raise ValueError("Invalid HDR preview size.")
    payload = GLib.Variant.new_from_bytes(GLib.VariantType.new("(svv)"), GLib.Bytes.new(data), False)
    select.select([sys.stdin], [], [], 17)
    # Allow a pending dconf change to reach the session service.
    time.sleep(0.25)
    restore_preview(get_settings(), payload)


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="action", required=True)
    commands.add_parser("guard", help="watch a Settings preview using inherited descriptors")
    commands.add_parser("list", help="show connected displays and overrides")
    calibrate = commands.add_parser("set", help="save a measured calibration")
    calibrate.add_argument("connector")
    calibrate.add_argument("--peak", type=int, required=True, help="peak nits")
    calibrate.add_argument("--white", type=int, required=True,
                           help="SDR white in nits at 100%% desktop brightness")
    export = commands.add_parser("export", help="write the validated profile as a binary GVariant")
    export.add_argument("file", type=Path)
    inspect = commands.add_parser("inspect", help="validate an MHC2 ICC file offline")
    inspect.add_argument("file", type=Path)
    assign = commands.add_parser("profile", help="assign an HDR MHC2 display profile")
    assign.add_argument("connector")
    assign.add_argument("file", type=Path)
    remove = commands.add_parser("unprofile", help="remove the HDR profile only")
    remove.add_argument("connector")
    reset = commands.add_parser("reset", help="remove the manual brightness override")
    reset.add_argument("connector")
    args = parser.parse_args(argv)
    if args.action == "guard":
        return guard_preview()
    if args.action == "export":
        # Read-only interface for the Settings file chooser. Do not query
        # the active session or change the profile before confirmation.
        value = GLib.Variant("(s(ddd)adadai)", read_profile(args.file))
        sys.stdout.buffer.write(value.get_data_as_bytes().get_data())
        return
    if args.action == "inspect":
        print(describe_profile(read_profile(args.file)))
        return
    settings = get_settings()
    displays = get_displays()

    if args.action == "list":
        entries = settings.get_value(KEY).unpack()
        profiles = (settings.get_value(PROFILES).unpack()
                    if settings.props.settings_schema.has_key(PROFILES) else [])
        for spec, props in displays:
            values = next((row[4:] for row in entries if row[:4] == spec), None)
            mode = "HDR" if props.get("color-mode") == BT2100 else "SDR"
            name = props.get("display-name", spec[2])
            label = (f"peak {values[0]} nits, white {values[1]} nits"
                     if values else "automatic")
            print(f"{spec[0]}  {name}  {mode}  {label}")
            for row in profiles:
                if row[:4] == spec:
                    print("  HDR profile", describe_profile(row[4:]))
        return

    matches = [(s, p) for s, p in displays if s[0] == args.connector]
    if len(matches) != 1:
        raise ValueError("Select one connected display from the list.")
    spec, props = matches[0]
    if args.action == "profile":
        if props.get("color-mode") != BT2100:
            raise ValueError("Enable HDR on this display before assigning a profile.")
        profile = read_profile(args.file)
        update_profile(settings, spec, profile)
        print(f"{spec[0]} assigned {describe_profile(profile)}.")
        if any(row[:4] == spec for row in settings.get_value(KEY).unpack()):
            print("Manual brightness overrides still take priority.")
    elif args.action == "unprofile":
        update_profile(settings, spec, None)
        print(f"{spec[0]} removed the HDR profile. Manual overrides are unchanged.")
    elif args.action == "set":
        if props.get("color-mode") != BT2100:
            raise ValueError("Enable HDR on this display before calibrating it.")
        update(settings, spec, (args.peak, args.white))
        print(f"{spec[0]} saved peak {args.peak} nits, white {args.white} nits.")
    else:
        update(settings, spec, None)
        print(f"{spec[0]} removed the manual HDR brightness override.")


if __name__ == "__main__":
    try:
        main()
    except (GLib.Error, OSError, ValueError) as exc:
        sys.exit(str(exc))
