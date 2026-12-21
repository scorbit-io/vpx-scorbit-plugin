# Diagnostic events (SB-7706)

When a player reports that Scorbit isn't working, some of the answer is only in the plugin: what it
showed the player, and why it chose that. From wire protocol 1.4 the plugin sends these facts to the
Scorbit VPX Helper as diagnostic events, and the Helper keeps them in its diagnostics summary. The
plugin writes no file of its own.

## What is sent

| Code | Event | Text |
|---|---|---|
| 1 | The banner can't show, so VPX's notices are used | why, as the plugin logs it |
| 2 | VPX was started with `-Ini` | the settings file's name, never its folder |
| 3 | The status light's mode while a table plays | `light corner 2`, `light off`, or `unavailable: <why>` |
| 4 | A `[!]` or `[?]` status line shown as the banner | the line as shown |
| 5 | The same, shown as VPX's notice | the line as shown |

Codes 1 to 3 are states. Each session that accepts diagnostics is told the current ones when it
starts, and then each change. A restarted Helper therefore learns them again. The banner's reason
(code 1) is sent when it first applies, and there is no event for it clearing. `unavailable` (code 3)
is reported where the platform tells the plugin the light failed, which today is X11. It holds for
the rest of that game.

A status line is sent when it shows, and again only if it shows again after 60 seconds. All-well
(`[OK]`) lines are not sent. While no Helper is connected, lines wait in a queue that keeps the
newest 32. A session that does not accept diagnostics drops them.

Text is cut to 200 bytes of UTF-8, and it carries file names only, never paths.

## On the wire

`DiagEvent`, type 96, goes from the plugin to the Helper with no response: a `u16` code, a `u64`
UTC timestamp in milliseconds since the Unix epoch, and the text as a string. The plugin sends it
only when the session negotiated minor 4 and both Hello and HelloAck set capability bit 16
(`diagnostics`). Older Helpers receive none. `src/WireProtocol.h` has the layout, and
`test/WireCodecTest.cpp` has a pinned frame.
