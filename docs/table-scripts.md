# Table scripts for Scorbit

An original table, one with no ROM for Scorbit to recognise, can identify itself to
Scorbit and report its game from its script. The calls mirror the Scorbit SDK's:

```vbscript
Dim Scorbit
On Error Resume Next
Set Scorbit = CreateObject("Scorbit.Table")
On Error Goto 0
If IsObject(Scorbit) Then Scorbit.Declare "<machine uuid>"

' later, from the table's game logic
If IsObject(Scorbit) Then
   Scorbit.SetGameStarted 0          ' 0 start button, 1 lobby
   Scorbit.SetCurrentBall 1
   Scorbit.SetActivePlayer 1
   Scorbit.SetScore 1, 12340         ' player, score[, feature]
   Scorbit.AddMode "MB:Multiball"
   Scorbit.Commit
End If
```

VPX hands that `CreateObject` to this plugin. Without the plugin it fails, which is why
the script guards every use: the table must still run on a VPX without Scorbit.

The Scorbit SDK also ships a VBScript binding over `Scorbit.Table`, with the SDK's names and every
call guarded, as `scorbit-<version>.vbs` from each SDK release. The plugin bundles one pinned
release (`cmake/scorbit_binding.cmake`, today `scorbit-2.0.8.vbs`) and adds it to
`<prefPath>/scripts/` when it loads, where VPX's `GetTextFile` finds it. It only adds: a file of
that name already there is left as it is, and other versions are never touched, so a table loads
the exact version it was written for:

```vbscript
On Error Resume Next
ExecuteGlobal GetTextFile("scorbit-2.0.8.vbs")
On Error Goto 0
ScorbitInit "<machine uuid>"
```

A table that uses the binding should also ship its `scorbit-<version>.vbs` beside itself, for a
VPX without the plugin. See [`vbs-sdk.md`](vbs-sdk.md).

| Call | Does |
|---|---|
| `Declare uuid` | names the Scorbit machine: a uuid in 8-4-4-4-12 hex, any case |
| `SetGameStarted origin` | 0 start button, 1 lobby |
| `SetGameFinished` | ends the game and commits |
| `SetCurrentBall ball`, `SetActivePlayer player` | |
| `SetScore player, score[, feature]` | score up to 2^53; feature defaults to 0 |
| `AddMode mode`, `AddModeExpiring seconds, mode` | mode names up to 128 bytes |
| `SetModeCompleted mode`, `RemoveMode mode`, `ClearModes` | |
| `Commit` | sends every call since the last commit, in order |

Calls are held in the plugin until `Commit`. An argument that does not fit, such as a
malformed uuid, a score past 2^53 or a long mode name, is logged and ignored rather than
raised as a script error; a call with the wrong number of arguments is still a script error.
Game calls made before `Declare`, or before the table starts, are dropped. The script runs
before the table starts, so a `Declare` made then goes to Scorbit at table start; one
made later goes at once.

When PinMAME runs a ROM the ROM wins: `Declare` and the game calls are logged and ignored.
An older Scorbit VPX Helper that does not support table scripts gets the table as it would
without a `Declare`, and no game calls.

With a `Declare`, the plugin sends the Scorbit VPX Helper the table, VPX and preferences folders, which
it needs to find the table's script. Those paths never appear in the log.

## Reading back

`Scorbit.Table` also exposes read-only state a script can poll from a timer. Nothing here
raises a script error: an index out of range, or a call while the Scorbit VPX Helper can't answer, reads as
`""`, `0`, `False` or the "none" value given below.

| Member | Type | Reads |
|---|---|---|
| `Version` | String | the plugin's version |
| `ApiLevel` | Integer | 2: the game calls and everything in this table. An object without `ApiLevel` is level 1, the game calls only |
| `SystemState` | Integer | 0 ok, 1 not paired, 2 offline, 3 degraded; -1 before the Scorbit VPX Helper's first status |
| `SessionState` | Integer | 0 no game, 1 tracking, 2 no data, 4 indicator hidden; -1 before the first status |
| `AuthStatus` | Integer | 0 not authenticated, 1 authenticating, 2 checking pairing, 3 unpaired, 4 paired, 5 authentication failed; -1 until the Scorbit VPX Helper reports it |
| `StatusText` | String | the Scorbit VPX Helper's support text, often empty |
| `MachineUuid` | String | the uuid the table declared; `""` before `Declare` and while a ROM runs, since the ROM then identifies the table and the uuid is not sent |

**Leaderboards.** A request returns an id, and the result arrives later under that id:

