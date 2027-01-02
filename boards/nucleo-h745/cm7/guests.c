/* ============================================================
 *  guests.c — the guest ELFs built into the firmware, for vmhost.c:
 *  examples/05_shell's shell, and the programs it finds in
 *  /host. They all run in place (XIP), so they're 4-aligned.
 *
 *  Build them first, in release: (cd ../../examples/05_shell &&
 *  hxide build release -t shell) and (cd host_files_src && hxide build
 *  release --all-targets), and 09_display's menu, panel, demo, keys, lcd and menu-lcd. The compiler doesn't track .incbin files, so
 *  touch this file after rebuilding them.
 *  Public domain (CC0). No warranty.
 * ============================================================ */
#include "guests.h"

#define GUEST(sym, path)                                   \
    __asm__(".section .rodata.guests, \"a\"\n"             \
            ".balign 4\n"                                  \
            ".global " #sym "\n" #sym ":\n"                \
            ".incbin \"" path "\"\n"                       \
            ".global " #sym "_end\n" #sym "_end:\n"        \
            ".previous\n");                                \
    extern const uint8_t sym[], sym##_end[]

#define SHELL "../../examples/05_shell/dist/shell/release/"
#define APPS  "../../examples/05_shell/host_files_src/dist/"
#define DISPLAY "../../examples/09_display/dist/"

GUEST(guest_shell,    SHELL "shell.elf");
GUEST(guest_car,      APPS "car/release/car.elf");
GUEST(guest_count,    APPS "count/release/count.elf");
GUEST(guest_fire,     APPS "fire/release/fire.elf");
GUEST(guest_fsdemo,   APPS "fsdemo/release/fsdemo.elf");
GUEST(guest_hello,    APPS "hello/release/hello.elf");
GUEST(guest_libcdemo, APPS "libcdemo/release/libcdemo.elf");
GUEST(guest_memdemo,  APPS "memdemo/release/memdemo.elf");
GUEST(guest_snake,    APPS "snake/release/snake.elf");
GUEST(guest_tiledemo, APPS "tiledemo/release/tiledemo.elf");
GUEST(guest_tuidemo,  APPS "tuidemo/release/tuidemo.elf");
GUEST(guest_coremark, APPS "coremark/release/coremark.elf");     /* the benchmarks (bench/): hard-float */
GUEST(guest_fputest,  APPS "fputest/release/fputest.elf");
GUEST(guest_linpack,  APPS "linpack/release/linpack.elf");
GUEST(guest_linpacks, APPS "linpacks/release/linpacks.elf");
GUEST(guest_whetstone, APPS "whetstone/release/whetstone.elf");

GUEST(guest_menu_elf,  DISPLAY "menu/release/menu.elf");
GUEST(guest_panel_elf, DISPLAY "panel/release/panel.elf");
GUEST(guest_demo_elf,  DISPLAY "demo/release/demo.elf");
GUEST(guest_keys_elf,  DISPLAY "keys/release/keys.elf");
GUEST(guest_lcd_elf,   DISPLAY "lcd/release/lcd.elf");
GUEST(guest_menu_lcd_elf, DISPLAY "menu-lcd/release/menu-lcd.elf");

#define ENTRY(name, sym) { name, sym, sym##_end }

const Guest guest_os_shell = ENTRY("shell", guest_shell);
const Guest guest_menu     = ENTRY("menu.elf", guest_menu_elf);
const Guest guest_panel    = ENTRY("panel.elf", guest_panel_elf);

/* They draw: for a screen (lcdlink.h). */
const Guest guest_drawers[] = {
    ENTRY("menu.elf",  guest_menu_elf),
    ENTRY("panel.elf", guest_panel_elf),
    ENTRY("demo.elf",  guest_demo_elf),
    ENTRY("keys.elf",  guest_keys_elf),
    ENTRY("lcd.elf",   guest_lcd_elf),     /* on a character LCD, that one */
    ENTRY("menu-lcd.elf", guest_menu_lcd_elf),     /* and there this is "menu" */
};
const unsigned guest_drawer_count = sizeof guest_drawers / sizeof guest_drawers[0];

/* audiotest and musicplayer aren't here: the board has no sound yet. */
const Guest guest_apps[] = {
    ENTRY("car.elf",      guest_car),
    ENTRY("count.elf",    guest_count),
    ENTRY("fire.elf",     guest_fire),
    ENTRY("fsdemo.elf",   guest_fsdemo),
    ENTRY("hello.elf",    guest_hello),
    ENTRY("libcdemo.elf", guest_libcdemo),
    ENTRY("memdemo.elf",  guest_memdemo),
    ENTRY("snake.elf",    guest_snake),
    ENTRY("tiledemo.elf", guest_tiledemo),
    ENTRY("tuidemo.elf",  guest_tuidemo),
    ENTRY("coremark.elf", guest_coremark),
    ENTRY("fputest.elf",  guest_fputest),
    ENTRY("linpack.elf",  guest_linpack),
    ENTRY("linpacks.elf", guest_linpacks),
    ENTRY("whetstone.elf", guest_whetstone),
};
const unsigned guest_app_count = sizeof guest_apps / sizeof guest_apps[0];
