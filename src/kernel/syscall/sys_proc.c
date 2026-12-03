#include "kernel/memory/shm.h"
#include "syscall_internal.h"
#include "syscall.h"

#include "kernel/vfs/vfs.h"
#include "kernel/usermode/usermode.h"
#include "kernel/usermode/uaccess.h"
#include "kernel/process/process.h"
#include "kernel/process/wait_status.h"
#include "kernel/scheduler/scheduler.h"
#include "kernel/memory/pmm.h"
#include "kernel/memory/pmm_layout.h"
#include "kernel/memory/mman.h"
#include "kernel/memory/mm.h"
#include "kernel/memory/memory_layout.h"
#include "fd_table.h"
#include "arch/arch.h"
#include "common/memory.h"
#include "common/string.h"
#include "kernel/memory/heap.h"

/**
 * SYS_exit: terminate the current process.
 * arg: EBX = exit code.
 * never returns: the process becomes a zombie until its parent reaps it.
 */
syscall_ret_t sys_exit(struct registers *regs)
{
    int32_t code = (int32_t)syscall_arg(regs, 0);

    usermode_exit(code);

    /* unreachable */
    return 0;
}

/**
 * the argv and envp of one exec, copied in from the user: the strings one
 * after the other, and where each starts. strings and offsets grow as
 * they fill; together (a pointer counted for each entry) they may take
 * USER_ARG_MAX bytes.
 */
typedef struct
{
    char *strings;
    size_t used;
    size_t room;
    size_t *starts;   // an offset in strings for each entry, NO_ENTRY ends a vector
    size_t count;     // entries in starts, the two ends included
    size_t capacity;
    size_t argc;
} exec_args_t;

#define NO_ENTRY ((size_t)-1)

static void exec_args_free(exec_args_t *a)
{
    kfree(a->strings);
    kfree(a->starts);
}

/** room for one more entry in starts */
static int32_t add_start(exec_args_t *a, size_t start)
{
    if (a->count == a->capacity)
    {
        size_t bigger = a->capacity ? a->capacity * 2 : 64;
        size_t *grown = krealloc(a->starts, bigger * sizeof(size_t));
        if (!grown)
        {
            return -ENOMEM;
        }
        a->starts = grown;
        a->capacity = bigger;
    }
    a->starts[a->count++] = start;
    return 0;
}

/**
 * copy one string in at the end of strings, making strings larger (up to
 * USER_ARG_MAX) when it does not fit.
 * @return 0, or -EFAULT, -E2BIG or -ENOMEM.
 */
static int32_t copy_string_from_user(exec_args_t *a, const char *entry)
{
    for (;;)
    {
        int32_t len = strncpy_from_user(a->strings + a->used, entry, a->room - a->used);
        if (len == KERR_FAULT)
        {
            return -EFAULT;
        }
        if (len >= 0)
        {
            int32_t err = add_start(a, a->used);
            if (err < 0)
            {
                return err;
            }
            a->used += (size_t)len + 1;
            return 0;
        }
        if (a->room >= USER_ARG_MAX)
        {
            return -E2BIG;
        }
        size_t bigger = a->room * 2 < USER_ARG_MAX ? a->room * 2 : USER_ARG_MAX;
        char *grown = krealloc(a->strings, bigger);
        if (!grown)
        {
            return -ENOMEM;
        }
        a->strings = grown;
        a->room = bigger;
    }
}

/**
 * copy a user string vector (argv or envp) and its strings in.
 * @param user_vector the user's NULL-terminated array (may itself be NULL).
 * @return the entry count, or a negative errno (EFAULT for bad memory,
 *         E2BIG when the arguments pass USER_ARG_MAX, ENOMEM).
 */
static int32_t copy_vector_from_user(const char **user_vector, exec_args_t *a)
{
    int32_t count = 0;
    while (user_vector)
    {
        const char *entry;
        if (kerr_failed(copy_from_user(&entry, &user_vector[count], sizeof(entry))))
        {
            return -EFAULT;
        }
        if (!entry)
        {
            break;
        }
        int32_t err = copy_string_from_user(a, entry);
        if (err < 0)
        {
            return err;
        }
        count++;
        if (a->used + a->count * sizeof(char *) > USER_ARG_MAX)
        {
            return -E2BIG;
        }
    }
    int32_t err = add_start(a, NO_ENTRY);
    return err < 0 ? err : count;
}

