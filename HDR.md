# Experimental HDR support for Mutter 51.2

Branch `infinityos/hdr-51` starts at GNOME 51.2 (`4613adac57f3`). It is for development and isolated testing. Keep your distribution compositor installed.

## What works in the test harness

- The color manager supports Wayland color-management v3. Windows scRGB uses extended linear BT.709 with 80 cd/m² at 1.0. Windows BT.2100 uses PQ and BT.2020. Only v3 clients see the latter feature.
- Parametric descriptions retain mastering primaries, luminance, MaxCLL and MaxFALL. The protocol accepts reference white above nominal maximum for extended-range content.
- HDR outputs report available EDID target brightness and panel primaries separately from the PQ signal range. EDID is a display claim, not a measured calibration. Missing peak data leaves the normal PQ fallback in place.
- Tests exercise v1, v2 and v3 feature negotiation, the Windows descriptions, conversion of neutral scRGB pixels into PQ and synthetic monitor data.

## Build and check

Use the usual Mutter 51 build dependencies plus wayland-protocols 1.49 or later. Run inside a development environment with the Mutter test dependencies and software rendering available.

```sh
meson setup build -Dtests=enabled
meson compile -C build
LIBGL_ALWAYS_SOFTWARE=1 meson test -C build --print-errorlogs \
  edid color-management wayland-color-management color-pipeline color-state-transform
```

The focused tests exercise the compositor in isolation. They do not measure display light output, USB/HDMI/DP behavior, direct scanout or game compatibility. No system installation is needed for them.

## Remaining work

Implement and verify tone mapping and gamut mapping across the blending and scanout paths, then add per-monitor calibration in Settings. Validate real HDR games, media playback, capture, mixed outputs and suspend before considering InfinityOS packaging. HLG input, dedicated HDR display profiles and extended range on SDR panels are still pending.

## Attribution

Adapted from Christopher Snowhill's [Mutter !5068](https://gitlab.gnome.org/GNOME/mutter/-/merge_requests/5068), particularly commits `7ea3b42` and `34aa129`. This port uses Mutter 51.2's current Clutter pipeline and system Wayland protocol XML. It omits the proposal's older tone mapping code and keeps the Wayland restriction on requesting information from predefined Windows descriptions.
