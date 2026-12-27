# The shell on a small screen

Optional. A device with a screen normally starts straight into its own
program, which draws from the first frame ([display.md](display.md)), and none
of this is on it. For a device that should offer a shell instead, with a
keyboard ([usb-host.md](usb-host.md)) and no PC, this puts one on the screen.

Status: **in, and developed on the desktop** (`examples/09_display --shell`).
No board uses it yet.

```
cd examples/09_display
./dist/host/debug/display --shell
```

```
  shell, TUI programs        read and write bytes, as ever
     |
  VmHostTransport            as with a serial port or TCP (transports.md)
     |
  vm/vm_host_term.h          joins the three below; ends a stuck program
     |            |
  term/term.h     |          bytes into a grid of characters; keys into bytes
     |            |
  gfx/display.h  input/input.h
```

The guests needed no change: the terminal is one more transport.

## The terminal

- A 6x8 character: 53x30 on 320x240, 80x40 on 480x320, 21x8 on 128x64.
- The sequences programs written for xterm commonly send: moving, erasing,
  scrolling and its region, inserting and deleting, 256 colours, the alternate
  screen, frames shown whole (mode 2026), and UTF-8 for lines, blocks and a
  few signs. Accented letters lose their accents; the rest is a small box.
- On a 1-bit screen text is always legible: ink on paper, or turned over on a
  bright background.
- Lines that scroll off are kept. **Shift+Page Up** and **Page Down** look
  back; typing returns.
- It draws only the characters that changed, at most every 16 ms, and never
  waits for the panel.

Memory is the caller's, 4 bytes a character: `TERM_CELLS(cols, rows, history)`
counts the screen three times (as it is, the alternate one, as last drawn) and
the history once. 53x30 with 100 lines kept is 40 KB; 21x8 with none is 2 KB.

## Sharing the screen

A program that opens the display (`gfx.h`) has all of it, and one that opens
the key events (`input.h`) has all of those. When it closes them, or ends in
any way, the terminal is back as it was.

**Ctrl+Alt+Backspace** ends the program in front, whether or not it listens,
and leaves the shell that ran it: it reports `run: exit 130`. It's
`vm_system_stop_child` underneath, for the cooperative scheduler.

## How big it is

`SYS_TTY_SIZE` returns the console's rows and columns, or 0 where that isn't
known (a serial port). The shell uses it to edit lines longer than the screen
is wide, and to lay out `help`, `ls` and completions. The TUI makes its canvas
no bigger than the terminal, so what doesn't fit is cut off, and `tui_rows()`
and `tui_cols()` tell the program.

## What a board supplies

A display backend, a USB controller, and in its loop `vm_host_term_poll`
beside `usb_host_poll` and `input_poll`. Keys go to `vm_host_term_key` rather
than straight to `input_key`.

## Not yet

- **Programs laid out for 80x30** (`car`, `fire`) are cut off at 320x240.
  Snake fits. A smaller font would make room.
- **The mouse**, which the TUI can report, since there is none.
- **Several shells**, one at a time on the screen.
- **A blinking cursor**, or other shapes: it's a steady block.
- **Copying text**, and sound.