/**
 * copy argv and envp (may be NULL) in. on success *vectors is one array:
 * argv's pointers, NULL, envp's pointers, NULL (kfree it, then
 * exec_args_free); *envp_out points at its envp part.
 * @return 0 or a negative errno.
 */
static int32_t copy_args_from_user(const char **argv, const char **envp, exec_args_t *a,
                                   const char ***vectors, const char ***envp_out)
{
    a->room = 4096;
    a->strings = kmalloc(a->room);
    if (!a->strings)
    {
        return -ENOMEM;
    }
    int32_t ret = copy_vector_from_user(argv, a);
    if (ret < 0)
    {
        return ret;
    }
    a->argc = (size_t)ret;
    ret = copy_vector_from_user(envp, a);
    if (ret < 0)
    {
        return ret;
    }
    const char **v = kmalloc(a->count * sizeof(char *));
    if (!v)
    {
        return -ENOMEM;
    }
    for (size_t i = 0; i < a->count; i++)
    {
        v[i] = a->starts[i] == NO_ENTRY ? NULL : a->strings + a->starts[i];
    }
    *vectors = v;
    *envp_out = v + a->argc + 1;
    return 0;
}

/**
 * SYS_exec: start an ELF binary as a child process (spawn, not execve).
 * args: EBX = path string pointer, ECX = argv array pointer (may be NULL).
 * returns the child's PID, or negative errno on failure.
 */
syscall_ret_t sys_exec(struct registers *regs)
{
    const char *path = (const char *)syscall_arg(regs, 0);
    const char **argv = (const char **)syscall_arg(regs, 1);

    /* copy the path in from user memory, resolved against the cwd */
    char resolved[PATH_MAX];
    int32_t path_err = resolve_user_path(path, resolved, sizeof(resolved));
    if (path_err < 0)
        return path_err;

    /* argv and its strings are user memory too: copy them in first */
    exec_args_t args = {0};
    const char **kargv = NULL;
    const char **kenvp;
    int32_t ret = copy_args_from_user(argv, NULL, &args, &kargv, &kenvp);
    if (ret >= 0)
    {
        ret = (int32_t)exec_program(resolved, kargv);
        if (ret < 0)
            ret = -ENOENT;
    }
    kfree(kargv);
    exec_args_free(&args);
    return ret;
}

/**
 * SYS_execve: replace the calling process's program.
 * args: EBX = path, ECX = argv, EDX = envp (both NULL-terminated, may be
 *       NULL).
 * on success it does not return: the syscall frame now enters the new
 * program (exec_replace). returns a negative errno on failure, with the
 * old program still running.
 */
syscall_ret_t sys_execve(struct registers *regs)
{
    const char *path = (const char *)syscall_arg(regs, 0);
    const char **argv = (const char **)syscall_arg(regs, 1);
    const char **envp = (const char **)syscall_arg(regs, 2);

    char resolved[PATH_MAX];
    int32_t ret = resolve_user_path(path, resolved, sizeof(resolved));
    if (ret < 0)
        return ret;

    exec_args_t args = {0};
    const char **kargv = NULL;
    const char **kenvp = NULL;
    ret = copy_args_from_user(argv, envp, &args, &kargv, &kenvp);
    if (ret >= 0)
        ret = kerr_to_errno(exec_replace(regs, resolved, kargv, kenvp));
    kfree(kargv);
    exec_args_free(&args);

    // on success the frame's EAX was cleared for the new program; keep it
    return ret == 0 ? (syscall_ret_t)REG_RESULT(regs) : ret;
}

/**
 * SYS_fork: create a child process that is a copy of the caller.
 * no arguments. returns the child's PID in the parent, 0 in the child (set
 * up by process_fork), or -ENOMEM.
 */
syscall_ret_t sys_fork(struct registers *regs)
{
    process_t *child = process_fork(regs);
    if (!child)
    {
        return -ENOMEM;
    }
    return (syscall_ret_t)child->pid;
}

