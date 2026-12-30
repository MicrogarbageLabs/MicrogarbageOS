# The preemptive scheduler on a Cortex-M

`src/vm/presched_cortexm.c` is `include/vm/presched.h` on the bare processor,
an M4 or M7 with its FPU. The hosted one (`src/vm/presched.c`) makes each task
a thread; here a task is a stack and the registers saved on it. The Nucleo's
firmware runs on it (`boards/nucleo-h745`), and the library's target for it is
`cm7-presched`.

## What does what

| | |
|---|---|
| **SysTick** | The board's handler calls `presched_tick()`: it counts, wakes the sleepers whose time has come, and ends the running task's turn if an equal is ready |
| **PendSV** | The switch, and the lowest exception of all: it saves r4-r11 (and s16-s31 if the task used the FPU) on the task's stack and takes the next one's. So a task is switched at any instruction, and an interrupt handler never is |
| **Interrupts** | May call `presched_wake`. If that task goes before the running one, the handler returns into it |
| **Critical sections** | PRIMASK, for a pass or two over the 16 tasks |
| **Mutexes** | `include/vm/pre_mutex.h`: a waiter sleeps, and the owner has the priority of the highest that waits for it. Recursive |
| **Idle** | A task of its own, below all: WFI |
| **Stacks** | From memory the board gives (`presched_use_stacks`), or a task's own. Painted, so `presched_stack_free` says what was never used, and the lowest word is looked at in each switch (`presched_stack_overflow`) |

The highest priority that's ready runs; equals take turns, a tick each. A task
that a higher one interrupts keeps the rest of its turn.

## The VMs on it

Each VM is a task (`src/vm/vm_sched_ops_pre.c`) that runs guest instructions
until a system call, makes the call itself, and goes on.

**Guest code isn't switched just anywhere.** All the VMs share one cache of
decoded blocks and one buffer of translated code. A task that lost the
processor inside them could find, on its return, that another had thrown out
the code it was in, or the jump target it had just looked up. So it runs with
`presched_hold()`: interrupts are served, and no other task runs. When a switch
is wanted meanwhile, PendSV calls `vm_step_break` with the interrupted code's
r1 and pc. Translated code keeps in r1 the instructions it may still run, and
each block takes its own off it first and leaves if there aren't enough: r1
goes to 0, so the run ends at its next block, holding nothing. What was in r1
is added back to the count afterwards. The interpreter looks at a flag between
blocks.

That takes a microsecond or so. A block that is just being decoded or
translated is finished first: up to 40 us seen, and 180 while
programs start and stop. (Locking the part
of the buffer that a task is in would save only that part: not the link being
rewritten, the looked-up target, or the cache's tables, and with several VMs
most of the buffer could be locked.)

**System calls are switched anywhere,** and what they share has mutexes:

| Lock | What |
|---|---|
| `VM_LOCK_SYSTEM` | the table of VMs, loading and unloading, short calls such as `SYS_RAND` |
| `VM_LOCK_TUI` | the full-screen text sessions |
| `VM_LOCK_SCREEN` | the display, the input, and the terminal drawn there |
| their own | the files, the slabs, each mailbox, audio |

They're taken in that order. `lock_for` says which call takes which. A call
that may block takes none. A host's own code that touches the same things
takes the lock too (`vm_pre_lock`), as the board's main loop does.

**Starting and stopping:** `vm_system_load_vm_stopped`, then what must be set
first (its console), then `vm_system_start_vm`. `vm_pre_stop` ends a VM from
another task: it finishes the call it's in, what it sleeps for is cut short,
and it halts; whoever waits for it, or the host, unloads it.

## A board's part

1. PendSV_Handler in the vector table; a SysTick handler that calls
   `presched_tick()`; the cycle counter on (DWT), for `presched_task_cycles`.
2. The library built with `GARBAGE_SCHED_MODE=1`, and the board's code too.
3. `presched_use_stacks`, after `vm_system_init` (whose `_pre.sched` is the
   scheduler) and before the first VM.
4. Its own tasks, `presched_add_task_stack`, then `presched_run`, which never
   returns. What ran before then was on the interrupts' stack.
5. newlib's `__malloc_lock` and `__malloc_unlock`, with a mutex.
6. No busy waiting: a driver that waits in a task calls `presched_sleep`.

## What has been tested, and how

On the Nucleo-H745ZI-Q, at 400 MHz: programs started, quit and killed at
uneven times on both serial ports, a full-screen one on each beside a native
benchmark, the USB screen, and the benchmarks' hashes, the same as on a PC.
`tasks` there measures how late a switch comes. `src/vm/tests/test_presched_vm.c`
tests sleeping, stopping and starting on the hosted scheduler; the switching
itself has no test off the board. Mailboxes haven't been run on the board, and
nothing has run on an M4.
