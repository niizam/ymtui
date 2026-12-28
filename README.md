# ymtui

Search and play YouTube Music from a POSIX terminal. Save songs across
searches for the current session. Enter plays a matching file from your
ytengine library first. Online playback requires YouTube Music to return
a directly playable Opus/WebM stream. If it refuses, the status line shows
the service's reason.

## Build and run

Use a C11 compiler, POSIX make or bmake, libcurl 7.66 or newer, json-c and
libsystemd with their development headers, plus ffplay at runtime. Clang is
the default. The interface uses termios and ANSI escape sequences directly.
Use a UTF-8 locale and a terminal at least 42 columns wide and 10 rows tall.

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

Linux sessions with a user DBus expose the current song through
`org.mpris.MediaPlayer2.ymtui`, including title, artist, album and playback
state. Set `NO_COLOR=1` for monochrome display.

## Existing ytengine downloads

`--local` opens the first 50 matching files in
`~/Downloads/ytengine/downloads` without contacting YouTube. Set
`YMTUI_LIBRARY` to use a different directory. The player matches by
the 11-character video ID in filenames like `Artist - Title [video_id123].webm`.
It also recognizes local MP3 and M4A files. The library is read-only.

## Keys

With no initial query, ymtui starts in the search field.

| Key | Action |
| --- | --- |
| / | Start a fresh query |
| Enter | Submit the query or play the highlighted song |
| l | List local downloads |
| x | Stop playback or cancel a download |
| Esc | Cancel editing |
| Backspace, Ctrl-U | Delete one character or clear the query |
| j, k or arrows | Move down or up |
| Page Up, Page Down | Move by one screen |
| g, G | Jump to first or last |
| s | Save or remove the highlighted song |
| Tab | Switch between results and saved songs |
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
- `--video VIDEO_ID` starts playback directly using an 11-character ID.
  This mode displays the ID as the title. Search results retain their
  title, artist and album. Both modes check the local library first.
- ymtui selects an Opus audio stream from the player response, downloads it to
  a temporary file, and passes that file to ffplay. It does not implement a
  general media decoder or format conversion layer.
- The web client's search endpoint is unofficial. Changes to the client
  version, song filter or response structure may require updating `engine.c`
  or `playback.c`.
  Results use the first page (up to 50 songs) with English interface labels.
- The saved list holds 50 tracks in memory and is cleared on exit.
- libcurl's multi interface waits on network activity and keyboard input
  together. Submitting a new query cancels the previous request.
- Pressing Enter again stops the current worker and starts the selected song.
- `make check` runs offline parser tests against synthetic responses.