/**
 * SYS_exit_group: end every thread of the current process.
 * arg: the exit code. never returns.
 */
syscall_ret_t sys_exit_group(struct registers *regs)
{
    usermode_exit_group((int32_t)syscall_arg(regs, 0));
}

// clone flags (the Linux values)
#define CLONE_VM             0x00000100
#define CLONE_FS             0x00000200
#define CLONE_FILES          0x00000400
#define CLONE_SIGHAND        0x00000800
#define CLONE_THREAD         0x00010000
#define CLONE_SYSVSEM        0x00040000
#define CLONE_SETTLS         0x00080000
#define CLONE_PARENT_SETTID  0x00100000
#define CLONE_CHILD_CLEARTID 0x00200000
#define CLONE_CHILD_SETTID   0x01000000

/**
 * SYS_clone: make a thread of the current process.
 * args: flags, the new thread's user stack pointer, parent_tid,
 *       child_tid, tls.
 * only a thread can be made: flags must have CLONE_VM, FS, FILES, SIGHAND
 * and THREAD (fork makes a process). SETTLS gives the thread tls as its
 * thread pointer (else it has the caller's). PARENT_SETTID and CHILD_SETTID write
 * the new thread's id to parent_tid and child_tid; CHILD_CLEARTID makes
 * the kernel write 0 there when the thread ends. SYSVSEM is accepted and
 * has no effect.
 * returns the new thread's id in the caller and 0 in the thread; -EINVAL
 * for other flags or no stack, -EFAULT for a bad tid address, -EAGAIN if
 * the process table or the memory ran out.
 */
syscall_ret_t sys_clone(struct registers *regs)
{
    uint32_t flags = (uint32_t)syscall_arg(regs, 0);
    uintptr_t stack = syscall_arg(regs, 1);
    uint32_t *parent_tid = (uint32_t *)syscall_arg(regs, 2);
    uint32_t *child_tid = (uint32_t *)syscall_arg(regs, 3);

    const uint32_t thread = CLONE_VM | CLONE_FS | CLONE_FILES | CLONE_SIGHAND | CLONE_THREAD;
    const uint32_t extra = CLONE_SYSVSEM | CLONE_SETTLS | CLONE_PARENT_SETTID |
                           CLONE_CHILD_SETTID | CLONE_CHILD_CLEARTID;
    if ((flags & thread) != thread || (flags & ~(thread | extra)) || !stack)
    {
        return -EINVAL;
    }

    // the addresses are checked before the thread exists (0 for now)
    uint32_t tid = 0;
    if (((flags & CLONE_PARENT_SETTID) &&
         kerr_failed(copy_to_user(parent_tid, &tid, sizeof(tid)))) ||
        ((flags & CLONE_CHILD_SETTID) && kerr_failed(copy_to_user(child_tid, &tid, sizeof(tid)))))
    {
        return -EFAULT;
    }

    process_t *child = process_clone_thread(regs, stack);
    if (!child)
    {
        return -EAGAIN;
    }
    tid = child->pid;
    // the memory is shared, so both writes are seen by both threads
    if (flags & CLONE_PARENT_SETTID)
    {
        (void)copy_to_user(parent_tid, &tid, sizeof(tid));
    }
    if (flags & CLONE_CHILD_SETTID)
    {
        (void)copy_to_user(child_tid, &tid, sizeof(tid));
    }
    if (flags & CLONE_CHILD_CLEARTID)
    {
        child->clear_tid = (uintptr_t)child_tid;
    }
    if (flags & CLONE_SETTLS)
    {
        child->tls = syscall_arg(regs, 4);
    }
    scheduler_ready(child);
    return (syscall_ret_t)tid;
}

/**
 * SYS_set_tls: set the calling thread's thread pointer, which user code
 * reaches its thread-local storage through (%fs:0 on x86_64, %gs:0 on
 * i686). arg: the address. returns 0.
 */
syscall_ret_t sys_set_tls(struct registers *regs)
{
    process_t *proc = process_current();
    proc->tls = syscall_arg(regs, 0);
    arch_set_tls(proc->tls);
    return 0;
}

/**
 * SYS_gettid: the calling thread's id (the pid for a single thread).
 */
