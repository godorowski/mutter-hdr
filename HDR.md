# Experimental HDR support for Mutter 51.2

Branch `infinityos/hdr-51` starts at GNOME 51.2 (`4613adac57f3`). It is for development and isolated testing. Keep your distribution compositor installed.

## What works in the test harness

- The color manager supports Wayland color-management v3. Windows scRGB uses extended linear BT.709 with 80 cd/m² at 1.0. Windows BT.2100 uses PQ and BT.2020. Only v3 clients see the latter feature.
- Parametric descriptions retain mastering primaries, luminance, MaxCLL and MaxFALL. The protocol accepts reference white above nominal maximum for extended-range content.
- HDR outputs report available EDID target brightness and panel primaries separately from the PQ signal range. EDID is a display claim, not a measured calibration. Missing peak data leaves the normal PQ fallback in place.
- Tests exercise v1, v2 and v3 feature negotiation, the Windows descriptions, conversion of neutral scRGB pixels into PQ and synthetic monitor data.

## Tone mapping

When a PQ or extended linear surface advertises a content peak above the available display range, the compositor compresses its highlights in linear BT.2020. A valid MaxCLL takes precedence over mastering peak. The target comes from a saved calibration or the display's EDID. Missing source or display peak information leaves the existing brightness conversion in place. In particular, the predefined Windows encodings supply no peak.

The experimental curve leaves low values unchanged, then smoothly reduces the slope so the content peak reaches the output peak. It scales RGB together using the largest component. The threshold is reference white constrained to 50–80% of the available peak. This is a static curve with no frame analysis. It operates per surface before blending. The blend buffer carries the display's headroom into that pass without triggering another roll-off at output. This does not implement display gamut compression.

## Per-monitor calibration

Use these commands only in a development session running this branch and its matching GSettings schema. The examples use illustrative measurements. The tool does not measure a panel. Substitute a connector from the list and values for that display.

```sh
python3 tools/hdr-calibrate.py list
python3 tools/hdr-calibrate.py set DP-1 --peak 650 --white 175
python3 tools/hdr-calibrate.py reset DP-1
```

Peak and white are in cd/m² (nits). White sets the brightness of ordinary SDR white at 100% desktop brightness. The brightness control still scales this value, capped at the peak. The tool saves changes immediately, with no confirmation timer. Reset removes the selected override and returns to display metadata. Changes apply only in HDR mode. The monitor identity includes connector, vendor, product and serial, so changing ports requires a new entry. Settings use the per-user `org.gnome.mutter hdr-calibration` key. A stock schema without that key leaves automatic detection available.

## Build and check

Use the usual Mutter 51 build dependencies plus wayland-protocols 1.49 or later. Run inside a development environment with the Mutter test dependencies and software rendering available.

```sh
meson setup build -Dtests=enabled
meson compile -C build
LIBGL_ALWAYS_SOFTWARE=1 meson test -C build --print-errorlogs \
  edid color-management wayland-color-management color-pipeline color-state-transform \
  monitor-color-tests monitor-backlight monitor-dbus-tests actor-color-state
```

The focused tests exercise the compositor in isolation. They check a 4,000-nit ramp mapped to a 600-nit target, CPU and GLSL agreement, alpha, multiple output peaks, both blending modes, and live calibration changes with an in-memory settings backend. They do not measure display light output, USB/HDMI/DP behavior, direct scanout or game compatibility. No system installation is needed for them.

## Remaining work

Add a graphical calibration wizard with a controlled test pattern and automatic rollback. Check hardware scanout transitions and real display behavior before tuning the curve and implementing gamut mapping. Validate real HDR games, media playback, capture, mixed outputs and suspend before considering InfinityOS packaging. HLG input, dedicated HDR display profiles and extended range on SDR panels are still pending.

## Attribution

Adapted from Christopher Snowhill's [Mutter !5068](https://gitlab.gnome.org/GNOME/mutter/-/merge_requests/5068), particularly commits `7ea3b42` and `34aa129`. This port uses Mutter 51.2's current Clutter pipeline and system Wayland protocol XML. It omits the proposal's older tone mapping code and keeps the Wayland restriction on requesting information from predefined Windows descriptions.
