# Xsixel

Xsixel runs an X11 display inside a SIXEL terminal. X applications can connect from another shell on the same machine. Xsixel draws their windows and forwards keyboard and mouse events. You can run one application directly or let a window manager arrange several.

At startup Xsixel asks the terminal for its primary device attributes. It exits before drawing if the reply omits SIXEL or the terminal does not answer within one second. Over SSH or inside a multiplexer, the reply must reach Xsixel.

## SIXEL+ negotiation

Xsixel also probes for SIXEL+ version 1. A capable client can advertise lossless
RGB24 updates, vertical scroll copies, decoded-frame acknowledgments, a local
cursor, and live desktop resize. Xsixel selects the features the client offers.
Ordinary SIXEL terminals use the standard rendering path with cell-aligned
damage updates when the terminal geometry permits them.

- `-sixel-auto` negotiates and falls back to SIXEL by default.
- `-sixel` (also `-no-sixel-plus`) forces plain SIXEL.
- `-sixel-plus` requires a SIXEL+ announcement.
- `-no-rgb24`, `-no-scroll-copy`, `-no-frame-acks`, `-no-localcursor`, and
  `-no-autoresize` disable individual features. The corresponding switches
  without `no-` re-enable features the terminal offers. Scroll copies require
  RGB24 and frame acknowledgments.

In automatic mode, `-rgb24` also permits the legacy RGB24 handshake. See the
[SIXEL+ wire protocol](SIXEL-PLUS.md) for message formats, receiver state,
and worked examples.

## Dependencies (Debian / Ubuntu)

```sh
# Build Xsixel with keyboard support
sudo apt install build-essential meson ninja-build pkg-config \
  libx11-dev libpixman-1-dev libxfont-dev libxkbfile-dev libmd-dev \
  libsixel-dev libncurses-dev zlib1g-dev x11-xkb-utils xkb-data

# Try the examples below (mcookie, xauth, xev, xterm and Window Maker)
sudo apt install util-linux xauth x11-utils xterm wmaker

# Optional: run the Xsixel test suite
sudo apt install python3-xlib xauth libsixel-bin ffmpeg
```

The installed `presentproto` headers must be version 1.4 or newer. If your
distribution ships older headers, install xorgproto 2024.1 or newer first and
put its pkg-config directory on `PKG_CONFIG_PATH`.

## Build

From the root of the XLibre checkout, configure and compile Xsixel:

```sh
meson setup build-xsixel --buildtype=release --wrap-mode=nofallback \
  -Dxsixel=true -Dxorg=false -Dxvfb=false -Dxnest=false \
  -Dglamor=false -Dglx=false -Ddri1=false -Ddri2=false -Ddri3=false -Ddrm=false
ninja -C build-xsixel hw/xsixel/Xsixel
```

The executable is `build-xsixel/hw/xsixel/Xsixel`. You can run it directly from the checkout.

To run the tests, enable them in the same build directory:

```sh
meson configure build-xsixel -Dtests=true
meson test -C build-xsixel --suite xsixel --print-errorlogs
```

The framebuffer tests start Xsixel on a pseudo-terminal, draw through X11,
and compare the decoded SIXEL and SIXEL+ output with pixels read back from X11.
They run without a graphical login or a physical SIXEL terminal.

## Try a bare X11 display

1. Open a SIXEL-capable terminal. For an xterm built with SIXEL support, you can open one with `xterm -xrm '*decTerminalID: vt340'`. With plain SIXEL, size the terminal before starting Xsixel.
2. In that terminal, from the source root, choose an unused local display number. These commands use `:90`, `xauth`, and `mcookie`:

   ```sh
   xauth add :90 . "$(mcookie)"
   build-xsixel/hw/xsixel/Xsixel :90 -nolisten tcp -auth "${XAUTHORITY:-$HOME/.Xauthority}"
   ```

3. Leave Xsixel running. In another shell on the same machine, with the same user and Xauthority file, run:

   ```sh
   DISPLAY=:90 xev
   ```

The initial screen is empty. Once the event window appears, move the pointer into it, click, and type. The shell running `xev` prints the events.

### Partial updates over SSH

With the default fixed palette, Xsixel automatically uses partial redraws when it can determine the terminal’s cell dimensions. A cursor blink or a small window change then sends a cell-aligned rectangle. This works alongside `ssh -C`. When the tty fills up, Xsixel keeps handling input and combines new damage until it can send the next image.