syscall_ret_t sys_gettid(struct registers *regs)
{
    (void)regs;
    return (syscall_ret_t)process_current()->pid;
}

/**
 * SYS_getpid: return the current process ID (the thread group's id).
 */
syscall_ret_t sys_getpid(struct registers *regs)
{
    (void)regs;
    process_t *proc = process_current();
    if (!proc)
    {
        return -1;
    }
    return (int32_t)proc->tgid;
}

/**
 * SYS_waitpid: wait for a child process to exit and reap it.
 * args: EBX = pid (a child's pid, or -1 for any child),
 *       ECX = int *status (may be NULL; receives the wait status,
 *             wait_status.h), EDX = options (WNOHANG).
 * with WUNTRACED a stopped child and with WCONTINUED a continued one is
 * reported (once) too, without reaping it.
 * returns the child's pid; 0 with WNOHANG when no matching child has
 * anything to report yet; -ECHILD if there is no matching child; -EINVAL for a
 * pid of 0 or below -1 (process groups come later); -EFAULT for a bad
 * status pointer (the child is reaped anyway).
 */
syscall_ret_t sys_waitpid(struct registers *regs)
{
    int32_t pid = (int32_t)syscall_arg(regs, 0);
    int32_t *user_status = (int32_t *)syscall_arg(regs, 1);
    uint32_t options = (uint32_t)syscall_arg(regs, 2);
    process_t *parent = process_current();

    if (!parent || pid == 0 || pid < -1 || (options & ~(uint32_t)(WNOHANG | WUNTRACED | WCONTINUED)))
    {
        return -EINVAL;
    }

    // the counter is read before each search: a child that exits after
    // the search changes it, so the sleep does not start
    process_t *leader = parent->leader;
    process_t *child;
    int32_t status;
    for (;;)
    {
        uint32_t seen = __atomic_load_n(&leader->child_events, __ATOMIC_SEQ_CST);
        bool has_child;
        uint32_t flags = signal_state_lock();
        child = process_find_waitable_child(parent, pid, options, &has_child);
        if (child)
        {
            // a stop or a continue is reported once; an exit reaps the child
            if (child->state == PROC_STATE_ZOMBIE)
            {
                status = child->exit_status;
                // the child's CPU time, and its children's, counts as the
                // parent's
                leader->cutime += child->utime + child->cutime;
                leader->cstime += child->stime + child->cstime;
            }
            else
            {
                status = child->wait_report == WAIT_REPORT_STOPPED
                             ? WAIT_STATUS_STOPPED(child->stop_signal)
                             : WAIT_STATUS_CONTINUED;
                child->wait_report = WAIT_REPORT_NONE;
            }
            signal_state_unlock(flags);
            break;
        }
        signal_state_unlock(flags);

        if (!has_child)
        {
            return -ECHILD;
        }
        if (options & WNOHANG)
        {
            return 0;
        }
        if (signal_pending(parent))
        {
            return -ERESTARTSYS;
        }
        // the children's exits wake the group's leader's queue
        wait_queue_wait_word(&leader->child_exit, &leader->child_events, seen);
    }

    uint32_t child_pid = child->pid;
    if (child->reaped)
    {
        process_destroy(child);
    }

    if (user_status && kerr_failed(copy_to_user(user_status, &status, sizeof(status))))
    {
        return -EFAULT;
    }
    return (syscall_ret_t)child_pid;
}

/**
 * SYS_getppid: return the parent's pid, or 0 if the parent has exited.
 */
syscall_ret_t sys_getppid(struct registers *regs)
{
    (void)regs;
    process_t *proc = process_current();
    return proc ? (syscall_ret_t)proc->parent_pid : 0;
}

/**
 * SYS_sched_yield: let other ready processes run first. returns 0.
 */
syscall_ret_t sys_sched_yield(struct registers *regs)
{
    (void)regs;
    scheduler_yield();
    return 0;
}

/**
 * SYS_sbrk: grow the user program break.
 * args: EBX = increment (signed; only positive values supported for now).
 * returns the previous break address on success, or -1 on failure.
 *
 * if increment is 0, simply returns the current break without changing it.
 * for positive increments, grows the heap area; the new pages are backed
 * with zeroed frames on first touch.
 */
