# The GUI library: how it works

`gui.h` gives a guest program windows, buttons, sliders, lists and text
fields on a pixel display. It is made for 1-bit screens first. This explains
how it works inside, for someone who wants to use it well, debug it or add to
it. [display.md](display.md) covers the display underneath and why the GUI is
designed this way.

It describes commit a9ce5e8. Pixel sizes below are for the normal letters, 8
pixels high; on a fine screen they are multiplied ([Letter size](#letter-size)).

| Front panel, 240x128 | Dialog with a text field, 128x64 |
|---|---|
| ![The demo's front panel](gui/panel-240x128.png) | ![A dialog over a list](gui/panel-save-as.png) |

## The idea

A window is a constant list of items. Each item points at a variable of the
program's, and shows it:

```c
static int volume = 40, mute;
static void ok(void) { gui_hide(NULL); }

GUI_WINDOW(sound, "Sound",
    GUI_SLIDER("Volume", &volume, 0, 100),
    GUI_CHECK("Mute", &mute),
    GUI_BUTTON("OK", ok));

int main(void) {
    if (gui_open() < 0) return 1;
    gui_show(&sound);
    while (gui_step()) { }             /* the program's own work goes here */
    gui_close();
    return 0;
}
```

The variable is the only copy of the value. The program changes it whenever
it likes, the keyboard changes it through the item, and the library notices
either way. So there is no "set value" call, no "redraw" call, and no way for
the screen and the program to disagree for longer than one step.

Three things follow from that, and they are most of the library:

1. **What changed** is found by comparing, not by being told ([A step](#a-step)).
2. **Where things go** is worked out from the list, not given ([Layout](#layout)).
3. **What to draw again** is a few rectangles, painted from the windows
   themselves ([Painting](#painting)).

## Where it sits

![Layers](gui/gui-Layers.svg)

The library is ordinary guest code, compiled into the program that uses it.
The host knows nothing of windows or buttons. It sees two services:

- **Drawing.** `gfx.c` writes commands ("fill this", "this text here") into a
  512-byte list and sends it with one ECALL when it's full or at
  `gfx_present`. The host draws natively. Text is measured in the guest, from
  a table of widths, so layout makes no system calls.
- **Keys.** `input.c` reads key events, eight at a time.

One program owns the screen at a time, and all the windows are that
program's.

## The data

![Structures](gui/gui-Structures.svg)

`GUI_WINDOW` and `GUI_DIALOG` declare three things: the items, a state for
each, and the window. Nothing is allocated.

| Structure | Size | Where | Holds |
|---|---|---|---|
| `GuiItem` | 68 bytes an item | constant | what the program declared |
| `GuiState` | 16 bytes an item | RAM | its place, and a hash of what was last drawn |
| `GuiWindow` | 52 bytes a window | RAM | its place, scrolling, focus and text cursor |

The code is about 12 KB built for size (`-Os`) and 14.5 KB at `-O2`. The
library's own variables are under 100 bytes, not counting the 512-byte list
in `gfx.c` and the event buffer in `input.c`.

`GuiItem` is one structure for every kind of item. The macros fill in the
fields a kind needs, and any other field can follow by name:
`GUI_BUTTON("OK", ok, .beside = 1)`.

The open windows are a stack of up to six pointers. The last one is on top
and has the keys. `gui_show` on a window that is already open brings it to
the front.

## A step

![A step](gui/gui-Step.svg)

`gui_step` handles the keys that are waiting, draws what changed, sleeps for
10 ticks, and returns 1. It returns 0 once no window is open.

**Finding what changed.** `look` goes through every item of every open window
and makes a 32-bit hash (FNV-1a) of what it shows: its text, the value, the
name the value stands for, the unit, the lines of a list that are in view,
the typed text and cursor of a field, whether it has the keys and whether it
is greyed out. If the hash differs from the one in `GuiState.seen`, the
item's rectangle is marked.

- An idle screen costs the hashing and nothing else: no drawing, no present,
  nothing on the panel's bus.
- A string the program edits in place is noticed, since the characters are
  hashed and not the pointer.
- Two different contents could have the same hash, and then the change isn't
  drawn until the next one. The chance is about 1 in 4 billion a change.

**Between keys.** `look` also runs after each key. It moves the focus off an
item that has just been greyed out, and settles the window a key has just
opened, so the next key in the same step goes to the right place.

**What isn't noticed.** The hash covers the fields above and no others:

- A canvas is drawn again only when its `*value` changes. Give it a counter
  to raise when its picture is out of date.
- The pixels of an icon, and `gui_colors`, aren't hashed. Call `gui_redraw`
  after changing them. (`gui_resize` does that itself.)

### From a key to the panel

![A key](gui/gui-Key-to-pixels.svg)

The action runs inside `gui_step`, in the middle of handling the key. It may
open and close windows. It shouldn't take long, because nothing is drawn
until it returns.

## Layout

`gui_show` lays a window out, and `gui_resize` lays the open ones out again.
The items go down the window in **rows**;
an item with `.beside = 1` joins the row of the one before it.

1. **Natural sizes.** Each item has a width that fits its text and control,
   and a height. A line of text is 10 pixels, a button 12, a text field 13.
   `.width` and `.height` override them. All of these are times `gui_scale`.
2. **Width.** What's left in a row goes to the items that can use it: lists,
   canvases, sliders, bars and fields. If there are none, it is shared by
   all. If the row is too wide, all give some up. An item with a `.width`
   keeps it either way.
3. **Height.** What's left in the window goes to rows with a list or a
   canvas, unless the item has a `.height`.
4. **Labels line up.** Items alone on their rows share a label column, as
   wide as the longest label.

A window fills the screen. A dialog is only as big as its contents, and
centred. Either can be put elsewhere through `GuiWindow.place`, which is in
real pixels and isn't multiplied.

**Scrolling.** A window taller than its space gets a scroll bar and moves as
the focus does. It stops at the top of a row, so the top line is never cut
through; only a row taller than half the space may be. The bottom one can be,
which shows there is more:

![128x64](gui/panel-128x64.png)

This is the same program as the 240x128 picture above, with nothing changed.

Because layout happens only then, a label that grows later doesn't get more
room until the window is shown again. Numbers with a `min` and `max`
get room for the widest from the start. A `GUI_VALUE` gets room for the value
it has when shown, so give it a `.width` if it shares a tight row.

## Letter size

Letters 8 pixels high suit 128x64, but are about 1 mm on a 2-inch 320x240
panel. So sizes are multiplied by `gui_scale`, a whole number from 1 to 4.
This is the same program again, at 2:

![400x240](gui/panel-400x240.png)

**Which size.** `gui_open` takes the first of these:

1. What the screen's own description says: `DisplayInfo.scale` on the host,
   which the guest sees as `gfx_screen.scale`. Whoever sets up the board
   knows how big the panel is. More than 4 counts as 4.
2. If that is 0, not known: 2 for a screen of at least 320x200, either way
   round, and 1 for a smaller one. It is a guess, since pixels alone don't
   say how big a panel is.

**Changing it.** `gui_resize(n)`, after `gui_open`, sets another size at any
time. It lays out the open windows, scrolls each to show the item with the
keys, and marks the whole screen. A size too big for the screen isn't
refused: tall windows scroll, but rows too wide are cut off.

**What grows.** Text, controls, margins, and `.width` and `.height`. An
item's own `.scale` multiplies on top. Outlines and rules stay one pixel
wide. Icons are drawn by the library, a rectangle for each run of ink,
because a stamp is only ever as big as its image. A canvas gets a bigger box
and draws as it likes: read `gui_scale` to match, as the demo does for the
thickness of its trace.

**The letters** are the same 8-pixel font. The host's `gfx_text` smooths any
even scale as it draws: it splits each pixel into quarters, fills the steps
of a slope and cuts its corners, and leaves square corners and crossings
square. At an odd scale the pixels are plain squares, so 3 looks blockier
than 2 or 4.

To try sizes on the PC, give `09_display` `--letters=N`, which is what the
pretend screen's description then says.

## Painting

Marked rectangles go in a list of up to six. Ones that overlap become one
rectangle around both; when the list is full, two are joined. That may draw
more than needed, never less.

For each rectangle, `paint`:

1. finds the topmost window that covers all of it, since nothing beneath can
   show;
2. from that window up, sets the clip to the rectangle, clears it to paper,
   and draws the frame, the title and the items that touch it.

No picture is saved from under a dialog. Closing one marks its rectangle, and
the windows beneath draw that part again. A canvas half under a dialog stays
right the same way: the dialog is drawn over it in the same pass.

Nobody sees the clearing, because the panel gets the picture only at
`gfx_present`. The display layer then sends only the rectangles that changed,
and with two buffers compares them, so what was painted the same isn't sent.

**The look.** The item with the keys is inverted: `gui_colors.focus` behind,
`focus_ink` on top. On a 1-bit screen those are ink and paper; on an 8-bit one
they're palette colours. Drawing code uses the roles only, so there is one
version of it. A greyed out item loses one pixel in four, because at one in
two the letters can't be read.

## Keys

The window on top has all the keys. `on_key` sends each one by the item that
has the focus.

| Key | Usually | In a text field |
|---|---|---|
| Tab, Shift+Tab | next, previous item | the same |
| Up, down | nearest item in the next row; along a list first | leaves the field |
| Left, right | change a number, slider or choice; else move along the row | move the cursor |
| Page Up, Page Down | change by ten steps (a choice by one); a page in a list; else scroll | scroll |
| Enter | press | run its action, or go to the next item |
| Space | press | a space |
| Home, End, Backspace, Delete | nothing | edit |
| Escape | close the window, unless `.stay` is set | the same |

- **Out of view.** The window can be scrolled away from the item with the
  keys. Enter then brings it back into view and doesn't press it. Typing in a
  field brings it back and types.
- **Repeats.** A held key goes on moving, changing and typing. Pressing a
  button and closing a window take a fresh press.
- **No keyboard.** If `input_open` fails, the windows still work as a
  display.

**Text fields** edit the program's own buffer. They keep to its size, always
leave a 0 at the end of what they change, and cope with the program changing
the text underneath. The cursor belongs to the window, because only one field
can have it. It starts at the end of the text when a field gets the focus.
The cursor doesn't blink: a blink would be a frame sent, twice a second, on a
screen where nothing is happening.

## Adding a kind of item

All in `gui.h` and `gui.c`:

1. A `GUI_KIND_` value. Those from `GUI_KIND_BUTTON` on take the keys.
2. A macro that fills in a `GuiItem`.
3. Its size: `natural_width` and `natural_height`. If it has a label and
   something right of it, `has_control` and `control_width` instead of the
   first. `wants_width` or `stretches` if it can use spare room.
4. Its picture: a case in `draw_control`, or a branch in `draw_item`. Stay
   inside the box, and take colours from the ones passed in. Write sizes as
   `U(4)`, which is 4 times `gui_scale`, here and in step 3, and draw text at
   `gui_scale`.
5. `hash_item`, if it shows something that isn't hashed yet. **Forgetting this
   is the likely mistake:** the item draws well at first and then doesn't
   follow its variable.
6. `on_key` or `press`, if it takes keys.
7. The item in a window the tests' main test opens (`all` or `form`).

## How it is tested

`src/vm/tests/test_guest_gui.c` compiles `gui.c` natively and draws with the
real drawing core. The main test makes random changes and key presses, 1,200
steps on each of five screen sizes in 1-bit and 8-bit, changing the letter
size now and then. After every step it
paints the whole screen again and requires the same picture, pixel for pixel.
That catches a missing hash, a rectangle too small, a wrong clip and a window
painted in the wrong order. Other tests cover keys, scrolling, number
formatting, text fields, which letter size a screen gets, and that a new size
keeps the focus. The smoothing is the drawing core's, so its tests are in
`src/gfx/tests/test_gfx_draw.c`.

```sh
hxide test san -t linux --filter guest_gui
```

`examples/09_display/panel.c` uses every kind of item. `--size=WxH` and
`--color` try it on other screens, and `--letters=N` at other sizes.

## Limits

- One font, in whole multiples of 8 pixels high, and printable ASCII only.
- `gui_scale` is one for all windows. A single text or value can be bigger
  through its `.scale`.
- Six open windows. `gui_show` does nothing for a seventh.
- Text fields are one line, with no selection or copying. They change the
  buffer as you type, so to offer a Cancel, edit a copy.
- Keys only: no mouse or touch.
- Every item of every open window is hashed each step, so the cost grows with
  the items, seen or not. It hasn't been measured on the board.

## The diagrams

They come from [gui/gui.hxuml](gui/gui.hxuml), a sheet each. Edit it in
[hxuml](https://github.com/MicrogarbageLabs/hxuml) and export them again
(it needs a version with sheets):

```sh
hxuml --export docs/gui/gui.svg docs/gui/gui.hxuml
```
