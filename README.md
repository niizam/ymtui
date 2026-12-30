# ymtui

Search and play YouTube Music from a POSIX terminal. Your queue and saved
songs survive restarts. Enter checks the audio cache and local library
before requesting audio online. Online playback requires YouTube Music to return
a directly playable Opus/WebM stream. If it refuses, the status line shows
the service's reason.

## Build and run

Use a C11 compiler, POSIX make or bmake, and the development headers
for libcurl 7.66 or newer and libopus. Clang is
the default. The interface uses termios and ANSI escape sequences directly.
Use a UTF-8 locale and a terminal at least 42 columns wide and 10 rows tall.

Audio output uses [miniaudio v0.11.26](https://github.com/mackron/miniaudio)
from `vendor/miniaudio.h` (upstream Git blob
`b8f61372d97c88b54b97227a5d1d60902726b8e4`). The header includes the
public domain and MIT-0 license options. `output.c` compiles the
implementation once. On Linux, miniaudio loads an available audio backend
at runtime, such as PulseAudio (including PipeWire's PulseAudio service)
or ALSA. A working audio device is required for playback.

The repository includes [hojson](https://github.com/luphi/hojson/blob/main/hojson.h)
in `vendor/hojson.h` under the 0BSD license. The original license is
included in the header. Its upstream Git blob is
`7185b3a007e3661d1bf03a65b41c21543982fd15`. Only `json.c` compiles
the implementation. It handles JSON request quoting and normalizes
escaped Unicode before parsing responses.

```sh
bmake
bmake check
./ymtui
./ymtui --local
./ymtui --video jNQXAC9IVRw
./ymtui moonlight sonata
```

You can substitute `make` for `bmake`. To install just the executable in
your local bin directory, run `bmake install PREFIX="$HOME/.local"`.
Override `CC`, `CPPFLAGS`, `CFLAGS`, or `LDFLAGS` on the make command line
as needed. Run `bmake clean` before changing compilers or flags.

Linux sessions with a user D-Bus expose `org.mpris.MediaPlayer2.ymtui`.
ymtui speaks the D-Bus wire protocol directly over a Unix socket. It
uses `DBUS_SESSION_BUS_ADDRESS` (filesystem or abstract Unix sockets),
falling back to the user runtime directory when the address is unset.
No systemd or D-Bus library is required. Without a session bus the
terminal controls still work.
Desktop players can pause, resume, skip forward or back, stop, seek
and adjust the volume.
Metadata includes the title, artist, album, duration and the largest
available thumbnail URL in `mpris:artUrl`. Files without artwork use
the video ID for a default YouTube thumbnail URL. Your desktop decides whether
to fetch and display the artwork. Set `NO_COLOR=1` for monochrome display.

### Control ymtui over D-Bus

Run these commands in another terminal on the same user session while
ymtui is open. The standard MPRIS Player interface supports `Play`,
`Pause`, `PlayPause`, `Stop`, `Next`, `Previous`, `Seek` and `SetPosition`.
Positions and seek offsets use microseconds. `Volume` is a double from
0 to 1, `Shuffle` is a boolean and `LoopStatus` accepts `None`, `Track`
or `Playlist` for off, repeat one or repeat all.

```sh
dest=org.mpris.MediaPlayer2.ymtui
path=/org/mpris/MediaPlayer2
player=org.mpris.MediaPlayer2.Player

busctl --user introspect "$dest" "$path"
busctl --user get-property "$dest" "$path" "$player" Position
busctl --user call "$dest" "$path" "$player" PlayPause
busctl --user call "$dest" "$path" "$player" Seek x 10000000
busctl --user set-property "$dest" "$path" "$player" Volume d 0.60
busctl --user set-property "$dest" "$path" "$player" Shuffle b true
busctl --user set-property "$dest" "$path" "$player" LoopStatus s Playlist

dbus-send --session --print-reply --dest="$dest" "$path" "$player.Play"
dbus-send --session --print-reply --dest="$dest" "$path" "$player.Next"
dbus-send --session --print-reply --dest="$dest" "$path" \
  org.freedesktop.DBus.Properties.Set string:"$player" \
  string:LoopStatus variant:string:Track
```

### Search and manage the queue over D-Bus

Use `org.ymtui.Queue` on the same service and object as MPRIS. Queue
positions are **zero-based**. `Search` and `ListQueue` return an array of
structs (`a(usssssb)`). Each row contains the result or queue index,
video ID, title, artists, album, duration text and a boolean indicating
whether the ID matches the current queue cursor. Search indices apply
only to those results. Use the **video ID** to add or play a search hit.

| Method | Input | Effect |
| --- | --- | --- |
| `Search` | `s` query | Return up to 50 songs without changing the TUI search |
| `ListQueue` | none | Return all entries in queue order |
| `Add` | `s` video ID | Add to explicit picks, like `a` |
| `PlayNext` | `s` video ID | Schedule the song next, like `p` |
| `Play` | `s` video ID | Start now, adding the song if absent |
| `PlayAt` | `u` queue index | Start the entry at that position |
| `Move` | `uu` from, to | Move the entry to its final index |
| `Remove` | `u` queue index | Remove one entry |
| `Clear` | none | Clear the queue and cancel pending recommendations |

```sh
dest=org.mpris.MediaPlayer2.ymtui
path=/org/mpris/MediaPlayer2
queue=org.ymtui.Queue
ymqueue() { busctl --user call "$dest" "$path" "$queue" "$@"; }

ymqueue Search s "BLANCNEIGE ELFENSJON"
ymqueue Add s iqmwMQW0alQ
ymqueue PlayNext s iqmwMQW0alQ
ymqueue ListQueue
ymqueue Play s iqmwMQW0alQ
ymqueue PlayAt u 0
# With at least two entries
ymqueue Move uu 1 0
ymqueue Remove u 1

dbus-send --session --print-reply --dest="$dest" "$path" "$queue.Search" string:"moonlight sonata"
dbus-send --session --print-reply --dest="$dest" "$path" "$queue.ListQueue"
dbus-send --session --print-reply --dest="$dest" "$path" "$queue.Add" string:iqmwMQW0alQ
dbus-send --session --print-reply --dest="$dest" "$path" "$queue.Move" uint32:1 uint32:0
```

Listen for `org.ymtui.Queue.QueueChanged` and call `ListQueue` again after
edits. MPRIS `Next` skips immediately. `PlayNext` leaves playback running.
Unknown IDs initially display as their ID until metadata is available.
Playback methods acknowledge worker startup. Use MPRIS `PlaybackStatus`
to observe playback. A second simultaneous D-Bus search returns
`org.ymtui.Queue.Error.Busy`. Invalid positions return `OutOfRange`.

### Saved songs, local playback and downloads over D-Bus

These methods use the same `org.ymtui.Queue` interface and `ymqueue`
helper above. All four lists use the `ListQueue` row format. The first
field is a zero-based index within the returned list.

| Method | Input | Effect |
| --- | --- | --- |
| `ListSaved` | none | List persistent Saved entries |
| `ListLocal` | none | Scan the configured library and list up to 50 songs |
| `PlaySaved` | `u` index | Play from Saved |
| `PlayLocal` | `u` index | Play a local file from the latest Local listing |
| `Save`, `Unsave` | `s` video ID | Add to or remove from Saved |
| `Download` | `sss` video ID, directory, filename | Save the file and return its final path |
| `Autoplay` | `s` video ID | Preview the first Up next radio batch |
| `Recommendations` | `s` video ID | Preview songs from the Related tab |
| `StartAutoplay` | `s` video ID | Play the seed and load Up next and recommendations |

```sh
id=iqmwMQW0alQ
ymqueue Save s "$id"
ymqueue ListSaved
ymqueue PlaySaved u 0
ymqueue Unsave s "$id"
ymqueue ListLocal
ymqueue PlayLocal u 0
ymqueue Autoplay s "$id"
ymqueue Recommendations s "$id"
ymqueue StartAutoplay s "$id"
busctl --user --timeout=180s call "$dest" "$path" "$queue" Download sss \
  "$id" "$HOME/Music" "My custom name"

dbus-send --session --print-reply --dest="$dest" "$path" "$queue.ListSaved"
dbus-send --session --print-reply --dest="$dest" "$path" "$queue.PlayLocal" uint32:0
dbus-send --session --print-reply --dest="$dest" "$path" "$queue.Recommendations" string:"$id"
dbus-send --session --print-reply --reply-timeout=180000 --dest="$dest" "$path" \
  "$queue.Download" string:"$id" string:"$HOME/Music" string:"Another name.webm"
```

`Save` and `Unsave` are idempotent. Listen for `SavedChanged` and refresh
with `ListSaved`. Call `ListLocal` again after changing files. Selecting
a local track uses the local file for audio. Saved and Local playback
start a new automatic queue, keeping explicit picks.

`Autoplay` and `Recommendations` leave playback and the queue untouched.
Use a returned ID with `Add`, `Save` or `Play`. One lookup of each type
can run alongside a search and an active download.

`Download` accepts a directory and a separate filename. It adds `.webm`
if needed, reuses cached or local audio and preserves existing files.
The reply waits for validation and the final file. Other calls and the
TUI remain available. Client timeouts leave the download running. Press
`D` in ymtui to cancel it. A concurrent download returns `Busy`.

### Lyrics over D-Bus

`Lyrics` and `RomanizedLyrics` each take one video ID (`s`) and return
one UTF-8 string (`s`) with line breaks preserved. Both use the same
`org.ymtui.Queue` interface as the commands above. The requested song
does not need to be playing. Neither method changes the Lyrics tab,
the queue or playback.

```sh
dest=org.mpris.MediaPlayer2.ymtui
path=/org/mpris/MediaPlayer2
queue=org.ymtui.Queue
id=iqmwMQW0alQ

busctl --user --timeout=120s call "$dest" "$path" "$queue" Lyrics s "$id"
busctl --user --timeout=120s call "$dest" "$path" "$queue" RomanizedLyrics s "$id"

dbus-send --session --print-reply=literal --reply-timeout=120000 \
  --dest="$dest" "$path" "$queue.Lyrics" string:"$id"
dbus-send --session --print-reply=literal --reply-timeout=120000 \
  --dest="$dest" "$path" "$queue.RomanizedLyrics" string:"$id"
```

`Lyrics` requests the original text from YouTube Music. Like the TUI,
`RomanizedLyrics` sends lines containing Chinese, Japanese or Korean
characters to Google Translate for transliteration. Other lines pass
through unchanged. If no lines need romanization, it returns the original
text without contacting Google Translate.

One call of each kind can run concurrently. Errors under
`org.ymtui.Queue.Error` include `Busy` for a second pending call of the
same kind, `LyricsUnavailable` for a song without lyrics, and
`LookupFailed` when fetching or romanizing fails.

## Downloads

Downloads are saved by default to `$HOME/Music`, which is also the default
local library. The directory is created when you save a song if it does
not exist. `--local` opens the first 50 matching files there without
contacting YouTube. Set
`YMTUI_LIBRARY` to use a different directory for both downloads and local
playback. The player matches by
the 11-character video ID in filenames like `Artist - Title [video_id123].webm`.
The native decoder supports mono and stereo Opus in WebM with one packet
per block, as used by YouTube. MP3 and M4A files are skipped.

Press `d` to edit the folder and filename. Tab or Up/Down changes
fields. Use Left/Right, Home/End, Backspace and Delete to edit, or
Ctrl-U to clear the focused field. Enter saves and Esc cancels.
Folders can be absolute, relative to the working directory, or start
with `~/`. Missing directories are created. The filename gets a
`.webm` suffix if omitted.

The Local tab scans only the configured library directory. On Linux,
ymtui also stores the video ID in the file's `user.ymtui.video_id`
extended attribute when supported. Keep the default `[video_id]` suffix
for recognition on filesystems that lack extended attributes.

Validated online playback downloads stay in
`$HOME/.cache/ytm/cache/<video_id>.webm` after playback and across
restarts. There is no automatic eviction. You can delete files in
that directory to reclaim space.

Saving runs independently of playback. The download dialog copies
cached audio to the chosen destination. If there is no cached copy,
ymtui looks for a matching local file before downloading.
The final file appears only after
the WebM index has been checked. Existing files are preserved. Quitting
cancels any unfinished save. Opening Local refreshes the library.

## Queue and automatic playback

Press `p` to play the highlighted song next or `a` to append it to your
picks. Both leave playback running. The queue holds up to 50 explicit
picks. Adding a duplicate moves it instead of creating a second copy.

Press `Q` to see the queue. The current entry is marked `>`, explicit
picks `+`, Up next songs `*` and recommendations `~`. Enter plays an entry.
Use `J` and `K` to move the selection down or up, `r` to remove it and
`C` to clear the queue. Playing a track leaves it in the list.

Press `z` to shuffle without rearranging the list. Press `R` to cycle
through repeat one, repeat all and off. Repeat one applies to natural
track endings. Use `n` to skip or `b` to go back through playback history,
including shuffled tracks. Desktop Next and Previous do the same.

Changes to Queue and Saved are written immediately to
`$HOME/.cache/ytm/queue` and `$HOME/.cache/ytm/saved`. Both lists reload
without starting playback. Playback history is session-only.

### Session restore

ymtui saves the last played song, position, volume, shuffle and repeat
mode in `$HOME/.cache/ytm/state`. Position is checkpointed every five
seconds during playback and on pause, stop and exit. A finished track
resets to the beginning.

On restart the last track is paused. Press Space or send MPRIS `Play`
to resume. The audio device stays idle until then. A search query or
`--local` still opens the requested view. Explicit `--video VIDEO_ID`
starts that video instead. Batch `--list` leaves session state alone.

Starting a song from Songs, Saved or Local, or with `--video`, keeps your
explicit picks and replaces the automatic part with the Up next queue that
the YouTube Music web client builds for that song. ymtui sends the same two
`/youtubei/v1/next` requests as the web client: one for the watch page,
then one for the song's radio (`RDAMVM` plus the video ID) named by the
automix entry. The first radio batch, about 50 tracks, becomes the Up next
queue. Later radio batches are not fetched. Playing an entry from the
Queue tab keeps the rest of the queue. The queue loads in the background,
and if a track ends before it arrives, playback continues once it does.

When the picks and the Up next queue are used up, ymtui continues with the
recommendations from the song's Related tab, the "You might also like"
songs fetched with `/youtubei/v1/browse`. Duplicate entries are skipped.
Playback stops at the end unless repeat is enabled. `n` and MPRIS Next follow the same order. `C` in the Queue
tab also discards the pending Up next queue and recommendations.

## Lyrics

Tab cycles through Saved, Queue, Lyrics and the original view. Press `L`
to open Lyrics directly; press `L` again or Tab to return to the Songs or
Local view you came from. The Lyrics
tab shows the plain-text lyrics of the current track, as on the web
client's Lyrics tab, fetched with `/youtubei/v1/browse` when the track
starts. The source line, such as `Source: LyricFind`, follows the text.
The tab says when lyrics are loading, unavailable or could not be loaded.
Use `j`, `k`, Page Up, Page Down, `g` and `G` to scroll.

In the Lyrics tab, `r` switches between the original lyrics and romanized
lyrics for Chinese, Japanese and Korean. The romanization is fetched from
Google Translate, which receives the lyrics, and is kept for each track
until you quit. Blank lines and lines without CJK characters stay unchanged.
Romanized mode stays on when the track changes and romanizes the new lyrics.

Press `l` to open Local and `l` again to return to Songs. Each view keeps
its selection.

## Keys

With no initial query, ymtui opens Queue for a restored song or the search
field if there is no previous song.

| Key | Action |
| --- | --- |
| / | Edit the last submitted query with the cursor at the end |
| Enter | Submit the query or play the highlighted song |
| p | Play the highlighted song next |
| a | Append to your picks |
| n | Start the next queued track immediately |
| b | Play the previous track |
| z | Toggle shuffle |
| R | Cycle repeat one, all and off |
| Q | Toggle the Queue tab |
| J, K | Move the highlighted queue entry down or up |
| L | Toggle the Lyrics tab |
| r or Delete | Remove the highlighted queue entry |
| r (Lyrics) | Switch between original and romanized lyrics |
| C | Clear the queue while viewing Queue |
| l | Switch between local downloads and search results |
| Space | Pause or resume |
| Left, Right or `<`, `>` | Seek back or forward 10 seconds |
| `-`, `+` | Adjust volume by 5 percentage points (default 80%) |
| x | Stop playback or cancel its initial download |
| d | Open the download dialog. Enter saves and Esc cancels |
| D | Cancel a background save |
| Esc | Cancel editing |
| Backspace, Ctrl-U | Delete one character or clear the query |
| j, k or arrows | Move down or up |
| Page Up, Page Down | Move by one screen |
| g, G | Jump to first or last |
| s | Save or remove the highlighted song |
| Tab | Cycle through Saved, Queue, Lyrics and the previous view |
| q | Quit while browsing |
| Ctrl-C | Quit from either mode |

## Text output

```sh
./ymtui --list "Bach cello" > songs.tsv
```

Each row contains the title, artists, album, duration and watch URL,
separated by tabs. Empty results produce no rows. Search errors go to
standard error and return status 1.

## Design and limits

- The search and playback model follows the supplied `youtube_engine.py`
  concept for search and the supplied ytengine `get_player()` for playback.
  The C client searches YouTube Music and uses a fresh in-memory YouTube
  session for the watch page and player request. It uses the same public
  web key and visionOS client profile as ytengine. It runs without Python
  or yt-dlp and cannot play tracks requiring sign-in.
- `--video VIDEO_ID` starts playback using an 11-character ID and obtains
  online metadata from the player response when available. Local library
  entries use the filename for metadata.
- The player downloads the entire selected Opus stream before playback.
  With a known size it requests 4 MiB ranges. HTTP 403 on a range causes a
  restart from byte zero using the original URL. Unknown sizes use a
  single request. A 403 from the player or full stream requests a fresh
  URL. Playback and background downloads each allow three retries per
  track, including the full-stream fallback, with waits of 1, 2 and 4
  seconds. The worker indexes WebM packets, decodes them with
  libopus at 48 kHz and queues stereo PCM in a miniaudio ring buffer.
  Seeking decodes up to
  the target from an earlier packet to restore decoder state.
- The web client's search endpoint is unofficial. Changes to the client
  version, song filter or response structure may require updating `engine.c`
  or `playback.c`.
  Results use the first page (up to 50 songs) with English interface labels.
- The saved list holds up to 50 tracks.
- libcurl's multi interface waits on network activity and keyboard input
  together. Submitting a new query cancels the previous request.
- Pressing Enter again stops the current worker and starts the selected song.
- `make check` runs offline parser tests against synthetic responses and
  trimmed sample responses in `tests/`, and checks the queue, recommendation
  order, shuffle, previous and persistent storage.
- Optional `make check-dbus` runs offline queue integration tests in a
  private bus session. This test uses Python 3, `dbus-run-session`,
  `busctl` and `dbus-send`.
