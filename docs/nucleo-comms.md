# The Nucleo's communications layers

How bytes get between a PC and a guest VM on the Nucleo-H745ZI-Q
(`boards/nucleo-h745`), and the interface at each step.

Status: **in, on the board.** What works on the PC too (the console
interface, stdio, TCP and the pty) is in [transports.md](transports.md); the
hardware and how to use it are in the
[board's README](../boards/nucleo-h745/README.md).

```
 PC       terminal, or the viewer (mgLCD)               terminal
              |  CN13 (USB): usb1 to usb4                   |  CN1 (ST-LINK): uart
 -------------+---------------------------------------------+-------------
 drivers   usb_cdc.c                                     board.c
              |  PortDriver                                 |  PortDriver
              +----------------------+----------------------+
 ports                 ports.c, listen.c       numbers 0 to 4
                                     |
              +----------------------+----------------------+
              | usb1, while it's a screen                   | any port
           lcdlink.c                                   vm_console.c
              |  DisplayLink, VmHostTerm                    |
 =============+======= VmHostTransport, one bound to each VM ==+==========
              |                                             |
 services     +-- stdio, platform (printf), TUI ------------+
                                     |  system calls
 guests                    shell, snake, fire, ...
```

Above the double line is the board's own code. Below it is the OS, the same
on every platform, which knows only that a VM has a console. (The viewer's
programs also draw on its screen and read its keys directly, through
`vm_host_gfx.h` and `vm_host_input.h`.)

## The interfaces

| Interface | What it offers | Who provides it |
|---|---|---|
| `PortDriver` (`cm7/ports.h`) | `open`, `opens`, `getc`, `write`, `room`, `drop`, and whether it's fast. None waits | `usb_cdc.c`, and `board.c` for the UART |
| Ports (`cm7/ports.h`) | the same by port number, and `port_event`, `port_send`, `port_filter` | `ports.c` |
| `VmHostTransport` (`vm/vm_host_transport.h`) | a console: `read_nonblock`, `write`, `flush`, `set_raw`, and if wanted `close`, `size`, `room` | `vm_console.c`; `VmHostTerm` on a screen; stdio, TCP and the pty on a PC |
| VM host (`cm7/vmhost.h`) | `vmhost_start`, `vmhost_stop`, `vmhost_busy`, `vmhost_set_console`, by port | `vmhost.c` |
| `TextLcdBackend` (`gfx/text_lcd.h`) | `text`, and if it has them `glyph`, `control`, `show` | `text_lcd_link` here; the view that draws one in a window |
| `DisplayBackend` (`gfx/display.h`) | `present`, `palette`, and `copy` if wanted | `display_link` here; a window; the ST7789 driver |
| Viewer protocol (`gfx/display_link.h`) | packets: what port is this, a hello, keys, rectangles, pixels, "the frame is whole". Needs only `room` and `write` | the same code at both ends |

### Ports

- **`port_event`** says a terminal came or went, on any port. The main loop
  starts a shell from that, so a port nobody opens costs no memory. The UART
  can't tell, and counts as opened once, at reset.
- **`port_send`** is the one place that waits for room. If the far end takes
  nothing for 50 ms it gives up, and nothing waits on that port again until
  the far end does take something. The board's own printing and what guests
  write both go through it.
- **`port_filter`** lets something look through what comes in first and hand
  on the rest. `listen.c` does, on every port.

### Which port is this?

A board's own USB port and a UART behind a USB adapter look alike to a PC, so a
program that needs a fast one can ask. It sends a query, 15 bytes, and the
board answers with the port's name, its speed, whether it's fast (USB all the
way) and whether it can be the screen (`LinkPort`, `gfx/display_link.h`).

`cm7/listen.c` picks the query out of what's typed, on all five ports, and
answers from the main loop. So it works whatever is running there, and neither
the shell nor the program sees it. A terminal never sends one, and carries on
as before. No answer means it isn't one of these boards, or has older firmware.

## A byte's way

- **Typed:** the port's interrupt puts it in the driver's buffer. The guest
  collects it with `SYS_READ`, which returns 0 when there's nothing.
- **Printed:** `SYS_WRITE` finds the VM's console and calls its `write`, which
  turns a lone `\n` into `\r\n` and queues it with the driver. The interrupt
  sends it.
- **When a port is full:** the service asks the console's `room` first. If
  there isn't enough, the VM sleeps for a tick and makes the call again, and
  the others run. A TUI frame goes in slices. So the UART, at 11 KB a second,
  doesn't hold up USB.

## Who has a port

- **Each VM has a console of its own**, and a program gets that of the shell
  that started it. That keeps the five shells apart, and it's how `stop` knows
  what runs on a port.
- **The main loop is a task above the VMs.** Each millisecond it looks for port
  events, gives the viewer's link its turn, and clears away guests that have
  ended. What's typed on a port with no guest goes to the board's own command
  line (`cm7/shell.c`), which is always on RTT too.
- **The first port has two lives.** `listen.c` finds the viewer's 47-byte
  hello among what's typed, and hands it to `lcdlink.c`. When it comes, what ran there ends, and its
  console is a terminal drawn on the viewer's screen until the port closes.
  There's memory for one screen, so the other ports stay terminals. The hello
  may ask for a size; if it doesn't, the board says what its LCD is (`k_lcd` in
  `lcdlink.c`: 320x240 in colour).

## Not on the serial ports

- **Between VMs:** mailboxes (`vm/vm_mailbox.h`), with a list of who may send.
- **Between the cores:** `vm/service_channel.h`, two lock-free queues, which
  the PC build uses for audio. The board doesn't use it: the M4 has no
  program yet ([intercore-channel.md](intercore-channel.md)).

## Another kind of connection

Ethernet, say:

1. Write its driver, and a `PortDriver` over it: six functions that don't wait.
2. Give each of its ports a number in `ports.h` and a line in `ports.c`.
3. Find the memory. Each port adds two VMs (its shell, and a program) and a
   full-screen program's screen (`cm7/vmhost.c`), and that's the real limit
   here.

The main loop, consoles, shells and services stay as they are.