static syscall_ret_t sbrk_locked(struct registers *regs)
{
    intptr_t increment = (intptr_t)syscall_arg(regs, 0);
    uintptr_t old_brk = usermode_get_brk();

    /* increment of 0: just return current break */
    if (increment == 0)
    {
        return (syscall_ret_t)old_brk;
    }

    /* negative increment not supported yet */
    if (increment < 0)
    {
        return -1;
    }

    uintptr_t new_brk = old_brk + (uintptr_t)increment;

    /* overflow check */
    if (new_brk < old_brk)
    {
        return -1;
    }

    process_t *proc = process_current();
    if (!proc)
    {
        return -1;
    }

    /* pages up to PAGE_ALIGN_UP(old_brk) are already mapped (the page
     * holding old_brk may contain earlier allocations): map only the pages
     * from there to PAGE_ALIGN_UP(new_brk). */
    uintptr_t page = PAGE_ALIGN_UP(old_brk);
    uintptr_t end = PAGE_ALIGN_UP(new_brk);

    if (end > page)
    {
        /* the heap area grows to cover the new pages; it may not run into
         * another area (the stack, an mmap) */
        if (!vma_range_free(&proc->space->vmas, page, end))
        {
            return -1;
        }

        // the page lock: a fault in another thread reads the areas
        uint32_t lock_flags = spin_lock_irqsave(&proc->space->vmas.lock);
        vma_t *heap = vma_find_kind(&proc->space->vmas, VMA_HEAP);
        kerr_t err = KERR_OK;
        if (heap && heap->end == page)
        {
            heap->end = end;
        }
        else
        {
            err = vma_insert_locked(&proc->space->vmas, page, end, PROT_READ | PROT_WRITE,
                                    VMA_HEAP);
        }
        spin_unlock_irqrestore(&proc->space->vmas.lock, lock_flags);
        if (kerr_failed(err))
        {
            return -1;
        }
    }

    /* the new pages are backed on first touch (demand paging) */
    usermode_set_brk(new_brk);
    return (syscall_ret_t)old_brk;
}

syscall_ret_t sys_sbrk(struct registers *regs)
{
    // one memory syscall at a time among the threads of the process
    user_space_t *space = process_current()->space;
    mutex_lock(&space->lock);
    syscall_ret_t result = sbrk_locked(regs);
    mutex_unlock(&space->lock);
    return result;
}

/**
 * SYS_mmap: map memory into the calling process.
 * args: EBX = addr, ECX = length, EDX = prot | flags << 8, ESI = fd,
 *       EDI = offset in pages (prot and flags share a register: all five
 *       are taken).
 *
 * two forms:
 *   - anonymous (MAP_ANONYMOUS, fd < 0): zero-filled pages, backed on first
 *     touch.
 *   - device-backed (fd is an open device node): route through vfs_mmap so the
 *     device maps its own memory (e.g. the framebuffer's LFB).
 * with MAP_FIXED the mapping is placed exactly at addr (page-aligned, user
 * space), replacing whatever was mapped there. otherwise addr is a hint,
 * used if that range of the mmap region is free; failing that, the lowest
 * free range of the region is used.
 * returns the mapped address, or MAP_FAILED (-1) on error.
 */
