# Status alerts as a banner (design, SB-6869; bottom and subtler, SB-7681)

## Why

The plugin's alerts go through VPX's notification call, which takes text and a duration and
nothing else. VPX draws every plugin's notice the same way: 13 px DroidSans scaled by the
display's DPI, white on a dark box at 67% opacity, centred a quarter of the way down the screen
(`NotificationOverlay.cpp`, `LiveUI.cpp`). Over a lit, flashing playfield that is small and hard
to read, and VPX offers no setting for colour, size, position or opacity.

The plugin already draws its own windows: the status light and its hover caption
(`docs/status-window.md`), on macOS, Windows and Linux X11. This note uses the same kind of window
to draw the alerts.

## What changes, and what does not

- **When** an alert shows is unchanged. `docs/status-notices.md` still decides: table load,
  changes outside a game, the end-of-game line, the PinMAME hint. With the default
  `StatusNotices = 1` nothing shows during a game; with `2`, alerts show during play as they do now.
  `ShowStatus` and `StatusNotices` keep their meanings.
- **How** it is drawn changes. Where the banner can show, the alert shows there **instead of**
  VPX's notice, never as well as it. Where it can't, VPX's notice is used as today.
- **Only problems.** The banner shows `[!]` and `[?]` states only (decided live, 2026-11-23). A state
  that is fine, such as "no game, ok" at table load or a recovery, is not shown, and it takes
  down a problem banner still up. VPX's notice, where it is the surface, keeps showing every state.
- The status light, when `StatusCorner` is set, is untouched.

## The banner

- **A window of the light's kind, above VPX's window.** It is not drawn into VPX's frame: the plugin
  API has no way into the playfield image except the fixed-style notice.
  - It never takes focus, and clicks pass through it.
  - It shows only while VPX is the active application, as the light does.
  - The macOS, Windows and X11 window rules in `docs/status-window.md` apply unchanged. That
    covers the level and stacking, the active-application checks, `.fullScreenAuxiliary`, and the
    empty input shape on X11.
- **Only while an alert is up.** It appears when VPX's notice would and stays up 3 s, then hides.
  VPX's notice, where it is used, keeps `StatusNotifier::NOTICE_LIFETIME` (5 s), and the rules
  that use that lifetime are unchanged. Nothing is on screen otherwise, not even an
  empty box. The banner follows the rules' actions: a post shows it, and an `Expire` hides it at
  once. The rules send `Expire` when a game starts under `StatusNotices = 1`, or when the PinMAME
  hint stops holding. The banner adds no take-down of its own, so `StatusNotices = 2` keeps alerts
  up during play.
- **Look:** subtle, so it reads without pulling the eye off the ball.
  - A rounded dark box (`#000000`) at 65% opacity, so the playfield shows through.
  - Text in light grey (`#E6E6E6`). Yellow (`#FFD400`) is used only for the
    problem icon.
  - An icon at the start of the first line replaces the `[!]` / `[OK]` / `[?]` marker:
    - problem: a yellow triangle with "!";
    - working: a white circle with "i";
    - unknown: a white circle with "?".
  - The icons are drawn as shapes, not emoji characters. Emoji fonts differ between macOS and
    Windows, and X11 often has none.
  - The icon keeps the shape difference the markers exist for, so no state is told by colour
    alone.
- **Size.** Sizes are in device-independent units (DIPs: macOS points, or pixels at 96 DPI).
  - The text's character height is a fixed 14 DIPs, about VPX's own 13. It was 20 DIPs until
    SB-7681, which read as too loud during play. Before that, the first build sized it to 1/30 of
    the display's height; on a 1117-point Mac screen that gave 37 points, far too big.
  - One line where it fits. At most 60% of the playfield's width, or 90% when the playfield is
    turned a quarter, word-wrapped, two lines at most; a longer text is cut with an ellipsis.
  - Padding is half a line. The icon is one line high.
- **Placement:** centred horizontally at the bottom of the playfield window, its bottom edge
  24 DIPs above the window's bottom. A taller banner grows upward. During play the eye is on the
  upper and middle playfield, and VPX's own notices sit at a quarter of the way down, so the
  banner covers neither. On a cabinet the playfield's bottom is the apron, below the flippers;
  in a desktop view the flippers can sit lower, so the live check looks at both. It does not
  depend on `StatusCorner`.
  - "Bottom" is the playfield's, not the window's. A cabinet view is usually turned a quarter,
    so the window's bottom edge is one side of the playfield (found live, SB-7681). The banner
    reads VPX's active view (`GetActiveViewSetup`) when an alert shows and turns with it: it sits
    along the playfield's own bottom and reads the right way up on the cabinet's monitor.
  - The turn follows VPX's `ViewSetup::GetRotation`: window mode turns a landscape window by 270°
    before adding the view's rotation, and a free angle in the other modes rounds to the nearest
    quarter. The width limit is of the playfield's own width. Turned a quarter, that is the
    window's short side, and 60% of it cut the PinMAME hint short on a Mac cabinet view, hence
    90% there (SB-7681).
  - From VPX 10.9 RC1, `GetActiveViewSetup` reports the rotation VPX applied, window mode's turn
    included, so the banner uses it as it is (SB-8087). VPX gives plugins no version: the plugin
    goes by the `GetDisplayFormats` query, which VPX answers from RC3. RC1 and RC2 apply the
    rotation but don't answer, so a window-mode banner is upside down on those two.
  - The plugin logs the view's mode and rotation when they change, so a rig's turn can be read
    from `vpinball.log`.
  - Until SB-7681 the banner sat just above the line a quarter of the way down, beside VPX's
    notices (the SB-6869 call of 2026-11-23). That put it over the upper playfield, where the
    eye is during play.
  - A new setting, `StatusBannerPosition`, chooses: 0 bottom (default), 1 top, the old place
    above the quarter line.
  - Sizing and placing it within the window, not the display, keeps it inside a windowed table.
    The window is found as the light finds its screen: VPX's key window on macOS, VPX's
    foreground window on Windows, the active window on X11. In fullscreen the window is the
    display.
