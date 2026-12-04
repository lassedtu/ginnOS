# Several cores

ginnOS is getting support for computers with several cores (SMP). The
work follows the Linux design on x86, in a smaller form, and comes in
steps (M0 to M5). This page describes what is built. Today ginnOS starts
only the boot core.

| Step | What it adds | State |
| --- | --- | --- |
| M0 | data for each core | built |
| M1 | locks that work across cores | to do |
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
