# Character LCDs

For displays that show lines of characters and not pixels: 16x2, 20x4 and the
like, mostly with an HD44780. They differ in size and in what else they can do,
so the board says what it has, and programs can ask.

**All of them show text, and that's all a program can count on.** The rest is
optional, and using it where it's missing does no harm.

## What a display says of itself

`TextLcdInfo` ([gfx/text_lcd_info.h](../include/gfx/text_lcd_info.h)):

| | |
|---|---|
| `cols`, `rows` | up to 80 columns, and 320 characters in all |
| `cell_w`, `cell_h` | a character in dots, 5x8 mostly; 0 if it isn't made of dots |
| `glyphs` | how many characters programs can draw themselves, and redraw while they're shown; 0 if its characters are fixed |
| `flags` | a line cursor, a blinking block cursor, a light that can be turned off |

## From a program

**`printf` is enough.** With no other screen, the character LCD is the console:
what's printed appears on it and scrolls.

To put text in its place, use [text_lcd.h](../examples/common/guest/text_lcd.h):

```c
if (lcd_open() < 0) return 1;            /* none, or another program has it */
lcd_print(0, 0, "Temperature");
lcd_printf(0, 1, "%3d C", t);

static const uint8_t bell[] = { 4, 14, 14, 14, 31, 0, 4, 0 };
lcd_put(lcd_info.cols - 1, 0, lcd_glyph(0, bell, '!'));   /* the bell, or else '!' */
```

`lcd_find` fills in `lcd_info` without taking the display. `lcd_glyph` takes what
to show instead, for a display that can't draw it.

- **Characters:** ASCII 32 to 126, and `TEXT_LCD_GLYPH(n)` for your own. Any
  other is shown as `?`: what a display has above ASCII depends on its maker.
- **Writing the same again is cheap.** Only what changed goes to the display.
- **Nothing waits for the display,** so a loop should sleep on its own.

[lcd.c](../examples/09_display/lcd.c) is an example that fits itself to any size.

## A program's own version for these

A program that draws pixels can't run on a character LCD, so it can have a second
version for them. That one is called `NAME-lcd.elf`, and goes beside `NAME.elf`.
**On a character LCD, a host that's asked for `NAME` runs `NAME-lcd.elf` if it's
there**, and `NAME.elf` if not. On any other screen it's `NAME.elf`.

`menu` is one: [menu-lcd.c](../examples/09_display/menu-lcd.c) is a settings menu
for these displays, worked with the arrows and Enter, and it's what a character
LCD starts with. To have your own program there instead, call it `menu-lcd.elf`.

The name comes from `text_lcd_program` (`gfx/text_lcd.h`), which a host calls
before it loads a program: on the Nucleo in `vmhost_start`, on the PC in
`examples/09_display`'s host. The shell doesn't: it runs the file it's told to.

## Bringing your own

A backend is an info and one function (`TextLcdBackend`,
[gfx/text_lcd.h](../include/gfx/text_lcd.h)):

| | |
|---|---|
| `text` | show these characters from a column and row on; returns how many it took |
| `glyph` | only if `glyphs` isn't 0: draw one of the program's own characters |
| `control` | only if there are flags: the cursor and the light |
| `show` | optional: all that changed has been handed over |

None of them waits. One that's busy takes nothing and is asked again at the next
`text_lcd_poll`, which the host calls every few ms. So a driver can send a
character or two at a time, as an HD44780's 40 microseconds each allow.

```c
static const TextLcdInfo k_info = { .cols = 16, .rows = 2, .cell_w = 5, .cell_h = 8 };
static const TextLcdBackend k_lcd = { .text = put };

text_lcd_init(&lcd, &k_info, &k_lcd, ctx);
vm_host_install_text_lcd(&sys, &lcd);                  /* the calls below */
vm_host_term_init_text(&console, &term, &lcd, &input); /* and the console on it */
```

Two backends are here: `text_lcd_view` draws one on a display with pixels, and
`text_lcd_link` sends it over a serial port. A driver for a real HD44780 isn't
written yet. Two things it has to do:
- turn `TEXT_LCD_GLYPH(n)` into its code `n`;
- find something for `\` and `~`, which many HD44780s have other signs for.

## Without the hardware

- **On the PC:** `examples/09_display`'s host, `--lcd=16x2`.
- **From a board:** [mgLCD](https://github.com/MicrogarbageLabs/mgLCD), which has
  them in its list. A board that has one says so when mgLCD connects: on the
  Nucleo that's `k_text_lcd` in `cm7/lcdlink.c`, with no columns today. The
  packets are described in `gfx/display_link.h`.

## Syscalls

| Call | Arguments | Returns |
|---|---|---|
| `SYS_LCD_INFO` 1285 | info out | 0; anyone may ask |
| `SYS_LCD_OPEN` 1286 | | 0: blank, lit, no cursor |
| `SYS_LCD_CLOSE` 1287 | | 0; the last text stays up |
| `SYS_LCD_WRITE` 1288 | column, row, text, length | how many are on the display |
| `SYS_LCD_GLYPH` 1289 | n, rows | 0, or `-EINVAL` if it has no nth |
| `SYS_LCD_CURSOR` 1290 | column, row, kind | 0 |
| `SYS_LCD_LIGHT` 1291 | on | 0 |

`-ENODEV`: there's no character LCD. `-EBUSY`: another program has it, or this
one hasn't opened it.
