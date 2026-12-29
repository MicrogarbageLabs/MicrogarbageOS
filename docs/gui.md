# A graphical interface for a guest

A program can have windows, buttons, sliders, lists and text fields on the
pixel display, for using a device from its own LCD. They are
[hxuui](https://github.com/MicrogarbageLabs/hxuui)'s, a small GUI library of
its own, made for 1-bit screens first. It began here, and any project can use
it.

| Front panel, 240x128 | Dialog with a text field, 128x64 |
|---|---|
| ![The demo's front panel](gui/panel-240x128.png) | ![A dialog over a list](gui/panel-save-as.png) |

- **What there is and how to use it:** hxuui's `hxuui.h` and
  [README](https://github.com/MicrogarbageLabs/hxuui#readme).
- **How it works inside:** its
  [how-it-works.md](https://github.com/MicrogarbageLabs/hxuui/blob/main/docs/how-it-works.md).
- **An example that uses all of it:** `examples/09_display/panel.c`.

This page is what this repo adds: hxuui on a guest's display.

## A program

```c
#include "hxuu_guest.h"

static int  volume = 40, mute;
static void ok(void) { hxuu_hide(NULL); }

HXUU_WINDOW(sound, "Sound",
    HXUU_SLIDER("Volume", &volume, 0, 100),
    HXUU_CHECK("Mute", &mute),
    HXUU_BUTTON("OK", ok));

int main(void) {
    if (hxuu_guest_open() < 0) return 1;
    hxuu_show(&sound);
    while (hxuu_guest_step()) { }      /* the program's own work goes here */
    hxuu_guest_close();
    return 0;
}
```

`hxuu_guest_step` passes on the keys, draws what changed, sleeps
until the next step is due and returns 1. There are 60 steps a second, fewer
if the program or the screen takes longer, so a program that moves something
should go by the clock (`SYS_TICKS_NOW`), as `panel.c` does. It returns 0
once no window is open.

**To build it**, fetch hxuui's release once:

```sh
examples/common/get-hxuui.sh           # into examples/common/deps/hxuui
```

Then compile these with the program, with hxuui's `include` on the include
path (`panel` in `examples/09_display/display.hxproj` does):

- `hxuu_guest.c`, `gfx.c`, `input.c` and `vm_runtime.c` from `examples/common/guest`
- hxuui's `src/gui.c`, and none of its other files

The guest SDK (`package-guest-sdk.sh`, and `guest-sdk/` in the dev kit) has
hxuui in it already, so a program there only needs the `#include`.

## How it fits

![Layers](gui/gui-Layers.svg)

On a bare device hxuui draws into a picture in memory. A guest has no picture:
the host keeps it, and draws natively, which is much faster than the VM
drawing it pixel by pixel. So `hxuu_guest.c` takes the place of hxuui's
`draw.c`, `font.c` and `shapes.c`. It has the same functions, and each writes
one of `gfx.h`'s commands.

- **The font** is the host's. It has the same letters as hxuui's, and the
  guest has only their widths.
- **A canvas** can use hxuui's drawing functions or `gfx.h`'s. All but
  `hxuu_get`: there is no picture to read. `hxuu_invert` always inverts every
  bit.
- **Letter size** comes from the screen's description (`DisplayInfo.scale`),
  or else hxuui guesses from the pixels.
- **What is sent to the panel** is worked out by the display layer
  ([display.md](display.md)), not from hxuui's list.

![A key](gui/gui-Key-to-pixels.svg)

## Testing

`src/vm/tests/test_hxuu_guest.c` runs both ways of drawing side by side,
natively: 40,000 random operations through `hxuu_guest.c` and the drawing core
must leave the same pixels as hxuui's own code. It also checks the keys. It is
skipped if hxuui hasn't been fetched; `ci/build.sh` fetches it.

A new hxuui release: change the version in `get-hxuui.sh`, run it, and run
this test. If hxuui's font changes, the host's (`src/gfx/gfx_font.c`,
`include/gfx/gfx_widths.h`) has to follow, and the test says so.

## The diagrams

They come from [gui/gui.hxuml](gui/gui.hxuml), a sheet each. Edit it in
[hxuml](https://github.com/MicrogarbageLabs/hxuml) and export them again
(it needs a version with sheets):

```sh
hxuml --export docs/gui/gui.svg docs/gui/gui.hxuml
```