Xsixel needs the terminal’s cell dimensions to place patches. For xterm, `xterm -b 0 -xrm '*decTerminalID: vt340'` gives a viewport without an internal border. Xsixel sends full frames if it cannot determine the cell size, when damage reaches the bottom margin, or with adaptive or high color. Partial updates have been tested in xterm. Pass `-nodamage` to the remote Xsixel command to force full frames if your terminal misplaces patches or scrolls the desktop. Existing commands that include `-damage` still use automatic selection.

### Color quality

Add `-colors adaptive` to the Xsixel command for photos, gradients, and desktop themes. It chooses up to 256 colors from the current frame. The default, `-colors fixed`, uses the xterm palette and avoids the work of picking a new palette on each repaint.

For terminals that retain the color of each pixel when a SIXEL palette entry is redefined, `-colors high` can encode up to 32,768 colors in one image. It can produce more terminal output. On Windows Terminal and xterm, use `adaptive` if earlier parts of a high-color image change color as later parts are drawn. [Windows Terminal palette behavior](https://github.com/microsoft/terminal/issues/20588)

### WSL2 with a read-only X11 socket directory

If startup reports `failed to bind listener`, check the mount with `findmnt -T /tmp/.X11-unix -o TARGET,OPTIONS`. WSLg can mount that directory read-only (`ro`), which prevents Xsixel from creating `X90` even when display 90 is free.

On Debian or Ubuntu, install `bubblewrap` and prepare a socket directory once:

```sh
sudo apt install bubblewrap
install -d -m 700 "$HOME/.cache/xsixel"
install -d -m 1777 "$HOME/.cache/xsixel/sockets"
```

In **both** the Xsixel terminal and the client terminal, enter a shell that sees this private directory at the standard X11 path:

```sh
bwrap --dev-bind / / --bind "$HOME/.cache/xsixel/sockets" /tmp/.X11-unix -- bash
```

Then use the ordinary `:90` commands above or the Window Maker example below. Both shells share the same socket and authority file. Other shells retain their usual WSLg display. Type `exit` to leave each private shell when finished.

## Try Window Maker

Start Xsixel as above. In the second shell, run Window Maker and open an xterm on the same display:

```sh
export DISPLAY=:90
wmaker --dont-restore --no-autolaunch --static &
xterm -geometry 40x12+20+40
```

The flags start a trial session with saved applications and automatic preference updates disabled. Window Maker should draw a title bar around the new xterm. Drag the title bar to move the window, then click inside and type. This two-shell setup keeps Xsixel attached to the terminal and works without `startx`.

Press **Ctrl-C in the terminal running Xsixel** to stop the display and disconnect its clients. With plain SIXEL, restart Xsixel after resizing the terminal. Xsixel tries SGR pixel mouse mode (1016) on every terminal. If the terminal confirms it, the pointer moves at pixel resolution. Otherwise, terminals with mouse reporting move the pointer one character cell at a time. The current keyboard mapping supports printable ASCII, arrows, Return, Tab, Escape, and Backspace.

### Run Window Maker over SSH

From a SIXEL-capable terminal, run the following as one command. Replace `user@host` and the path to the remote Xsixel executable. Choose an unused display on that host. Both Xsixel and Window Maker run there.

```sh
ssh -t user@host '
  set -e
  export DISPLAY=:90
  log=$(mktemp "$HOME/xsixel-session.XXXXXX")
  XAUTHORITY=$(mktemp)
  export XAUTHORITY
  cleanup() {
    rm -f "$XAUTHORITY"
    printf "\nSession log: %s\n" "$log" >&2
  }
  trap cleanup EXIT
  trap "exit 130" INT
  trap "exit 1" HUP TERM
  xauth add "$DISPLAY" . "$(mcookie)"

  {
    "$HOME/devel/dyne/xlibre/build-xsixel/hw/xsixel/Xsixel" "$DISPLAY" \
      -auth "$XAUTHORITY" -nolisten tcp -terminate -displayfd 3 \
      3>&1 >/dev/tty |
      { read -r ready && exec wmaker --dont-restore </dev/null; }
  } >>"$log" 2>&1
'
```

Xsixel draws directly to the SSH terminal and signals Window Maker through the pipe when the display is ready. Diagnostic messages go to the remote session log. Press **Ctrl-C** to end the session and see the log path.

## Copyright and license

Copyright (C) 2026 by the Dyne.org foundation

Designed, written and maintained by Denis Roio <jaromil@dyne.org>

SPDX-License-Identifier: X11 OR MIT OR AGPL-3.0-or-later

You may use the Xsixel code and documentation under your choice of the
[X11 License](https://spdx.org/licenses/X11.html), the
[MIT License](https://spdx.org/licenses/MIT.html), or the
[GNU Affero General Public License, version 3 or later](https://spdx.org/licenses/AGPL-3.0-or-later.html).
