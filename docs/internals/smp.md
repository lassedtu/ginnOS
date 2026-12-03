# Several cores

ginnOS is getting support for computers with several cores (SMP). The
work follows the Linux design on x86, in a smaller form, and comes in
steps (M0 to M5). This page describes what is built. Today ginnOS starts
only the boot core.

| Step | What it adds | State |
| --- | --- | --- |
| M0 | data for each core | built |
| M1 | locks that work across cores | built |
| M2 | the other cores start | to do |
| M3 | a run queue on each core, and the scheduler on all cores | to do |
| M4 | page table changes reach every core (TLB shootdown) | to do |
| M5 | load balancing, interrupts on all cores | to do |

## Per-CPU data

Some state belongs to a core, not to a process: the process that the
core runs, the ticks before the scheduler switches, and on x86_64 the
stack pointers of the `syscall` entry. Each core has a `cpu_t` with this
state, in the array `cpus[CPU_MAX]`
([`src/kernel/cpu/cpu.h`](https://github.com/lassedtu/ginnOS/tree/main/src/kernel/cpu/cpu.h)).
`CPU_MAX` is 64.

`cpu_current()` gives the `cpu_t` of the core that runs the code. A
segment base points at it, so the call is one load:

| Architecture | Segment | How it is set |
| --- | --- | --- |
| x86_64 | GS | the MSR `IA32_GS_BASE`; `swapgs` exchanges it with the user's GS base at each change between user and kernel mode |
| i686 | FS | GDT entry 8 (`GDT_KERNEL_PERCPU`, `0x40`), whose base is the `cpu_t` |

The first field of a `cpu_t` points at the `cpu_t` itself, so
`cpu_current()` reads `GS:0` or `FS:0`. Linux uses the same two
registers. User programs keep their thread-local storage in the other
register: FS on x86_64, GS on i686.

`hal_initialize()` calls `cpu_init_boot()` right after the GDT is
loaded, before anything else uses `cpu_current()`.

### x86_64: swapgs

While the kernel runs, the GS base is the `cpu_t`. While a program runs,
it is the program's (0). The entries change it:

- The interrupt entry (`isr_common` in `asm64/isr.asm`) reads the CS of
  the frame. When the CPU came from user mode, it does `swapgs` before
  anything else.
- The `syscall` entry (`asm64/syscall.asm`) always comes from user mode.
  It does `swapgs`, saves the user stack pointer in the `cpu_t`, loads
  the kernel stack from the `cpu_t`, and continues in the interrupt
  entry after its `swapgs`.
- The return (`isr_exit`) turns off interrupts, and does `swapgs` just
  before `iretq` when it returns to user mode. With interrupts off, no
  interrupt can enter the kernel with the program's GS base.
- `arch_jump_to_usermode`, which starts the first program, does `swapgs`
  before its `iretq`.

### i686: FS

The interrupt entry (`asm/isr.asm`) loads FS with `GDT_KERNEL_PERCPU`.
The return loads FS with the program's data segment only when it returns
to user mode; a return to kernel code keeps the per-CPU segment. The
double-fault task loads it too, from its TSS.

## Locks

Masking interrupts stops only the core that does it, so on several cores
it is not a lock. Each piece of shared state has a spinlock
([`src/kernel/sync/spinlock.h`](https://github.com/lassedtu/ginnOS/tree/main/src/kernel/sync/spinlock.h)).

### Ticket spinlocks

`spinlock_t` is a ticket lock, as Linux had before its queued spinlocks.
A core takes the next ticket with one atomic add, then spins with `pause`
until the owner field is its ticket. The cores get the lock in the order
they asked for it, so no core waits for ever.

The lock does not stop the timer, so a holder must have interrupts masked
on its core: `spin_lock_irqsave()` masks them and takes the lock.
`spin_lock()` is for code that has them masked already, such as an
interrupt handler.

The lock records the core that holds it. In a debug build
(`BUILD_MODE=debug`), assertions stop a core that takes a lock it holds or
releases a lock it does not hold, and a core that spins for about a
second panics with "spinlock: held too long".

### The scheduler lock

`sched_lock` guards the ready queue, the state of each process and the
list of each wait queue. It is the innermost lock: code that holds it
takes no other lock.

The context switch happens with `sched_lock` held, and the process that
runs next releases it, as in Linux's `finish_task_switch`. A process that
was switched out continues in `schedule_locked()` and its caller releases
the lock. A new process releases it first thing, in `scheduler_tail()`:
the idle task, a new program (`process_entry_trampoline`) and a fork child
(`isr_fork_return`). So no other core can take a process from the queue
while its registers are still being saved.

### Sleeping without lost wakeups

A process that waits for a condition tests it with a lock held, then
sleeps with `wait_queue_block_locked()`. That function puts the process
on the queue with `sched_lock` held before it releases the caller's lock.
A waker takes the caller's lock to change the condition, then
`sched_lock` to wake, so it always finds the process on the queue.

Two other forms exist for conditions that no single lock guards:

- `wait_queue_wait_word()` and `timed_queue_wait_word()` sleep only while a
  counter has the value the caller read before its test. A waker changes
  the counter, then wakes. `waitpid` uses it (the counter `child_events`),
  and so does `poll` (`poll_snapshot()`).
- An interruptible sleep checks for a pending signal with `sched_lock`
  held. A sender sets the signal pending, then takes `sched_lock` to wake
  the process, so a signal between the test and the sleep is not lost.

A timed queue sets its deadline with `sched_lock` held, in the same step
as the waiter goes on the queue, so a timer tick on another core cannot
clear it in between.

### The named locks

| Lock | Guards | Linux |
| --- | --- | --- |
| `sched_lock` | the ready queue, process states, wait queue lists, timed queue deadlines | the run queue lock |
| `signal_lock` (`signal_state_lock()`) | pending and blocked masks, handlers, stop and continue, the exit and exec state of a thread group, waitpid reports | `sighand->siglock` |
| the process table lock | the process table | `tasklist_lock` |
| the page lock of a user space (`vmas.lock`) | the areas and the page tables, against page faults in other threads | `mm->page_table_lock` |
| a lock in each mutex | the state of the mutex | `mutex->wait_lock` |
| a lock in each futex bucket | the check of the futex word and the sleep | the futex hash bucket lock |
| a lock in each completion | its `done` flag | |
| the PCI config lock | the config address and data ports | `pci_config_lock` |
| the RTC lock | the CMOS index and data ports | `rtc_lock` |
| the xHCI event lock | the event ring of a controller | |
| the console lock | the console, and a change of screen mode | `console_lock` |

Reference counts (open user spaces, fd tables, file system contexts,
signal handlers, the threads of a group) are atomics
(`src/kernel/sync/atomic.h`). The timer tick count is a 64-bit atomic, so a
read on i686 is not torn.

### The lock order

A lock on the left can be held while the lock on its right is taken,
never the other way round:

- a mutex, then any spinlock
- `signal_lock`, then the process table lock, then `sched_lock`
- the lock of a `wait_queue_block_locked()` caller, then `sched_lock`
- a futex bucket lock, then `sched_lock`
- the page lock of a user space, then the frame allocator's lock
- the heap lock, then the frame allocator's lock

### Where masking stays

Some code masks interrupts on its own core with no lock, because the state
belongs to the core: the switch of the address space in `execve`, the copy
of the FPU registers in `sigreturn`, the panic and power-off paths, and
`user_space_put()` while it frees the space that the core uses.

### Still for later steps

On one core today, a process that exits can never be freed while it still
runs on its kernel stack. On several cores the parent can call `waitpid`
on another core at that moment; M3 makes the next process on the core free
the stack. Interrupts stay on the boot core until M5.