```vbscript
id = Scorbit.RequestTopScores(0, 0, 0, 10, "")   ' scope, period, vpinFilter, limit, since
' later, from a timer
If Scorbit.TopScoresResult(id) = 0 Then
   For i = 0 To Scorbit.TopScoresCount(id) - 1
      Debug.Print Scorbit.TopScoresRank(id, i) & " " & Scorbit.TopScoresName(id, i) & " " & Scorbit.TopScoresScore(id, i)
   Next
   Scorbit.ReleaseTopScores id
End If
```

| Member | Type | Reads |
|---|---|---|
| `RequestTopScores(scope, period, vpinFilter, limit, since)` | Integer | a request id, or 0 when leaderboards can't be served now (no Scorbit VPX Helper connected, an older one, or the table not yet started) or an argument is out of range. scope 0 machine, 1 variant, 2 game; period 0 all time, 1 14 days, 2 30 days, 3 90 days, 4 180 days, 5 365 days; vpinFilter 0 any, 1 virtual only, 2 physical only; limit 1 to 20; since `""` or a UTC ISO-8601 time (up to 32 bytes) that replaces period |
| `TopScoresResult(id)` | Integer | -1 no result yet, or an id not held; 0 ok, 1 not paired, 2 Scorbit error, 3 failed, 4 superseded by a table change; 5 no table declared, 6 not supported by the Scorbit VPX Helper, 7 the request or its answer was malformed, 8 connection lost before the answer |
| `TopScoresAge(id)` | Integer | seconds since Scorbit was asked for these scores |
| `TopScoresCount(id)` | Integer | entries, 0 unless the result is 0 |
| `TopScoresRank(id, i)`, `TopScoresScore(id, i)` | Integer, Double | entry `i`, from 0. Scores are exact up to 2^53 |
| `TopScoresName(id, i)`, `TopScoresInitials(id, i)`, `TopScoresCreated(id, i)` | String | display name, initials, and when the score was made, as Scorbit gives it |
| `TopScoresFlags(id, i)` | Integer | bit 0 played on a virtual table, bit 1 verified, bit 2 verified by NFC |
| `ReleaseTopScores(id)` | | forgets a result |

The plugin keeps the eight most recent results; a ninth evicts the oldest, whose id then
reads as -1. The Scorbit VPX Helper answers repeated requests from a cache, so polling the result is
cheap, and a request repeated within a minute may be answered with the scores it already holds.

**Players.** Slots are 1 to 9, as the game numbers its players.

| Member | Type | Reads |
|---|---|---|
| `PlayerClaimed(slot)` | Boolean | a Scorbit player has claimed the slot |
| `PlayerId(slot)`, `PlayerName(slot)`, `PlayerInitials(slot)` | String | the claimed player; the name is their preferred name when they set one |
| `PlayerClaimLink(slot)` | String | for an unclaimed slot, the link a player opens to claim it, for a QR code on the table |
| `PlayerPicture(slot)` | String | the full path of the claimed player's picture, a JPEG, or `""` |

A picture file belongs to the plugin and lasts until the slot's claim or picture changes,
the table ends, or the plugin unloads; load it, or copy it, rather than keeping the path.

Leaderboard results, players and pictures belong to the table: they are cleared when the
table ends, and players and pictures also when the connection to the Scorbit VPX Helper ends.
A Scorbit VPX Helper that does not serve them leaves every member at its "none" value, so a
script written for them still runs.

## Gameplay settings

Scores are only comparable between games played under the same rules. Expose every setting
that changes how a score is made as a VPX Table Option: balls per game, extra balls,
difficulty, tilt sensitivity, rule toggles. Players then see them in VPX's options menu, and
the table's settings file records them.

```vbscript
Sub Table1_OptionEvent(ByVal eventId)   ' 0 table started, 1 option changed, 3 menu closed
   OptionBallsPerGame = Table1.Option("Balls per game", 3, 5, 1, 3, 0, Array("3", "4", "5"))
End Sub
```

- `Table.Option(name, min, max, step, default, unit[, labels])` registers the option the first
  time it is read and returns its value. `unit` is 0 for a plain number, or 1 to show a fraction
  from 0 to 1 as a percentage. With `labels`, `step` must be 1, `min` and `max` whole numbers, and
  there must be one label per value.
- Read options in `<TableName>_OptionEvent`, not in `_Init`: VPX raises the option event after
  `_Init`, and again whenever the player changes an option.
- Apply a changed setting at the next game start, never during a game.
- Keep option names stable. VPX stores each value under its option's name, so renaming an option
  loses what players have set. Names that differ only in spaces or punctuation are the same
  option.

This is best effort. An option left at its default may have no entry in the settings file, and
VPX can be pointed at another settings file, so the file alone does not always give the values a
game was played under.

[`sample-table.vbs`](sample-table.vbs) puts it all together: a guarded
`Scorbit.Table`, `Declare`, the game calls, a balls-per-game option, and the reading-back
members polled from a timer.
