# ymtui

Search YouTube Music from a POSIX terminal. Save songs across searches for
the current session and press Enter on a song to open its official page in
your default browser. The browser handles playback. Closing ymtui leaves
the browser alone.

## Build and run

Use a C11 compiler, POSIX make or bmake, libcurl 7.66 or newer, and json-c
with their development headers. Clang is the default. The interface uses
termios and ANSI escape sequences directly. Use a UTF-8 locale and a terminal
at least 42 columns wide and 10 rows tall.

```sh
bmake
bmake check
./ymtui
./ymtui moonlight sonata
```

You can substitute `make` for `bmake`. To install just the executable in
your local bin directory, run `bmake install PREFIX="$HOME/.local"`.
Override `CC`, `CPPFLAGS`, `CFLAGS`, or `LDFLAGS` on the make command line
as needed. Run `bmake clean` before changing compilers or flags.

Opening links requires `xdg-open` on Linux and other Unix desktops, or
`open` on macOS. Search works without a launcher. Set `NO_COLOR=1` for
monochrome display.

## Keys

With no initial query, ymtui starts in the search field.

| Key | Action |
| --- | --- |
| / | Start a fresh query |
| Enter | Submit the query or open the highlighted song |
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

- The search model follows the supplied `youtube_engine.py` concept. The C
  implementation sends a songs-only request directly to YouTube Music.
  No Python runtime, API key, login, audio extraction or downloads are needed.
- The web client's search endpoint is unofficial. Changes to the client
  version, song filter or response structure may require updating `engine.c`.
  Results use the first page (up to 50 songs) with English interface labels.
- The saved list holds 50 tracks in memory and is cleared on exit.
- libcurl's multi interface waits on network activity and keyboard input
  together. Submitting a new query cancels the previous request.
- `make check` runs offline parser tests against synthetic responses.
