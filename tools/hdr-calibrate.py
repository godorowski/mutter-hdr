#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Inspect and edit this fork's per-monitor HDR calibration."""

import argparse
import sys

from gi.repository import Gio, GLib

SCHEMA = "org.gnome.mutter"
KEY = "hdr-calibration"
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


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="action", required=True)
    commands.add_parser("list", help="show connected displays and overrides")
    calibrate = commands.add_parser("set", help="save a measured calibration")
    calibrate.add_argument("connector")
    calibrate.add_argument("--peak", type=int, required=True, help="peak nits")
    calibrate.add_argument("--white", type=int, required=True,
                           help="SDR white in nits at 100%% desktop brightness")
    reset = commands.add_parser("reset", help="restore automatic detection")
    reset.add_argument("connector")
    args = parser.parse_args(argv)
    settings = get_settings()
    displays = get_displays()

    if args.action == "list":
        entries = settings.get_value(KEY).unpack()
        for spec, props in displays:
            values = next((row[4:] for row in entries if row[:4] == spec), None)
            mode = "HDR" if props.get("color-mode") == BT2100 else "SDR"
            name = props.get("display-name", spec[2])
            label = (f"peak {values[0]} nits, white {values[1]} nits"
                     if values else "automatic")
            print(f"{spec[0]}  {name}  {mode}  {label}")
        return

    matches = [(s, p) for s, p in displays if s[0] == args.connector]
    if len(matches) != 1:
        raise ValueError("Select one connected display from the list.")
    spec, props = matches[0]
    if args.action == "set":
        if props.get("color-mode") != BT2100:
            raise ValueError("Enable HDR on this display before calibrating it.")
        update(settings, spec, (args.peak, args.white))
        print(f"{spec[0]} saved peak {args.peak} nits, white {args.white} nits.")
    else:
        update(settings, spec, None)
        print(f"{spec[0]} restored automatic HDR calibration.")


if __name__ == "__main__":
    try:
        main()
    except (GLib.Error, ValueError) as exc:
        sys.exit(str(exc))
