# Example 09: Display

A guest with a small pixel display and a USB keyboard, in a window on Linux or Windows. The
window stands in for a dot-matrix panel: 1-bit or 256 colours, any size up
to 1024x1024.

## Build and run

The window is drawn by [hxui](https://github.com/MicrogarbageLabs/hxui).
The front panel's interface is [hxuui](https://github.com/MicrogarbageLabs/hxuui)'s.
Fetch their releases once, then build:

```
./get-hxui.sh
../common/get-hxuui.sh
hxide build --all-targets
./dist/host/debug/display
```

It needs the library: the kit has it in `lib/`, and in the repo it's
`hxide build release -t linux` (or `-t windows`) at the top.
`dist/host-windows/debug/display.exe` is the same host for Windows.

```
./dist/host/debug/display --color --size=320x240 --scale=3
./dist/host/debug/display --color --size=320x240 --scale=3 --bus=10000 --changed
./dist/host/debug/display dist/keys/debug/keys.elf
./dist/host/debug/display dist/menu/debug/menu.elf
./dist/host/debug/display dist/panel/debug/panel.elf
./dist/host/debug/display --size=240x128 dist/panel/debug/panel.elf
./dist/host/debug/display --dump=frame --frames=10
```

## The shell on it

Build `../05_shell` and its programs first (its README), then:

```
./dist/host/debug/display --shell
```

It's a whole device: the shell's prompt on a 320x240 colour screen, typed on
with the USB keyboard. `/host` has the programs: try `/host/snake.elf`, or
`/host/gfxdemo.elf`, `/host/notepad.elf` and `/host/panel.elf`, which are this
folder's `demo.c`, `keys.c` and `panel.c`. Shift+Page Up looks back; Ctrl+Alt+Backspace ends a program.
Any other `--size` works, from about 128x64. See `docs/terminal.md`.

## A character LCD

```
./dist/host/debug/display --lcd=16x2
./dist/host/debug/display --lcd=20x4,0
./dist/host/debug/display --lcd=20x4 --shell
```

A display of lines of characters instead of pixels, drawn as one looks. It starts
with `menu-lcd.c`, a settings menu for these: up and down pick a setting, left and
right change it, Enter edits. Asked for `menu.elf`, the host runs this one there.
It fits itself to the display: the second has no characters that programs can
redraw, so its bar is made of `#`. `lcd.c` is a smaller example, a level meter.
With `--shell`, whatever a program prints is on it. See `docs/text-lcd.md`.

## A window for a board

A board with no screen or keyboard can have a window on a PC as both, over its
USB serial port. That's [mgLCD](https://github.com/MicrogarbageLabs/mgLCD), a project of
its own. These programs run there too: `../../boards/nucleo-h745` has the
firmware for it.

## The host's options

| Option | |
|---|---|
| `--size=WxH`, `--color` | the screen; 128x64 and 1-bit unless given |
| `--lcd=CxR`, `--lcd=CxR,N` | a character LCD of C columns and R rows, N of its characters (8) for programs to draw |
| `--grey=BITS` | shades of grey instead: 2 bits is 4 shades, 4 is 16. Lines, curves and letters get smooth edges |
| `--scale=N`, `--no-dots` | window pixels a dot, and the gap between them |
| `--buffers=1` | one buffer instead of two |
| `--bus=KHZ` | takes as long as a panel on a serial bus that fast |
| `--changed` | outlines what each frame sent; F11 turns it on and off |
| `--uk` | the keyboard's layout; US unless given |
| `--unplugged` | starts with no keyboard; F12 plugs it in and out |
| `--shell` | the shell, as above |
| `--files=DIR` | that folder as `/host`, to read |
| `--type=TEXT` | types on its own; `\n` is Enter, `\t` Tab, `\e` Escape, `\u` `\d` `\l` `\r` the arrows |
| `--dump=PREFIX` | writes PPM images, with no window |
| `--frames=N`, `--seconds=N` | stops after that many |
| `--shot=FILE` | saves the window's picture at the end |

Give it another guest's `.elf` to run that instead of the demo: `menu.elf`
is a device's settings menu, `keys.elf` a notepad to type on, `panel.elf` an
instrument's front panel.

**In the menu**, up and down pick a page and Enter opens it. On a page, Tab or
up and down move, left and right change a value, and in a text field you just
type. Escape goes back. After Quit the last picture stays up
until you close the window.

## What this demonstrates

- **Drawing from a guest** (`demo.c`, with `../common/guest/gfx.h`):
  the calls write commands into a small buffer, and the host's native
  library draws them.
- **Sending only what changed.** The demo draws everything again every
  frame. With two buffers the host compares them, and only what came out
  different goes to the panel. `--changed` shows it, and with `--bus` you
  see what it's worth: 320x240 in colour at 10 MHz runs at about 8 frames
  a second with `--buffers=1`, and 27 with two.
- **A graphical interface** (`menu.c` and `panel.c`, with hxuui and
  `../common/guest/hxuu_guest.h`): buttons, sliders, lists, text fields and
  windows, declared as a list of items that show the program's variables. It
  is made for 1-bit screens and lays itself out for any size, with letters twice as big from 320x200 up
  (`--letters=N` says what the screen needs); `--color` gives the same
  shapes in colour.
- **A USB keyboard** (`keys.c`, with `../common/guest/input.h`). The
  window's keys go to a pretend USB keyboard, and through the USB host as
  they would on a device with a real one. See `docs/usb-host.md`.
- **A display backend** (`display_hxui.c`): the functions a panel's driver
  has to supply, here for a window. See `docs/display.md`.