static syscall_ret_t mmap_locked(struct registers *regs)
{
    uintptr_t hint = syscall_arg(regs, 0);
    size_t length = syscall_arg(regs, 1);
    uint32_t prot_flags = (uint32_t)syscall_arg(regs, 2);
    int prot = (int)(prot_flags & 0xFFu);
    int flags = (int)(prot_flags >> 8);
    int32_t fd = (int32_t)syscall_arg(regs, 3);
    // the offset comes in pages, so i686 can pass a 64-bit byte offset
    uint64_t offset = (uint64_t)syscall_arg(regs, 4) << PAGE_SHIFT;

    process_t *proc = process_current();
    size_t len_pages = PAGE_ALIGN_UP(length);
    if (!proc || length == 0 || len_pages == 0)
    {
        return (syscall_ret_t)MAP_FAILED; // empty, or so large it wrapped
    }

    // a device mapping needs an open device node behind fd
    fd_entry_t *entry = NULL;
    if (!(flags & MAP_ANONYMOUS))
    {
        entry = (fd >= 0) ? fd_get(fd) : NULL;
        if (!entry)
        {
            return (syscall_ret_t)MAP_FAILED;
        }
    }

    // choose the range, then record it as an area before mapping anything
    uintptr_t virt;
    if (flags & MAP_FIXED)
    {
        if (!PAGE_IS_ALIGNED(hint) || hint < USER_SPACE_START ||
            len_pages > USER_SPACE_END - hint)
        {
            return (syscall_ret_t)MAP_FAILED;
        }
        if (kerr_failed(mm_unmap(proc, hint, hint + len_pages)))
        {
            return (syscall_ret_t)MAP_FAILED;
        }
        virt = hint;
    }
    else if (hint != 0 && PAGE_IS_ALIGNED(hint) && hint >= USER_MMAP_BASE &&
             len_pages <= USER_MMAP_END - hint &&
             vma_range_free(&proc->space->vmas, hint, hint + len_pages))
    {
        virt = hint;
    }
    else
    {
        virt = vma_find_free(&proc->space->vmas, len_pages, USER_MMAP_BASE, USER_MMAP_END);
        if (virt == 0)
        {
            return (syscall_ret_t)MAP_FAILED; /* region exhausted */
        }
    }

    uint32_t area_prot = (uint32_t)prot & (PROT_READ | PROT_WRITE | PROT_EXEC);
    vma_kind_t kind = VMA_ANON;
    if (!(flags & MAP_ANONYMOUS))
    {
        kind = shm_is_file(entry->file) ? VMA_SHARED : VMA_DEVICE;
    }
    if (kerr_failed(vma_insert(&proc->space->vmas, virt, virt + len_pages, area_prot, kind)))
    {
        return (syscall_ret_t)MAP_FAILED; /* too many areas */
    }

    // anonymous memory needs nothing now: each page is backed with a zeroed
    // frame the first time it is touched (demand paging). a device maps its
    // own memory up front.
    if (!(flags & MAP_ANONYMOUS))
    {
        int32_t err = file_mmap(entry->file, proc->space->page_directory, virt, len_pages, prot, offset);
        if (err != 0)
        {
            // the pages mapped before the error go too
            mm_unmap(proc, virt, virt + len_pages);
            return (syscall_ret_t)MAP_FAILED;
        }
    }

    return (syscall_ret_t)virt;
}

syscall_ret_t sys_mmap(struct registers *regs)
{
    // one memory syscall at a time among the threads of the process
    user_space_t *space = process_current()->space;
    mutex_lock(&space->lock);
    syscall_ret_t result = mmap_locked(regs);
    mutex_unlock(&space->lock);
    return result;
}

/**
 * SYS_shm_create: make a shared memory object (kernel/memory/shm.h).
 * args: EBX = size in bytes (rounded up to pages), ECX = fd flags
 *       (FD_CLOEXEC).
 * returns the new fd (open read-write; map it with mmap), or -EINVAL,
 * -ENOMEM, -EMFILE.
 */
syscall_ret_t sys_shm_create(struct registers *regs)
{
    size_t size = syscall_arg(regs, 0);
    uint32_t fd_flags = (uint32_t)syscall_arg(regs, 1) & FD_CLOEXEC;
    process_t *proc = process_current();

    file_t *file;
    kerr_t err = shm_create(size, &file);
    if (kerr_failed(err))
    {
        return kerr_to_errno(err);
    }
    int fd = fd_install(proc, file, fd_flags, 0);
    if (fd < 0)
    {
        file_unref(file);
    }
    return fd;
}

/**
 * SYS_munmap: remove mappings from the calling process.
 * args: EBX = addr (page-aligned), ECX = length.
 * every page of [addr, addr + length) that is mapped is removed; parts that
 * are not mapped are skipped. returns 0, or a negative errno.
 */
static syscall_ret_t munmap_locked(struct registers *regs)
{
    uintptr_t addr = syscall_arg(regs, 0);
    size_t length = syscall_arg(regs, 1);
    process_t *proc = process_current();

    size_t len_pages = PAGE_ALIGN_UP(length);
    if (!proc || length == 0 || len_pages == 0 || addr + len_pages < addr)
    {
        return -EINVAL;
    }

    return kerr_to_errno(mm_unmap(proc, addr, addr + len_pages));
}