- **Scaling:** from DIPs to device pixels, once, by the light's per-platform rules.
  - macOS: DIPs are points, and the layers render at the screen's backing scale.
  - Windows: device pixels = DIPs × the monitor's DPI (`GetDpiForWindow`) / 96. The font is
    created with a negative `lfHeight` of that many pixels, so the size is a character height.
    This is not the caption's points-to-pixels `MulDiv(pt, dpi, 72)`, which would make it a third
    larger.
  - X11: device pixels = DIPs × `Xft.dpi` / 96.

## Text on each platform

- **macOS:** an `NSTextField` in a non-activating panel, as the caption uses, with a bold system
  font. The icon is a `CAShapeLayer`. A turned banner is the same box view, turned in the panel.
- **Windows:** GDI text drawn into the layered window's bitmap, as the caption does (`DrawTextW`,
  ClearType off so each pixel's alpha stays exact). Segoe UI Semibold. The icon is a polygon or
  ellipse drawn into the same bitmap. A turned banner's bitmap is drawn upright and turned
  pixel by pixel.
- **X11:** the caption uses a core font the server draws, preferring a scalable Helvetica and
  falling back to `fixed`.
  - `fixed` cannot be scaled to the banner's size. So the banner asks for a scalable font at its
    pixel size, and if the server has none, it does not show; the alert goes to VPX's notice.
  - Scalable is the server's word: a bold Helvetica first, then any bold or regular proportional
    font it lists with zero sizes. Xorg lists its bitmap Helvetica that way too, and scales it.
  - Core fonts are Latin-1, so the ellipsis is three full stops.
  - The banner has a connection of its own, ticked by the API thread, so it shows whether or not
    the light is on.
  - The icon is `xcb_fill_poly` and `xcb_poly_fill_arc`.
  - Core fonts draw only upright. A turned banner is drawn upright into a pixmap, read back,
    turned and put into the window. A server without 32-bit pixels at the window's depth gets
    the banner upright at the window's bottom.
  - The box is drawn at 65% through a 32-bit ARGB visual, as the light uses. With no such visual,
    or with no compositor running, the box is opaque black.

## When the banner can't show

The banner shows wherever the status light could. Otherwise the alert goes to VPX's notice, the
plugin logs the reason once, and the text keeps its `[!]` marker.

The banner can't show in these cases:
- **Linux on Wayland:** no client can place a window above another (`docs/status-window.md`).
- **X11 with no scalable font,** as above.
- **A window that could not be created** on any platform.
- **The DirectX 9 build in exclusive fullscreen** (`PlayfieldFullScreen = 2`) with fullscreen
  optimizations off. Windows then uses legacy flip, and no window can cover the game
  (`docs/status-window.md`, "Results, Windows hardware").
  - The plugin can't see that from its window: the window is created and reports itself shown.
  - So the plugin reads `PlayfieldFullScreen` from `VPinballX.ini` under `GetVpxInfo`'s preference
    path, and uses VPX's notice whenever the DirectX 9 build runs with value 2.
  - The BGFX builds have no exclusive mode.

If the banner fails while it shows an alert, the rest of the banner's lifetime goes to VPX's notice,
which is then taken down as the banner would have been (SB-7281). That is what is left of the
banner's 3 s, not VPX's 5 s. On Windows that is a redraw that
fails, for example when the playfield resizes as GDI fails, and the next alert tries the banner
again. On X11 it is the banner's connection closing, after which VPX's notice is used for the
plugin's life. On macOS a laid-out panel can't fail.

A new setting, `StatusBanner`, chooses the surface: 1 the banner (default), 0 VPX's notice always.
A player who sees no alerts in a mode this note did not foresee can set 0.

## VPX's own notices

VPX draws every plugin's notice at a quarter of the way down, in its fixed style. No plugin call
or ini setting moves or restyles it, so the changes above apply to the banner only.

Where the banner can show, no state goes to VPX's notice: problems go to the banner, and states
that are fine are not shown. The one exception is a banner that fails mid-display: VPX's notice
shows what is left of that alert's 3 s (see "When the banner can't show"). VPX's notice carries the plugin's alerts only where the banner can't
show (the list above), or when `StatusBanner = 0`, and there it shows every state as before.

Notices from other plugins, such as VPX's sample HelloWorld plugin, are theirs. A player who
finds them distracting switches those plugins off in VPX's plugin settings.

## Not changed

- The notice rules and their tests. `StatusNotifier` and `PinMameHint` still return the same
  actions. Only the step that hands an action to VPX now hands it to the banner when the banner
  can show.
- The texts, apart from the marker becoming an icon.
- The hover caption, which stays small beside the light.

## Open

- **A short fade in and out** (150 ms) where the platform animates it for free (Core Animation,
  layered-window alpha), or none, so all three platforms match. This note proposes none.
- **Readability over a busy playfield** at 65% opacity and 14 DIPs, to be judged in the live
  check. If it is too faint, raise the opacity before the size.

## Work

1. The banner window and its drawing on macOS, behind `StatusBanner`, checked in a live VPX run.
2. Windows, checked on Windows hardware.
3. X11, with the font check and the fallback.
4. README settings table.
5. SB-7681, on all three platforms: bottom placement, the subtler look, the 3 s lifetime and
   `StatusBannerPosition`. `StatusBanner`'s description no longer says "yellow on black". Live
   checks on the Mac rig and the Windows VM.
