# Experimental HDR support for Mutter 51.2

Branch `infinityos/hdr-51` starts at GNOME 51.2 (`4613adac57f3`). It is for development and isolated testing. Keep your distribution compositor installed.

## What works in the test harness

- The color manager supports Wayland color-management v3. Windows scRGB uses extended linear BT.709 with 80 cd/m² at 1.0. Windows BT.2100 uses PQ and BT.2020. Only v3 clients see the latter feature.
- Parametric descriptions retain mastering primaries, luminance, MaxCLL and MaxFALL. The protocol accepts reference white above nominal maximum for extended-range content.
- HDR outputs report available EDID target brightness and panel primaries separately from the PQ signal range. EDID is a display claim, not a measured calibration. Missing peak data leaves the normal PQ fallback in place.
- Tests exercise v1, v2 and v3 feature negotiation, the Windows descriptions, conversion of neutral scRGB pixels into PQ and synthetic monitor data.

## HLG video

Wayland color-management v1–v3 clients can submit Hybrid Log-Gamma (HLG) surfaces. Clutter also accepts CICP transfer 18 for full-range RGB. The CPU and GLSL conversions implement the [BT.2100-2 Table 5](https://www.itu.int/dms_pubrec/itu-r/rec/bt/R-REC-BT.2100-2-201807-S%21%21PDF-E.pdf#page=8) equations with BT.2020 luminance coefficients, system gamma 1.2 and zero black lift. The [Wayland reference display](https://wayland.app/protocols/color-management-v1#wp_color_manager_v1:enum:transfer_function) has a 1,000 cd/m² peak and 203 cd/m² reference white. The default 0.005 cd/m² minimum is metadata. At 75% HLG signal, neutral white decodes to about 203.15 cd/m² before output adjustments.

With no MaxCLL or mastering peak, HLG uses the signal maximum as its source peak. The same highlight curve used for tagged PQ content adapts HLG to a dimmer target. A brighter display keeps the source range. Standard SDR destinations and SDR monitor recordings fit highlights to SDR white. Physical HDR output stays in PQ. Tests compare all 1,024 neutral codes on simulated 600- and 1,200-nit displays, an unknown-peak display, SDR and SDR capture. They also check mixed colors, transparency, the inverse conversion and both blend modes. Physical playback and non-BT.2020 HLG content remain unverified.

## Tone mapping

When a PQ or extended linear surface advertises a content peak above the available display range, the compositor compresses its highlights in linear BT.2020. A valid MaxCLL takes precedence over mastering peak. The target comes from the manual calibration, the assigned HDR profile or the display's EDID, in that order. Missing source or display peak information leaves the existing brightness conversion in place. In particular, the predefined Windows encodings supply no peak.

The experimental curve leaves low values unchanged, then smoothly reduces the slope so the content peak reaches the output peak. It scales RGB together using the largest component. The threshold is reference white constrained to 50–80% of the available peak. This is a static curve with no frame analysis. It operates per surface before blending. The blend buffer carries the display's headroom into that pass without triggering another roll-off at output.

## Gamut mapping and Night Light

The final HDR pass uses the HDR profile or EDID primaries and white point to estimate the panel gamut within the BT.2020 signal. For out-of-range colors it reduces saturation along a line toward equal-luminance gray until the panel and signal channels fit. Colors already inside the bounds pass through. The upper bound allows existing over-peak signals to retain their brightness when no tone curve was requested. Missing, degenerate or implausible primaries skip this step. This is a linear RGB approximation. Many displays do their own processing and EDID accuracy needs checking on hardware.

HDR Night Light takes the neutral color of GNOME’s SDR gamma 2.2 temperature ramp and converts it to linear BT.2020 gains. The renderer applies these after blending and before gamut mapping and PQ encoding. The gains stay out of Wayland output descriptions and recording targets. Switching to HDR clears previously programmed SDR temperature ramps or matrices. Returning to SDR restores the hardware path. This diagonal white adjustment combines with the assigned HDR profile.

## Monitor recording

GNOME’s existing PipeWire monitor source offers BT.2020 PQ to compatible consumers. When a consumer requests BT.709 gamma 2.2 on an HDR monitor, the fork renders an independent SDR image. It uses SDR white as the peak, fits colors to BT.709 and uses the existing highlight curve. For PQ and extended scRGB without peak metadata it uses a conservative 10,000-nit source bound for this SDR conversion only. The shared-memory path repaints when the view’s color state differs from the recording target. The DMA-BUF blending cache checks image size and both color states before reuse.

The integration test paints four PQ and four HLG patches onto a virtual HDR monitor and reads the BGRx pixels from a real PipeWire shared-memory stream. It checks each channel against the reference within two 8-bit levels. This covers the monitor source. Window-only recording, screenshots, HDR clients and DMA-BUF interoperability still need separate checks.

## Per-monitor calibration

The companion [GNOME Settings fork](https://github.com/godorowski/gnome-control-center-hdr/tree/infinityos/hdr-51/panels/display/HDR.md) adds **Displays → Calibrate HDR**. Its previews are staged until Save. The wizard and CLI share the same per-user key.

Use these commands only in a development session running this branch and its matching GSettings schema. The examples use illustrative measurements. The tool does not measure a panel. Substitute a connector from the list and values for that display.

```sh
python3 tools/hdr-calibrate.py list
python3 tools/hdr-calibrate.py set DP-1 --peak 650 --white 175
python3 tools/hdr-calibrate.py reset DP-1
```

Peak and white are in cd/m² (nits). White sets the brightness of ordinary SDR white at 100% desktop brightness. The brightness control still scales this value, capped at the peak. The tool saves changes immediately, with no confirmation timer. Reset removes the manual override and uses the assigned HDR profile or display metadata. Changes apply only in HDR mode. The monitor identity includes connector, vendor, product and serial, so changing ports requires a new entry. Settings use the per-user `org.gnome.mutter hdr-calibration` key. A stock schema without that key leaves automatic detection available.

## HDR display profiles

The calibration tool imports a subset of [MHC2 ICC display profiles](https://learn.microsoft.com/en-us/windows/win32/wcs/display-calibration-mhc). Use a profile measured for the selected monitor in its current HDR picture mode. The tool checks the file format and values. It cannot verify the physical display or picture mode. CLI assignment is immediate. The Settings profile chooser uses the installed `mutter-hdr-calibrate export FILE` helper to validate an ICC file without changing preferences. Manual calibration overrides profile luminance. In Settings, confirm changes within 15 seconds or they revert. The wizard asks Mutter to suspend display corrections during the measurement steps.

Inspect works offline. The other commands require the matching compositor and schema. Replace the connector and example filename with your own.

```sh
python3 tools/hdr-calibrate.py inspect panel.icc
python3 tools/hdr-calibrate.py list
python3 tools/hdr-calibrate.py profile DP-1 panel.icc
python3 tools/hdr-calibrate.py unprofile DP-1
```

- The importer accepts **ICC v2 and v4 RGB display profiles** with XYZ PCS, RGB colorants, white point, full-frame luminance and an MHC2 tag with measured black and peak. The importer reverses [ICC chromatic adaptation](https://www.color.org/specifications/ICC.1-2022-05.pdf#page=105) when a chad tag is present. Without one it uses the supplied xy values directly. A profile containing only measurements is supported. Input is limited to 16 MiB. The importer also recognizes the contiguous curve layout tested with Little CMS 2.16.
- Optional **XYZ correction matrices** must have positive determinant above 0.0001 and coefficients within ±4. Each optional curve has 2–4096 monotonic samples in [0, 1] and must span a nonzero range. The renderer applies the matrix after gamut mapping in linear light and the three curves after PQ encoding. The correction stays out of the blending buffer, Wayland feedback and independent recordings. Applications see the measured target volume. Ordinary ICC tone curves, VCGT and arbitrary ICC 3D LUTs are outside this importer.
- **Profile assignment** requires active HDR. The tool saves a snapshot of the measurements and corrections under the exact monitor identity in `org.gnome.mutter hdr-profiles`. Reimport after changing a file. SDR mode continues to use the ordinary colord assignment. Removing a profile keeps manual brightness overrides. Resetting manual overrides keeps the profile. To recover all outputs at once, `gsettings reset org.gnome.mutter hdr-profiles` clears every HDR profile assignment for the current user.

## Build and check

Use the usual Mutter 51 build dependencies plus wayland-protocols 1.49 or later. Run inside a development environment with the Mutter test dependencies and software rendering available.

```sh
meson setup build -Dtests=enabled
meson compile -C build
GSETTINGS_SCHEMA_DIR="$PWD/build/data" python3 tools/test-hdr-calibrate.py
LIBGL_ALWAYS_SOFTWARE=1 meson test -C build --print-errorlogs \
  edid color-management wayland-color-management color-pipeline color-state-transform \
  monitor-color-tests monitor-backlight monitor-dbus-tests actor-color-state native-screen-cast
```

The focused tests exercise the compositor in isolation. They check a 4,000-nit ramp mapped to a 600-nit target, CPU and GLSL agreement, alpha, multiple output peaks, both blending modes, and live calibration changes with an in-memory settings backend. They do not measure display light output, USB/HDMI/DP behavior, direct scanout or game compatibility. No system installation is needed for them.

## Rendering options and validation

The companion Settings panel stores per-output choices in `hdr-rendering`. Use Game HDR Calibration preserves absolute levels from explicitly tagged Windows HDR surfaces. SDR Color Intensity adjusts SDR color around constant luminance from 0 to 150 percent. Defaults are off and 100 percent. Neither setting changes the physical panel capabilities.

Validate scanout transitions, PQ luminance, panel gamut, MHC2 corrections, Night Light, games, media playback, capture, mixed outputs and suspend on measured displays before stable promotion. An independent helper restores unconfirmed previews if Settings exits unexpectedly. A whole-session failure or power loss can still interrupt recovery. Extended range on SDR panels is outside this beta.

## Attribution

Adapted from Christopher Snowhill's [Mutter !5068](https://gitlab.gnome.org/GNOME/mutter/-/merge_requests/5068), particularly commits `7ea3b42` and `34aa129`. This port uses Mutter 51.2's current Clutter pipeline and system Wayland protocol XML. It omits the proposal's older tone mapping code and keeps the Wayland restriction on requesting information from predefined Windows descriptions.
