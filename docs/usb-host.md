# A USB host, for a keyboard

A device with a small screen and a USB socket, and a full-sized keyboard
plugged into it. This is the way from the socket to a program.

Status: **in, and developed on the desktop**, against a pretend port and
keyboard. No real USB controller has a driver yet, so no real keyboard has
been tried.

```
  guest               input.h: input_open, input_poll, input_wait
     |
  SYS_INPUT_*         one VM at a time gets the events
     |
  input/input.h       layout, locks, repeat, a queue of events
     |  key 0x04 went down
  usb/usb_keyboard.h  HID's boot protocol: reports into keys; the lights
     |
  usb/usb_host.h      notices a device, resets it, reads what it is, sets it up
     |  UsbController: four functions
  a controller        usb_sim.h, the pretend one | a board's
```

Each layer is plain C with no allocation and no OS calls, and stands alone:
buttons on a board can call `input_key` with no USB at all.

## On the desktop

A PC's keyboard belongs to its operating system, so the window
(`examples/09_display`) gives its keys to a pretend USB keyboard, plugged
into a pretend port. From there they take the same way as on a device. F12
plugs it in and out.

```
cd examples/09_display
./dist/host/debug/display dist/keys/debug/keys.elf
```

`keys.elf` is a notepad: type on it.

The pretend keyboard is strict where real ones are. It answers only after a
reset, at its own address, with the right data toggles, and speaks its own
report format until it's told to use the boot protocol. For tests it can also
lose answers, stall, send rubbish, or vanish at any moment.

## Events

| | |
|---|---|
| `kind` | down, repeat, up, keyboard in, keyboard out, lost |
| `key` | which key, by its place: a USB HID usage |
| `text` | what it types, in Unicode, or 0 |
| `mods` | Shift, Ctrl, Alt, AltGr, GUI, and the locks |

Type with `text`, do the rest with `key`. The layouts are US and UK, a table
each. When a program is too slow and events are dropped, it's told
(`INPUT_LOST`). When a keyboard is pulled out, its held keys come up first.

The shell and the TUI programs read a terminal instead of these: the keyboard
types on that too ([terminal.md](terminal.md)).

## What a board supplies

A `UsbController`:

| | |
|---|---|
| `port` | is something connected, how fast, and a count of changes |
| `reset` | drive the bus reset, or stop |
| `start` | begin one stage: a SETUP, or data one way. Its interrupt sets `status` |
| `cancel` | give it up |

One stage is on the bus at a time, which is plenty for a keyboard and keeps a
driver small. The board also supplies the keyboard's 5 V, and calls
`usb_host_poll` and `input_poll` about every millisecond.

## Not yet

- **Hubs.** Some full-sized keyboards have one inside, for the USB sockets on
  the keyboard itself: those aren't found until this is done. It's the next
  thing to add, along with more than one device.
- **Media keys**, and keyboards with no boot protocol (rare): these need HID's
  report descriptors read.
- **More than six keys at once**, the boot protocol's limit, besides the
  modifiers.
- **Mice.** The same boot protocol; a small driver beside the keyboard's.
- **Dead keys** and other layouts. The window goes by a US keyboard's places,
  so on another layout some keys land elsewhere there; a real keyboard has no
  such trouble.