syscall_ret_t sys_munmap(struct registers *regs)
{
    // one memory syscall at a time among the threads of the process
    user_space_t *space = process_current()->space;
    mutex_lock(&space->lock);
    syscall_ret_t result = munmap_locked(regs);
    mutex_unlock(&space->lock);
    return result;
}

/**
 * SYS_mprotect: change the protection of mapped memory.
 * args: EBX = addr (page-aligned), ECX = length, EDX = prot.
 * returns 0, -ENOMEM if part of the range is not mapped, or another
 * negative errno.
 */
static syscall_ret_t mprotect_locked(struct registers *regs)
{
    uintptr_t addr = syscall_arg(regs, 0);
    size_t length = syscall_arg(regs, 1);
    uint32_t prot = (uint32_t)syscall_arg(regs, 2) & (PROT_READ | PROT_WRITE | PROT_EXEC);
    process_t *proc = process_current();

    size_t len_pages = PAGE_ALIGN_UP(length);
    if (!proc || length == 0 || len_pages == 0 || addr + len_pages < addr)
    {
        return -EINVAL;
    }

    kerr_t err = mm_protect(proc, addr, addr + len_pages, prot);
    if (err == KERR_NOENT)
    {
        return -ENOMEM; // POSIX's error for an unmapped range
    }
    return kerr_to_errno(err);
}

syscall_ret_t sys_mprotect(struct registers *regs)
{
    // one memory syscall at a time among the threads of the process
    user_space_t *space = process_current()->space;
    mutex_lock(&space->lock);
    syscall_ret_t result = mprotect_locked(regs);
    mutex_unlock(&space->lock);
    return result;
}

/**
 * the process a pid names for setpgid and friends: 0 is the caller. the
 * id of a thread that is not a leader names no process.
 */
static process_t *target_process(int32_t pid)
{
    if (pid < 0)
        return NULL;
    process_t *proc = pid == 0 ? process_current() : process_get((uint32_t)pid);
    return proc && (pid == 0 || proc->pid == proc->tgid) ? proc : NULL;
}

/**
 * SYS_setpgid: move a process into a process group.
 * args: EBX = pid (0: the caller; else the caller or one of its children),
 *       ECX = pgid (0: the target's own pid, a new group).
 * the group must be new or exist in the caller's session.
 * returns 0, or -ESRCH, -EPERM, -EINVAL.
 */
syscall_ret_t sys_setpgid(struct registers *regs)
{
    int32_t pid = (int32_t)syscall_arg(regs, 0);
    int32_t pgid = (int32_t)syscall_arg(regs, 1);
    process_t *caller = process_current();

    if (pgid < 0)
        return -EINVAL;

    process_t *target = target_process(pid);
    if (!target || (target->tgid != caller->tgid && target->parent_pid != caller->tgid) ||
        target->leader->threads == 0)
        return -ESRCH;
    if (target->sid != caller->sid || target->sid == target->tgid)
        return -EPERM; // another session, or a session leader

    uint32_t group = pgid == 0 ? target->tgid : (uint32_t)pgid;
    if (group != target->tgid && !process_group_exists(group, caller->sid))
        return -EPERM;

    target->pgid = group;
    process_sync_threads(target);
    return 0;
}

/**
 * SYS_getpgid: the process group of a process (pid 0: the caller).
 */
syscall_ret_t sys_getpgid(struct registers *regs)
{
    process_t *target = target_process((int32_t)syscall_arg(regs, 0));
    return target ? (syscall_ret_t)target->pgid : -ESRCH;
}

/**
 * SYS_setsid: start a new session, with the caller as the leader of it and
 * of a new process group, and no controlling terminal.
 * returns the new session id, or -EPERM if the caller leads a group.
 */
syscall_ret_t sys_setsid(struct registers *regs)
{
    (void)regs;
    process_t *caller = process_current();

    if (caller->pgid == caller->tgid || process_group_exists(caller->tgid, caller->sid))
        return -EPERM;

    caller->sid = caller->tgid;
    caller->pgid = caller->tgid;
    process_sync_threads(caller);
    return (syscall_ret_t)caller->sid;
}

