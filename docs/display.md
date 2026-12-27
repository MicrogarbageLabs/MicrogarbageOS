# Display — design note

A small pixel display for microgarbage: a native drawing core, guests
that draw by sending it batches of commands, and a thin display HAL
under it for whatever shows the picture (a cheap SPI LCD, a
microcontroller's own LCD controller, an hxui window on the desktop).

Status: **the library, the syscalls and the desktop window are in**
(`include/gfx/`, `src/gfx/`, `vm/vm_host_gfx.h`, `examples/09_display`).
The driver for the first panel is written and tested on a PC against a
pretend one; the real one is on order. Programs have a small GUI, made for
1-bit screens first ([below](#the-gui)).

## Goals

- Low-resolution screens, about 128x64 to 400x240, up to 320x240 in colour.
- Two pixel formats: **1-bit** monochrome and **8-bit** indexed colour.
- Fast from a VM: pixels are written by native code.
- The same guest runs on every display with enough room for it.
- Everything but the panel driver can be built and tested on a PC.

Not in the first version: other formats, several apps sharing the
screen, scaling or rotating stamps, alpha blending, anti-aliased text,
3D.

## The layers

```
  guest app
     |  gfx.h: builds a command list in guest memory
     v
  SYS_GFX_*           checks ownership, pointers and sizes
     |
     v
  gfx core            draws into the buffer, tracks what changed (plain C)
     |  a buffer and its changed rectangles
     v
  display HAL         image dump | hxui window | Sharp LCD | LTDC | ...
```

This follows what the OS does already. The TUI service has a canvas on
the host, a batched draw call (`SYS_TUI_FLUSH_DRAW`) and per-VM tiles;
`audio_sink.h` has one producer and swappable outputs. The core has no
OS calls and knows nothing of VMs, so native code can use it as well.

## Pixels

| Format | Layout | 128x64 | 160x120 | 320x240 | 400x240 |
|---|---|---|---|---|---|
| 1-bit | leftmost pixel in a byte's high bit, 1 = ink | 1 KB | 2.4 KB | 9.6 KB | 12.5 KB |
| 8-bit | a byte a pixel, an index into 256 colours | 8 KB | 19 KB | 77 KB | 96 KB |

Rows are padded to a multiple of 32 bits (which is why 400 wide takes 52
bytes a row, not 50), so inner loops can go a word at a time. Two buffers
take twice this. The host supplies the memory, as it does the TUI's
sessions.

Whether "ink" is dark or light is the panel's business: the HAL inverts
if it has to.

**The palette.** The default is xterm's: 16 terminal colours (0-15), a
6x6x6 colour cube (16-231) and 24 greys (232-255). An app may replace
entries. The palette goes back to the default when the screen changes
owner. Entries are RGB888; a HAL converts them to what its panel takes.

## Drawing

The central operation is the **stamp**: copy a rectangle of a source
image to the screen, clipped, in one of these modes.

| Mode | What it does |
|---|---|
| copy | every pixel |
| keyed | every pixel but those of one index, chosen per call |
| mask | a 1-bit source: its set pixels in a given colour, the rest untouched |
| mask, opaque | the same, the rest in a second colour |
| or, and, xor | combined with what's there; for 1-bit screens |

A source is 1-bit or 8-bit. An 8-bit source on a 1-bit screen is an error
in the first version, not a silent dither. A 1-bit source works on both,
so fonts and icons should be 1-bit.

**Text** comes in two built-in fonts that cover ASCII, their bitmaps
drawn for this repo (CC0), 8 rows high and scaled by whole numbers: one 6
pixels a character for numbers and tables, and a proportional one for a
GUI. An even scale is smoothed: slopes are filled in and round corners cut,
while square corners and crossings stay square. At twice the size that
looks like a font drawn 16 pixels high, and it takes no memory. An app can stamp a font of its own.

**Primitives**, outlined or filled: rectangles, rectangles with round
corners, ellipses and circles, and polygons (up to 64 points, even-odd).
Also lines, polylines, fills with an 8x8 pattern of two colours, inverting
a rectangle, one pixel. Filled shapes come down to horizontal runs, so
there is one fast loop to tune.

**Vectors** are lists of points: the guest's `gfx_place` turns, scales and
moves one, and it's drawn as a polyline or a filled polygon.

No 2D accelerator (the STM32's DMA2D) is used for now.

Coordinates are signed 16-bit from the top left. Drawing outside the clip
rectangle is not an error; it just isn't drawn.

### The command list

A syscall per stamp could cost more than a small stamp does, so a guest
writes commands into its own memory and sends them together. Each is a
fixed header (operation, length) and its fields, little-endian and
aligned to 4 bytes. The length lets a reader skip what it doesn't know;
an unknown operation ends the list with an error.

One thing is kept from command to command, and from list to list: the
**clip rectangle**. A list may be sent in pieces (below), so it can't start
over with each. It starts as the whole screen when a VM opens it.

Sources are guest pointers. The syscall layer checks the whole source
against the caller's memory once per command, then the core runs without
checks. A guest can therefore draw into an array of its own and send it as
one stamp: effects such as `fire` run at the VM's speed, with one native
copy a frame.

A large list holds up every other VM while it runs. There is **a cap on
the work per call** (`VM_GFX_MAX_COST`, a little more than filling a
320x240 screen once), to be set from measurements on the board. A list
over it stops between commands and returns how far it got; the guest
library sends the rest.

## Showing a frame

`present` hands over what has been drawn. Only what changed is sent. The
library keeps a short list of changed rectangles (12) and merges those that
waste least when it is full, so it can only ever send too much, never too
little. The backend can have them widened: the Sharp panel takes whole
lines.

A guest always finds the picture as it left it, so it may draw only what
moves, or everything again. What happens in between depends on the buffers
and the panel:

| | One buffer | Two, and a panel with its own picture (SPI) | Two, scanned out (LTDC) |
|---|---|---|---|
| Memory | 1x | 2x | 2x |
| Sent | what was drawn on | what came out different | nothing: a flip at vblank |
| Then copied | nothing | what was sent | what was drawn on |
| Drawing waits | while it's sent | for the copy only | for the flip and the copy |
| Tearing | possible | possible | none |

**The copy.** After a swap, the buffer drawn next lacks the last frame's
changes. They are copied across from the one just shown: only the changed
rectangles, or the whole buffer in one block when they are three quarters
of the screen or more. The CPU does it unless the backend has a `copy`: a
DMA engine that takes a rectangle with a stride (on the STM32H7, the MDMA
or DMA2D) can do it while other VMs run. An app that draws everything
again passes `GFX_PRESENT_REDRAW`, and there is no copy at all.

**Comparing.** Where sending is the slow part, the two buffers are compared
first, in tiles of 16x8 within what was drawn on, and only the tiles that
differ are sent. An app that clears and draws everything again, the simple
way to write one, still sends little. It costs about as much as a copy, so
it isn't done for a scanned-out panel, which gains nothing by it.

What that's worth, from the demo of `examples/09_display` with the window
taking as long as a 10 MHz bus would, 320x240 in colour at 16 bits a pixel:

| | Sent a frame | Frames a second |
|---|---|---|
| One buffer (all of it is drawn on) | 100% | 8 |
| Two buffers, compared | 24% | 27 |

These are the simulator's times for the bus alone, not a board's.

**Which is best on a microcontroller:** two buffers if they fit, on either
kind of panel. With an SPI panel and room for only one, the app should draw
only what moves: that's then all that is sent.

**Waiting.** Nothing blocks in the kernel. While a buffer is in use the
calls return `-EAGAIN`, and the guest's library sleeps a tick and tries
again. Waking the VM from the panel's interrupt would save up to a tick a
frame; the scheduler has no call for that yet.

**With one buffer**, nothing may draw into it while a DMA transfer reads
it. Panels with a tearing-effect pin can start the transfer from it; the
HAL does that on its own.

## The display HAL

A backend is three functions (`gfx/display.h`):

| | |
|---|---|
| `present` | start showing the changed rectangles of a buffer; `display_sent()` follows, from an interrupt or another thread if need be |
| `palette` | 256 colours, before the `present` they first apply to |
| `copy` | optional: copy rectangles from one buffer to the other; `display_copied()` follows |

`DisplayInfo` says what the panel is: its size and format, how changed
rectangles must be aligned, whether it is scanned out from the buffer, and
whether it looks its colours up itself (if not, a new palette sends the
whole picture again).

**The Cortex-M7's data cache.** DMA and the LTDC read memory, not the
cache. The HAL cleans the changed lines before it starts a transfer or a
flip, or the board puts the buffers in uncached memory. Buffers are
aligned to 32 bytes either way. They can't be in DTCM if the engine that
reads them has no path to it.

### Backends

1. **Image dump** (`display_dump`): writes frames to image files, and lets
   a test read the pixels back. The counterpart of the WAV sink; on every
   platform.
2. **The window** (`examples/09_display/display_hxui.c`): drawn by hxui, on
   Linux and Windows, from its release packages. The library itself doesn't
   depend on hxui. It takes only the changed rectangles, as a panel would,
   and can outline them; it can also take as long as a serial bus of a given
   speed. Its keys go to a pretend USB keyboard ([usb-host.md](usb-host.md)). Its mouse,
   and sound through hxmix, aren't used yet.
3. **ST7789** (`gfx/panel_st7789.h`): 240x320 colour, over SPI. The first
   real panel (below).
4. **Sharp Memory LCD**, over SPI (below).
5. **LTDC**, 8-bit with its colour table, two buffers.
6. **SSD1306 OLED:** 128x64. Its bytes run down the screen, eight rows
   each, so this one rearranges the pixels: a check that the HAL isn't
   shaped around one panel.

### The first panel: Waveshare's 2inch LCD Module

An IPS panel of 240x320 with an ST7789V, on 4-wire SPI (mode 0). It has its
own picture memory, so two 8-bit buffers suit it: 150 KB.

- **Turned:** `turns` 1 or 3 make it 320x240; the controller does it. Its
  hardware scrolling follows the long side, so it's no help there.
- **Colour:** it takes 16 bits a pixel. The driver makes ours into that as it
  sends, a piece at a time: one goes out by DMA while the next is made ready
  in the interrupt. That takes a small work buffer, not a third picture.
- **Speed:** a whole picture is 1.23 million bits: 31 ms at 40 MHz, 20 at 60.
  Start slow and raise the clock on the real wiring.
- **Starting:** reset and set-up take about a quarter of a second. It stays
  dark until it has a whole picture, so nothing but the program is ever seen.

The board supplies a `St7789Bus`:

| | |
|---|---|
| `command` | a command byte and up to 16 more, then return |
| `send` | start a DMA transfer of pixels; its interrupt calls `st7789_sent` |
| `reset`, `backlight` | the two pins |
| `wait_ms` | while starting only |

Clean the data cache over the bytes in `send`, or keep the work buffer in
uncached memory.

On the Nucleo-H745ZI-Q (UM2408 Rev 6, table 17):

| Module | Nucleo | |
|---|---|---|
| VCC | 3V3 | CN8 pin 7; not 5V: the logic level follows it |
| GND | GND | CN8 pin 11 |
| DIN | D11, PB5 | CN7 pin 14, SPI1 MOSI |
| CLK | D13, PA5 | CN7 pin 10, SPI1 SCK |
| CS | D10, PD14 | CN7 pin 16 |
| DC | D4, PE14 | CN10 pin 8 |
| RST | D2, PG14 | CN10 pin 12 |
| BL | D9, PD15 | CN7 pin 18, TIM4 can dim it |

Not D7 or D8: those are the board's power supply's (`SMPS_PG`, `SMPS EN`).

### A Sharp Memory LCD

The 2.7-inch Sharp Memory LCD (LS027B7DH01), 400x240, on a breakout board
that makes its 5 V supply.

- Its lines are our 1-bit rows, less the padding. It wants each byte's low
  bit first; the STM32's SPI can send it so.
- It is written in whole lines. A full frame is about 12 KB: near 50 ms at
  2 MHz, so 20 full frames a second at most. One line is about 0.2 ms.
- It needs its VCOM signal toggled about once a second, even when nothing
  changes. That is the HAL's job, from a timer: not a guest's.
- It keeps its picture with almost no power.

Check these against the datasheet when the driver is written.

## Syscalls

Numbers start at 1280. (1180 to 1279 are retired and must keep failing.)

| Call | Arguments | Returns |
|---|---|---|
| `SYS_GFX_OPEN` | info out | 0, `-EBUSY` if another VM has the screen, `-ENODEV` if there is none |
| `SYS_GFX_CLOSE` | | 0; the last picture stays up |
| `SYS_GFX_DRAW` | list, bytes | bytes done, or an error |
| `SYS_GFX_PRESENT` | flags | 0 |
| `SYS_GFX_PALETTE` | colours, first, count | 0 |

`-EAGAIN` from open, draw or present: the panel still has the buffer.

One VM owns the screen at a time. It is released when that VM exits or is
killed. The guest asks for the size and lays itself out; it doesn't ask
for a mode.

On two cores, the inter-core channel (`docs/intercore-channel.md`) can
later move the HAL, or the drawing too, to the M4. The command list is
already a message; its source pointers are what would need work.

## Testing

- **The core:** golden pixels for each operation, and random drawing
  against a slow reference that sets one pixel at a time. Every
  combination of alignment and clipping in 1-bit is where the bugs will
  be. Under the sanitizers, as the other suites are.
- **Changed rectangles:** after random drawing and presents, a shown copy
  kept from the rectangles alone must equal the real buffer.
- **Flips:** the same sequence with one buffer and with two must show the
  same frames.
- **Syscalls:** bad pointers, sources that run off the end of memory, cut
  short and malformed lists, a VM killed while it owns the screen.

## Order of work

1. ~~The core, the image dump and their tests.~~
2. ~~The syscalls, `gfx.h` for guests, and a demo.~~
3. ~~The window.~~
4. ~~Keys from the window, as events: the first thing a GUI needs.~~
5. A panel on the Nucleo-H745ZI-Q, when there is one; set the work cap
   there. The Sharp one or any SPI panel: the simulator's `--bus` says what
   to expect of it.
6. LTDC and flips, when there's a panel for it. The flip logic is tested
   already, with a pretend panel.

## The GUI

For using a device from its own LCD, with a keyboard or a few buttons. A
real graphical interface, not a TUI drawn in pixels: text is proportional,
and there are icons, frames and sliders. It is a **guest library** over
`gfx.h` (`examples/common/guest/gui.h`); the kernel has no part in it.
`examples/09_display/panel.c` uses all of it.

A window is a list of items, and an item shows a variable of the app's:

```c
GUI_WINDOW(sound, "Sound",
    GUI_SLIDER("Volume", &volume, 0, 100),
    GUI_CHECK("Mute", &mute),
    GUI_BUTTON("OK", ok));
```

- **Changing the variable is all it takes.** Each step hashes what every
  item shows and compares it with the last time; an item that differs is
  painted again. An app never says "redraw", and an idle screen sends nothing.
- **No coordinates.** Items go down the window, or `.beside` one another.
  Pictures and lists take the height that's left. A window too tall for the
  screen scrolls, a whole row at a time.
- **No allocation.** The items are `const`, 68 bytes each; what the library
  remembers about one is 16 more. About 12 KB of code for all of it (-Os;
  14.5 KB at -O2).
- **Letters to suit the screen.** 8 pixels high is right for 128x64, but is
  1.2 mm on a 2.7-inch 400x240 panel and 1 mm on a 2-inch 320x240 one. So
  everything but the thin lines, icons included, is `gui_scale` times as
  big. That is what the screen's description says (`DisplayInfo.scale`), or
  else 2 from 320x200 up, either way round, and 1 below. `gui_resize`
  changes it while the app runs. A size too big for a screen cuts long rows.
- **Items:** text, value, bar, icon, line and canvas (the app draws it);
  button, checkbox, number, slider, choice, list and text field take the keys.
- **A text field** edits a `char` array of the app's, as it is typed:
  `GUI_FIELD("Name", name, sizeof name)`. `.accept = "0123456789."` limits
  what it takes. A text longer than the field scrolls with the cursor. The
  cursor doesn't blink, so waiting for a key still sends nothing. It holds
  printable ASCII, which is what the font has.

**The look** is built from what the core draws well: one-pixel lines, solid
fills and 1-bit icons, in the manner of the early black-and-white desktops.
It is designed in 1-bit; on a 256-colour screen `gui_colors` gives the same
shapes their colours. The item with the keys is inverted. One that can't be
used loses a pixel in four: at one in two the letters can't be read.

**Not in it yet:** text of several lines, selecting and copying, tabs, a
settings screen made from a table, a mouse or touch.

**Redrawing.** A window is a rectangle with a list of widgets, and the
windows are a short stack, back to front. Anything that changes the
picture only marks a rectangle dirty:

| What happens | What is marked |
|---|---|
| a value or the focus changes | that widget's rectangle |
| a dialog opens or closes | the dialog's rectangle |
| an arrow or a sprite moves | where it was and where it is now |
| an animated canvas has a new frame | the canvas |

Once a frame, for each dirty rectangle: set it as the clip, then draw every
window and widget that touches it, back to front. Two rules keep that
cheap: skip what doesn't touch the rectangle, and start from the topmost
window that covers all of it, since nothing below can show.

- An OK/Cancel box is then an ordinary window on top. Closing it marks its
  rectangle, and the screen under it comes back by itself.
- A canvas partly under a dialog stays right with no special case: the
  dialog is drawn over it again in the same pass.
- Drawing over the same pixels twice is never seen, because the panel gets
  the picture only at `present`. That holds with one buffer or two; the
  core's copy after a flip means the GUI needn't know which.
- The cost is a widget drawn again when only part of it was uncovered. It
  is mostly solid fills and stamps, the core's fastest operations.

Windows open, close and come to the front. Dragging one works by the same
rule as a moving arrow, but nothing is tuned for it. The windows are one
app's: several apps sharing the screen is a separate matter, and still
out.

- **Keyboard first.** The top window has the keys until it closes. Tab and
  the arrows move and change, Enter or space presses, Escape goes back. An
  item that is out of view is shown by Enter, not pressed. In a text field
  letters, left/right, Home, End, Backspace and Delete edit; Enter runs the
  field's action, or without one goes to the next item.

What it asked of the drawing library:

1. **A clip rectangle** in the command list: a scrolling list must not
   draw outside its box.
2. **Text can be measured:** a font's height and a string's width, in the
   guest, without a syscall.
3. **Input is separate from the display.** One event queue and one format,
   whatever the source: a USB keyboard, buttons, the desktop window. It's in:
   `input/input_events.h`. A keyboard also has key-up, and held modifiers. A
   terminal, once it's a source too, can't report a key-up, so nothing may
   depend on getting one.
4. **Colours by role** (text, background, focus) in the UI library, so one
   interface works in both formats: in 1-bit, focus is shown inverted.
5. **Pattern fills and a proportional font**, in the core. A pattern is
   the only grey a 1-bit screen has.

## The keyboard

A device acts as a USB host for a full-sized keyboard: [usb-host.md](usb-host.md).
Its key events are what the GUI reads. With text on the screen it runs the
shell: [terminal.md](terminal.md).

## Open questions

- The work cap per call: from measurements.
- Whether stamps should also live on the host behind handles, as TUI tiles
  do. Guest pointers are simpler and are enough for now; handles would
  matter if drawing moves to the M4.