/**
 * SYS_getsid: the session of a process (pid 0: the caller).
 */
syscall_ret_t sys_getsid(struct registers *regs)
{
    process_t *target = target_process((int32_t)syscall_arg(regs, 0));
    return target ? (syscall_ret_t)target->sid : -ESRCH;
}

// getpriority and setpriority: which processes "who" names
#define PRIO_PROCESS 0 // one process (0: the caller)
#define PRIO_PGRP    1 // a process group (0: the caller's)
#define PRIO_USER    2 // the processes of a user (0: the caller's)
#define NICE_MIN     (-20)
#define NICE_MAX     19

typedef struct
{
    uint32_t which;
    uint32_t who;
    bool set;         // change the nice value (else read it)
    int32_t nice;     // the value to set; or the lowest found
    uint32_t matched; // processes named
    int32_t error;    // the first refusal
} priority_walk_t;

static bool priority_names(const process_t *proc, const priority_walk_t *w)
{
    if (proc->state == PROC_STATE_ZOMBIE)
    {
        return false;
    }
    switch (w->which)
    {
    case PRIO_PROCESS:
        return proc->tgid == w->who; // every thread of the process
    case PRIO_PGRP:
        return proc->pgid == w->who;
    default:
        return proc->uid == w->who;
    }
}

/** read or change the nice value of each process the walk names */
static void priority_visit(process_t *proc, void *ctx)
{
    priority_walk_t *w = ctx;
    if (!priority_names(proc, w))
    {
        return;
    }
    w->matched++;
    if (!w->set)
    {
        if (w->matched == 1 || proc->nice < w->nice)
        {
            w->nice = proc->nice;
        }
        return;
    }

    // anyone but root: only its own processes, and only less CPU
    process_t *caller = process_current();
    if (caller->euid != 0 && caller->euid != proc->uid && caller->uid != proc->uid)
    {
        w->error = w->error ? w->error : -EPERM;
        return;
    }
    if (caller->euid != 0 && w->nice < proc->nice)
    {
        w->error = w->error ? w->error : -EACCES;
        return;
    }
    proc->nice = w->nice;
}

/** fill a walk for which and who (0: the caller's) */
static int32_t priority_walk(struct registers *regs, priority_walk_t *w)
{
    process_t *caller = process_current();
    w->which = (uint32_t)syscall_arg(regs, 0);
    w->who = (uint32_t)syscall_arg(regs, 1);
    if (w->which > PRIO_USER)
        return -EINVAL;
    if (w->who == 0)
    {
        w->who = w->which == PRIO_PROCESS ? caller->tgid
                 : w->which == PRIO_PGRP  ? caller->pgid
                                          : caller->uid;
    }
    process_for_each(priority_visit, w);
    if (w->matched == 0)
        return -ESRCH;
    return w->error;
}

/**
 * SYS_getpriority: the nice value of processes.
 * args: which (PRIO_PROCESS, PRIO_PGRP, PRIO_USER), who (0: the caller's).
 * returns 20 - nice of the one with the most CPU (1 to 40, never
 * negative), or a negative errno (ESRCH: none, EINVAL).
 */
syscall_ret_t sys_getpriority(struct registers *regs)
{
    priority_walk_t w = {0};
    int32_t err = priority_walk(regs, &w);
    return err < 0 ? err : (syscall_ret_t)(20 - w.nice);
}

/**
 * SYS_setpriority: set the nice value (-20 to 19) of processes; it sets
 * the length of their time slice. only root may lower it.
 * args: which, who (as getpriority), the nice value.
 * returns 0, or a negative errno (ESRCH, EPERM, EACCES, EINVAL).
 */
syscall_ret_t sys_setpriority(struct registers *regs)
{
    priority_walk_t w = {.set = true};
    int32_t nice = (int32_t)syscall_arg(regs, 2);
    w.nice = nice < NICE_MIN ? NICE_MIN : nice > NICE_MAX ? NICE_MAX : nice;
    return priority_walk(regs, &w);
}
