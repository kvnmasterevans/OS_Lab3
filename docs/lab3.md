# CS 202 Lab 3: xv6 Threads — Technical Documentation

This document describes how kernel-level threads were added to xv6-riscv for Lab 3.
It goes from the overall design down to the code, and records how everything was
tested, what was changed along the way, and where the implementation deliberately
stops. It is meant both as technical documentation of the repository and as the
source material for the final report.

All references are to the code at commit `76c84bf` (branch `main`); the original
xv6 the lab started from is commit `f5b93ef`. Code excerpts are abridged with `...`,
and a few explanatory comments in them are not in the source.

---

## 1. Summary

| Part | What it provides | Status |
|---|---|---|
| Part 1: `clone()` | A system call that creates a thread: a new PCB that shares its parent's page table, runs on a caller-supplied user stack, and has its own trapframe mapped at a distinct virtual address. `wait()` reaps a thread without freeing the shared address space. | Done, tested on 3 CPUs |
| Part 2: thread library | `thread_create()`, plus a test-and-set spin lock (`lock_init`, `lock_acquire`, `lock_release`) in `user/thread.c` / `user/thread.h`, linked into every user program. | Done, tested on 3 CPUs |
| Test program | The handout's frisbee program, `user/lab3_test.c`, unmodified. | `lab3_test 10 3` and `lab3_test 21 20` pass |

The design in one paragraph: a thread is an ordinary xv6 process slot (`struct proc`)
whose `pagetable` points at its parent's page table instead of a new one. Everything
xv6 needs per thread of execution — PID, kernel stack, scheduler context, trapframe —
stays private, while all user memory is shared. The only part of xv6 that assumed
"one address space ⇔ one trapframe at `TRAPFRAME`" is the user/kernel trap path, so
each thread's trapframe is mapped at its own address, `TRAPFRAME - PGSIZE * thread_id`,
and the trampoline is told which one to use.

---

## 2. Design overview

### 2.1 What a thread shares and what it owns

| Resource | Process (`fork`) | Thread (`clone`) |
|---|---|---|
| Page table, and therefore all user memory: code, globals, heap, every user stack | private copy | **shared** with the parent |
| Trampoline page mapping | own mapping | **shared** (already in the parent's page table) |
| `struct proc` slot, PID | own | own |
| `thread_id` | 0 | 1 … 20 |
| Trapframe (kernel page) and its user-space mapping | own, mapped at `TRAPFRAME` | own, mapped at `TRAPFRAME - PGSIZE * thread_id` |
| Kernel stack | own (fixed per slot) | own (fixed per slot) |
| Scheduler `context` | own | own |
| User stack | copied with memory | own region of the shared heap, allocated by the caller |
| Open-file table | copies (`filedup`) | copies (`filedup`) — the handout does not require sharing |
| Current directory | `idup` | `idup` |
| `sz` (size of user memory) | own | snapshot of the parent's at `clone()` time (see §9) |

### 2.2 Address-space layout with threads

```
MAXVA ──────────────►  ┌────────────────────┐
                       │ trampoline         │  shared, mapped once by the parent
TRAPFRAME ──────────►  ├────────────────────┤
                       │ trapframe (parent) │  thread_id 0
TRAPFRAME - 1*PGSIZE ► ├────────────────────┤
                       │ trapframe (thr. 1) │  thread_id 1
TRAPFRAME - 2*PGSIZE ► ├────────────────────┤
                       │ trapframe (thr. 2) │  thread_id 2
                       │        ...         │  ... up to thread_id 20
                       ├────────────────────┤
                       │                    │
                       │       heap         │  thread stacks are malloc()ed here
                       ├────────────────────┤
                       │ user stack (main)  │
                       │ user text and data │
0 ──────────────────►  └────────────────────┘
```

The 20 trapframe pages sit just below the top of the 256 GB user address range, far
above any heap xv6 can grow, so they cannot collide with user memory. They are mapped
`PTE_R | PTE_W` without `PTE_U`, so user code cannot read or overwrite another
thread's saved registers.

### 2.3 The one subtle part: finding the right trapframe on a trap

When a user thread traps into the kernel, `uservec` in the trampoline runs with the
*user* page table still installed and must save all 31 user registers somewhere before
it can switch to the kernel. Stock xv6 does `li a0, TRAPFRAME`, which works because
every address space has exactly one trapframe. With threads, all threads of a process
share one page table but each has a different trapframe address, and the trampoline
code is the same for everyone, so the address must come from per-hart state.

The solution (the handout's design) keeps the **current thread's trapframe address in
the `sscratch` CSR whenever the hart is in user mode**:

* On the way **out** to user space, `usertrapret()` passes the thread's trapframe
  address to `userret`, which writes it to `sscratch` before restoring the user
  registers and executing `sret`.
* On the way **in**, `uservec` swaps `a0` with `sscratch` in one instruction
  (`csrrw a0, sscratch, a0`), so `a0` now holds the trapframe address and `sscratch`
  holds the user's `a0`, which is then saved into the trapframe.

`sscratch` is a per-hart register and is rewritten on every return to user space, so it
always describes whichever thread is currently running on that hart.

---

## 3. Files changed

Compared to the original xv6 (`f5b93ef`):

| File | Change | Part |
|---|---|---|
| `kernel/proc.h` | new field `thread_id` in `struct proc` | 1 |
| `kernel/proc.c` | `allocproc_thread()`, `clone()`, thread-aware `freeproc()` | 1 |
| `kernel/trampoline.S` | `uservec` gets the trapframe address from `sscratch`; `userret` takes it as an argument | 1 |
| `kernel/trap.c` | `usertrapret()` passes `TRAPFRAME - PGSIZE * thread_id` to `userret` | 1 |
| `kernel/sysproc.c` | `sys_clone()` | 1 |
| `kernel/syscall.h`, `kernel/syscall.c` | system call number 22 and dispatch entry | 1 |
| `kernel/defs.h` | `clone()` prototype | 1 |
| `user/usys.pl`, `user/user.h` | user-space stub and prototype for `clone()` | 1 |
| `user/clonetest.c` | *new:* small single-thread test of `clone()` | 1 |
| `user/thread.h`, `user/thread.c` | *new:* the thread library | 2 |
| `user/lab3_test.c` | *new:* the handout's frisbee program, unmodified | 2 |
| `Makefile` | `thread.o` in `ULIB`; `_clonetest`, `_lab3_test` in `UPROGS`; toolchain flags (§6) | 1, 2, build |
| `user/usertests.c` | one-line signature fix for GCC 15 (§6) | build |

`CPUS := 3`, which the handout requires, was already the default in this version of
the Makefile.

Commit history on `main`:

| Commit | Author | Content |
|---|---|---|
| `5917d72` | Kevin Evans | Initial Part 1: `clone()`, trampoline and `usertrapret()` changes, `freeproc()`, `clonetest` |
| `9ab1e46` | Yuxiang Lin | Build fixes for GCC 15 |
| `eb63120` | Yuxiang Lin | Part 1 fixes found in review (§8) |
| `76c84bf` | Yuxiang Lin | Part 2: thread library and `lab3_test` |

---

## 4. Part 1: the `clone()` system call

### 4.1 New PCB field

```c
// kernel/proc.h, struct proc
  int pid;                     // Process ID
  int thread_id;               // 0 = normal process, 1..20 = thread created by clone()
```

`thread_id` is 0 for every process created by `fork()` or `userinit()` (set in
`allocproc()`) and 1–20 for threads. `freeproc()` resets it to 0 when a slot is freed.
It decides two things: where the thread's trapframe is mapped (and so what
`usertrapret()` hands to the trampoline), and how much `freeproc()` tears down.

### 4.2 Registering the system call

`clone` is system call 22, registered the same way as every other xv6 call:

```c
// kernel/syscall.h
#define SYS_clone 22

// kernel/syscall.c
extern uint64 sys_clone(void);
...
[SYS_clone]   sys_clone,

// kernel/sysproc.c
uint64
sys_clone(void)
{
  uint64 stack;

  argaddr(0, &stack);
  return clone((void*)stack);
}
```

plus `entry("clone");` in `user/usys.pl` (which generates the `ecall` stub),
`int clone(void*);` in `user/user.h`, and `int clone(void*);` in `kernel/defs.h`.

### 4.3 `allocproc_thread()`: a PCB without a page table

`fork()` uses `allocproc()`, which also builds a brand-new page table with the
trampoline and the trapframe mapped at `TRAPFRAME`. None of that is right for a thread:
it must use its parent's page table, the trampoline is already mapped there, and its
trapframe address depends on a thread ID that has not been chosen yet. So `clone()`
uses a separate allocator that does only the parts every thread needs:

```c
// kernel/proc.c
static struct proc*
allocproc_thread(void)
{
  struct proc *p;

  for(p = proc; p < &proc[NPROC]; p++) {
    acquire(&p->lock);
    if(p->state == UNUSED) {
      goto found;
    } else {
      release(&p->lock);
    }
  }
  return 0;

found:
  p->pid = allocpid();
  p->thread_id = 0;
  p->state = USED;

  // Allocate a trapframe page.
  if((p->trapframe = (struct trapframe *)kalloc()) == 0){
    freeproc(p);
    release(&p->lock);
    return 0;
  }

  // Set up new context to start executing at forkret,
  // which returns to user space.
  memset(&p->context, 0, sizeof(p->context));
  p->context.ra = (uint64)forkret;
  p->context.sp = p->kstack + PGSIZE;

  return p;
}
```

It returns with `p->lock` held and `p->pagetable == 0` (every `UNUSED` slot has a null
page table, because `freeproc()` clears it and `proc[]` starts zeroed). The kernel stack
needs no allocation: xv6 maps one per slot at boot (`proc_mapstacks()`, `procinit()`).

### 4.4 `clone()` step by step

```c
int clone(void *stack)
```

Returns the new thread's PID to the caller and 0 in the new thread, or -1 on failure.

**1. Sanity check and allocation.**

```c
  if(stack == 0)
    return -1;
  ...
  // allocate a PCB and trapframe only; the page table is shared.
  if((np = allocproc_thread()) == 0)
     return -1;

  np->pagetable = p->pagetable;
  np->sz = p->sz;
```

**2. Choosing a thread ID.** The ID must not be in use by any other thread of the same
parent, including a `ZOMBIE` thread that has exited but has not been reaped, because its
trapframe page is still mapped until `wait()` frees it. `clone()` picks the smallest free
ID from 1 to 20:

```c
  release(&np->lock);
  acquire(&wait_lock);

  for(id = 1; id <= 20; id++) {
    used = 0;
    for(pp = proc; pp < &proc[NPROC]; pp++) {
      if(pp == np)
        continue;
      acquire(&pp->lock);
      if(pp->parent == p &&
         pp->thread_id == id &&
         pp->state != UNUSED)
        used = 1;
      release(&pp->lock);
    }
    if(!used)
      break;
  }

  if(id <= 20) {
    acquire(&np->lock);
    np->thread_id = id;
    np->parent = p;
  }
  release(&wait_lock);

  if(id > 20) {                 // all 20 IDs taken
    acquire(&np->lock);
    np->pagetable = 0;
    freeproc(np);
    release(&np->lock);
    return -1;
  }
```

Locking follows xv6's rules: `pp->parent` is protected by `wait_lock`, and locks are
taken in the same order as in `wait()` (`wait_lock`, then one `pp->lock` at a time), so
this cannot deadlock against `wait()` or `exit()`. Setting `thread_id` and `parent`
together under `wait_lock` means the thread becomes a visible child of `p` with its ID
already assigned. Reusing freed IDs (instead of a counter that only increases) means a
process can create any number of threads over its lifetime, as long as at most 20 exist
at once.

**3. Mapping the trapframe into the shared page table.**

```c
  uint64 trapframe_va = TRAPFRAME - PGSIZE * np->thread_id;

  if(mappages(p->pagetable, trapframe_va, PGSIZE,
              (uint64)np->trapframe, PTE_R | PTE_W) < 0) {
    np->pagetable = 0;
    freeproc(np);
    release(&np->lock);
    return -1;
  }
```

Only the trapframe is mapped; the trampoline is already in the parent's page table and
mapping it again would trigger `panic: mappages: remap`. Both error paths set
`np->pagetable = 0` before `freeproc()`, so `freeproc()` frees only the new trapframe
page and never touches the shared page table or unmaps something that was not mapped.

**4. Initial register state.**

```c
  *(np->trapframe) = *(p->trapframe);
  np->trapframe->a0 = 0;
  np->trapframe->sp = (uint64)stack;
```

The thread starts as an exact copy of the caller's user registers at the moment of the
system call. Since `usertrap()` already advanced the caller's `epc` past the `ecall`
before dispatching the system call, the thread resumes at the instruction after the
`ecall` in the `clone()` user stub, with `a0 = 0` (so `clone()` returns 0 in the thread)
and `sp` = the stack address passed in. Every other register, including `ra` and the
frame pointer `s0`, is the caller's; §5.2 explains why this matters for
`thread_create()`.

**5. Files, name, current directory, and start.**

```c
  // give the thread its own copies of the open file descriptors
  // (like fork()), so it can use stdout etc.
  for(int i = 0; i < NOFILE; i++)
    if(p->ofile[i])
      np->ofile[i] = filedup(p->ofile[i]);

  safestrcpy(np->name, p->name, sizeof(p->name));
  np->cwd = idup(p->cwd);
  uint64 pid = np->pid;

  np->state = RUNNABLE;
  release(&np->lock);

  return pid;
```

The file descriptors are copied exactly as `fork()` copies them. The handout says
threads do not need to *share* a descriptor table, but each one still needs open
descriptors: without them a thread's `printf()` writes to a closed fd 1 and its output
is silently lost. Each thread's own `exit()` closes its copies.

The thread becomes `RUNNABLE` only after its page table, trapframe mapping and registers
are complete, so no CPU can schedule it half-built.

### 4.5 Per-thread trapframes on the trap path

**`usertrapret()`** (`kernel/trap.c`) computes the thread's trapframe address and passes
it, together with the `satp` value, to `userret`:

```c
  uint64 trampoline_userret = TRAMPOLINE + (userret - trampoline);
  uint64 trapframe_va = TRAPFRAME - PGSIZE * p->thread_id;
  ((void (*)(uint64,uint64))trampoline_userret)(trapframe_va,satp);
```

For a normal process, `thread_id` is 0, so this is exactly `TRAPFRAME`; the handout's
two-case version (`TRAPFRAME` for ID 0, `TRAPFRAME - PGSIZE * thread_id` otherwise) is
the same expression.

**`userret`** (`kernel/trampoline.S`) now takes the trapframe address in `a0` and the
page table in `a1`, records the trapframe address in `sscratch`, restores the user
registers from it, and restores the user's `a0` last:

```asm
userret:
        # userret(trapframe, pagetable)
        # a0: thread-specific trapframe virtual address.
        # a1: user page table, for satp.

        sfence.vma zero, zero
        csrw satp, a1
        sfence.vma zero, zero

        csrw sscratch, a0          # remember this thread's trapframe

        ld ra, 40(a0)              # restore all but a0 ...
        ...
        ld t6, 280(a0)

        ld a0, 112(a0)             # ... then the user's a0
        sret
```

**`uservec`** gets the trapframe address back from `sscratch` instead of loading the
constant `TRAPFRAME`:

```asm
uservec:
        # swap user a0 with the thread-specific trap-frame address
        csrrw a0, sscratch, a0

        sd ra, 40(a0)              # save the user registers
        ...
        sd t6, 280(a0)

        csrr t0, sscratch          # save the user a0
        sd t0, 112(a0)
        ...
```

The handout's listing of `userret` reaches the same final state in a slightly different
order (it puts the user's `a0` into `sscratch` and ends with `csrrw a0, sscratch, a0`).
In both, `sscratch` holds the trapframe address and every user register is restored
when `sret` executes. Our version also keeps the extra `sfence.vma` before `csrw satp`
that newer xv6 added.

### 4.6 Exiting and reaping a thread: `exit()`, `wait()`, `freeproc()`

`exit()` and `wait()` are unchanged. A thread exits like a process: it closes its file
descriptor copies, releases its `cwd`, wakes its parent and becomes a `ZOMBIE`. The
parent reaps it with an ordinary `wait()`, which calls `freeproc()`. That is where the
thread-specific teardown lives:

```c
static void
freeproc(struct proc *p)
{
  if(p->pagetable) {
    if(p->thread_id == 0)
      proc_freepagetable(p->pagetable, p->sz);    // process: free the address space
    else
      uvmunmap(p->pagetable,                      // thread: unmap only its trapframe
               TRAPFRAME - PGSIZE * p->thread_id,
               1, 0);
  }

  if(p->trapframe)
    kfree((void*)p->trapframe);                   // both: free the trapframe page
  p->trapframe = 0;

  p->pagetable = 0;
  p->sz = 0;
  p->pid = 0;
  p->thread_id = 0;
  ...
  p->state = UNUSED;
}
```

For a thread, `uvmunmap(..., do_free = 0)` removes the mapping without freeing the
physical page, which is then freed separately by `kfree(p->trapframe)`. The shared page
table, the trampoline mapping and all user memory are left alone. When the parent
itself is finally reaped, `proc_freepagetable()` frees the whole address space; this
only works because all of its threads have been reaped by then, otherwise `uvmfree()`
would find their trapframe mappings still present and panic (`freewalk: leaf`). That is
why the handout's assumption that the parent waits for its threads and exits last is a
real requirement of this design (§9).

### 4.7 A thread's life, end to end

1. The parent calls `clone(stack)`. `clone()` builds the PCB, maps the trapframe at
   `TRAPFRAME - PGSIZE*id`, copies the parent's registers with `a0 = 0` and
   `sp = stack`, and marks the thread `RUNNABLE`.
2. A CPU's scheduler switches to the thread's `context`, which starts in `forkret()`.
3. `forkret()` calls `usertrapret()`, which passes the thread's trapframe address to
   `userret`. `userret` stores it in `sscratch`, restores the registers, and `sret`s.
4. The thread resumes in user space right after the `ecall` in the `clone()` stub, with
   `clone()` returning 0, running on its own stack.
5. Each system call, timer interrupt or fault goes through `uservec`, which finds the
   thread's own trapframe through `sscratch`.
6. The thread calls `exit()` and becomes a `ZOMBIE`.
7. The parent's `wait()` returns the thread's PID; `freeproc()` unmaps and frees only
   the thread's trapframe, and the slot and thread ID become free for reuse.

---

## 5. Part 2: the user-level thread library

### 5.1 Interface: `user/thread.h`

```c
typedef struct lock_t {
  uint locked;      // 0 = free, 1 = held
} lock_t;

int thread_create(void *(start_routine)(void*), void *arg);

void lock_init(struct lock_t *lock);
void lock_acquire(struct lock_t *lock);
void lock_release(struct lock_t *lock);
```

The handout defines the lock as `struct lock_t`, but its test program declares
`lock_t lock;` without `struct`, so the header also `typedef`s the name; both spellings
work. Like `user/user.h`, the header expects `kernel/types.h` (for `uint`) to be
included first and does not include it itself, because `types.h` has no include guard.

The library is built into every user program by adding it to `ULIB` in the Makefile:

```make
ULIB = $U/ulib.o $U/usys.o $U/printf.o $U/umalloc.o $U/thread.o
```

### 5.2 `thread_create()`

```c
int
thread_create(void *(start_routine)(void*), void *arg)
{
  char *stack = malloc(PGSIZE);
  if(stack == 0)
    return -1;

  int pid = clone(stack + PGSIZE);
  if(pid < 0){
    free(stack);
    return -1;
  }

  if(pid == 0){
    // Child thread: now running on the new stack. Run the routine and
    // terminate; never return into thread_create's (parent's) frame.
    start_routine(arg);
    exit(0);
  }

  // Parent.
  return 0;
}
```

* **Stack direction.** RISC-V stacks grow downward, so the thread gets the *top* of the
  `PGSIZE` block, `stack + PGSIZE`. `malloc()` returns 16-byte-aligned memory and
  `PGSIZE` is a multiple of 16, so the initial `sp` meets the RISC-V ABI's 16-byte
  alignment.
* **Return values** follow the handout: 0 to the caller on success, -1 if either the
  allocation or `clone()` fails (the stack is freed in the second case).
* **The thread never returns from `thread_create()`.** After `clone()` returns 0, the
  thread is in the middle of `thread_create()` with a copy of the caller's registers
  but a *different, empty* stack. Its frame pointer `s0` still points into the
  caller's stack frame, which the caller is free to reuse as soon as it returns. So
  the thread must not read any local variable stored in that frame, and must not
  execute the function's epilogue (which would reload `ra` from the stack). It only
  calls `start_routine(arg)` and `exit(0)`.

  The compiled code confirms that `start_routine` and `arg` are kept in callee-saved
  registers `s2` and `s3`, which `clone()` copied, and never re-read from memory on
  the thread's path:

  ```
     c:  mv    s2,a0          # start_routine
     e:  mv    s3,a1          # arg
     ...                      # malloc, clone
    54:  mv    a0,s3          # thread: a0 = arg
    56:  jalr  s2             #         start_routine(arg)
    58:  li    a0,0
    5a:  ...   (call exit)    #         exit(0)
  ```

### 5.3 The spin lock

```c
void
lock_init(struct lock_t *lock)
{
  lock->locked = 0;
}

void
lock_acquire(struct lock_t *lock)
{
  while(__sync_lock_test_and_set(&lock->locked, 1) != 0)
    ;
  __sync_synchronize();
}

void
lock_release(struct lock_t *lock)
{
  __sync_synchronize();
  __sync_lock_release(&lock->locked);
}
```

This mirrors xv6's kernel spin lock (`kernel/spinlock.c`), minus the interrupt
handling, which user code cannot do.

* `__sync_lock_test_and_set` is GCC's atomic test-and-set: it writes 1 and returns the
  old value in one indivisible step, so exactly one thread can see the 0 → 1
  transition. It compiles to `amoswap.w.aq`.
* `__sync_synchronize()` is a full memory fence (`fence rw,rw`). In `lock_acquire()` it
  keeps the critical section's loads and stores from being performed before the lock is
  held; in `lock_release()` it makes them visible before the lock is seen as free. This
  matters on a multi-core machine like the 3-CPU QEMU setup the lab uses.
* `__sync_lock_release` stores 0 with release ordering; it compiles to a fence followed
  by an aligned word store, which is atomic on RISC-V.

Because a lock is just a word in shared memory, a `lock_t` in a global or heap variable
is visible to all threads of the process.

---

## 6. Build environment fixes (`9ab1e46`)

The original xv6 could not be built or booted on our development machine (Ubuntu,
`riscv64-linux-gnu-gcc` 15.2, QEMU 10.2). Two small changes fixed this without
affecting older toolchains:

1. **`-march=rv64gc -mabi=lp64d`.** This GCC targets the RVA23 profile by default and
   emits vector and Zcb instructions. QEMU's default CPU rejects them, so the kernel
   faulted on its first instructions in `entry.S` and printed nothing. The Makefile now
   adds the flags to both `CFLAGS` and `ASFLAGS` (the kernel's `.S` files are built
   with `ASFLAGS`), but only if the compiler accepts them:

   ```make
   XV6_MARCH := $(shell $(CC) -march=rv64gc -mabi=lp64d -E -x c /dev/null >/dev/null 2>&1 && echo -march=rv64gc -mabi=lp64d)
   CFLAGS += $(XV6_MARCH)
   ASFLAGS += $(XV6_MARCH)
   ```

2. **`user/usertests.c`.** `rwsbrk()` was declared without parameters but stored in a
   table of `void (*)(char *)`; GCC 15 treats the mismatch as an error. It is now
   `rwsbrk(char *s)`, like every other test.

---

## 7. Testing

All tests ran in QEMU with 3 CPUs (`make qemu`; the boot log shows `hart 1 starting`
and `hart 2 starting`).

### 7.1 The handout's frisbee test

`lab3_test N_PASSES N_THREADS` creates `N_THREADS` threads that pass a token around in
order; each pass happens inside the critical section protected by the spin lock.

`lab3_test 10 3`:

```
$ lab3_test 10 3
Round 1: thread 0 is passing the token to thread 1
Round 2: thread 1 is passing the token to thread 2
Round 3: thread 2 is passing the token to thread 0
Round 4: thread 0 is passing the token to thread 1
Round 5: thread 1 is passing the token to thread 2
Round 6: thread 2 is passing the token to thread 0
Round 7: thread 0 is passing the token to thread 1
Round 8: thread 1 is passing the token to thread 2
Round 9: thread 2 is passing the token to thread 0
Round 10: thread 0 is passing the token to thread 1
Frisbee simulation has finished, 10 rounds played in total
```

`lab3_test 21 20` (20 threads, the maximum):

```
$ lab3_test 21 20
Round 1: thread 0 is passing the token to thread 1
Round 2: thread 1 is passing the token to thread 2
Round 3: thread 2 is passing the token to thread 3
...
Round 19: thread 18 is passing the token to thread 19
Round 20: thread 19 is passing the token to thread 0
Round 21: thread 0 is passing the token to thread 1
Frisbee simulation has finished, 21 rounds played in total
```

| Command | Result |
|---|---|
| `lab3_test 10 3` | correct, 10 rounds in order |
| `lab3_test 21 20` (3 consecutive runs) | correct every time, token wraps from thread 19 to 0 |
| `lab3_test 6 4` (handout's example) | matches the handout's output (except the handout's extra "!", §10) |
| `lab3_test 1 1` | one thread passes to itself, 1 round |
| `lab3_test 0 5` | 0 rounds, all 5 threads exit, parent finishes |
| `lab3_test` | prints the usage message |

### 7.2 Additional tests of `clone()`

These were run from a scratch copy of the repository with an extra test program
(`clonecheck`, not committed). Each scenario that crashed before the fixes in §8 was run
in a fresh boot.

| Scenario | Checks | Result |
|---|---|---|
| `clone(0)` | sanity check | returns -1 |
| Thread writes to fd 1 | descriptors copied | output appears; `wait()` returns the thread's PID and exit status 7 |
| Thread reads its `sp` | runs on the given stack | `sp` equals the address passed to `clone()` |
| 25 × (clone, wait) | ID reuse, clean teardown | all succeed; ID 1 reused each time |
| 20 threads alive at once, each increments a shared counter | concurrent threads, distinct trapframes, shared memory | counter = 20 |
| 21 threads requested | 20-thread limit | 21st `clone()` returns -1, no crash |
| `fork()` while a thread is alive, then reap both | thread IDs survive `allocproc()` | both reaped, thread ran correctly |
| `clonetest` (in repo) | basic clone + shared memory | parent sees the child's write (42) |

### 7.3 Spin lock under contention

Also from the scratch copy (`lockstress`, not committed): 20 threads each perform
20,000 non-atomic read-modify-write increments of a shared counter on 3 CPUs.

| Run | Counter | Expected |
|---|---|---|
| without the lock | 358,380 | 400,000 (updates lost) |
| with the lock | 400,000 | 400,000 |
| with the lock | 400,000 | 400,000 |

The lost updates without the lock show that the threads really run in parallel on
different CPUs; the exact counts with the lock show that `lock_acquire()` and
`lock_release()` provide mutual exclusion across CPUs. The frisbee test alone would not
show this, because its threads mostly take turns.

### 7.4 Regression tests

`usertests -q` passes every test except `textwrite`, both on our code and on the
unmodified original xv6 built with the same toolchain. `textwrite` checks that writing
to address 0 (program text) kills the process, but this linker produces user programs
whose single segment is readable, writable and executable (`RWE`), so the write
succeeds. It is a toolchain issue unrelated to threads. (The Lab 2 branch fixed this
with a change to `user/user.ld`, which could be ported if a fully passing run is
wanted.)

---

## 8. Development history: problems found in the first version of Part 1

The first version of Part 1 (`5917d72`) passed `clonetest`, which creates one thread
and waits for it before doing anything else. Testing with more than one live thread
uncovered the following, all fixed in `eb63120`.

### 8.1 `allocproc()` reset the thread IDs of running threads (crash)

`allocproc()` had been changed to set `thread_id = 0` on every slot it scanned past,
not just on the slot it allocated:

```c
  for(p = proc; p < &proc[NPROC]; p++) {
    acquire(&p->lock);
    if(p->state == UNUSED) {
      goto found;
    } else {
      p->thread_id = 0;      // removed: clobbers live threads
      release(&p->lock);
    }
  }
```

Since `allocproc()` runs on every `fork()` (and, in that version, every `clone()`), any
live thread whose slot came earlier in the table lost its ID. Three failures followed:

1. **Second concurrent `clone()` → `panic: mappages: remap`.** Thread 1's ID was now 0,
   so the ID search handed out ID 1 again and tried to map a second trapframe at
   `TRAPFRAME - PGSIZE`.
2. **Wrong registers.** A thread with ID 0 returns to user space through the parent's
   trapframe address and resumes with the parent's registers.
3. **`fork()` with a live thread → `panic: freewalk: leaf`.** When the parent reaped the
   thread, `freeproc()` saw ID 0, treated it as a process, and tried to free the shared
   address space while the thread's trapframe was still mapped.

The original xv6 `allocproc()` never writes to slots it skips; removing the line
restored that. (The assignment under `found:` was kept.)

### 8.2 Threads had no open files

`clone()` did not copy `ofile[]`, so a thread's `printf()` wrote to a closed fd 1. In
`clonetest` the child's line "Child: clone returned 0" never appeared, and in
`lab3_test` every "Round …" line, all printed by threads, would have been lost. Fixed
by the `filedup` loop in §4.4.

### 8.3 A temporary page table in every `clone()`

`clone()` used `allocproc()`, which builds a full page table, and immediately freed it
with `proc_freepagetable()`. It worked, but contradicted the handout's "do not create a
separate page table for a child." Replaced by `allocproc_thread()` (§4.3), as the
handout's tips suggest.

### 8.4 Debug output

`clone()` printed a `clone: created child …` line for every thread, which would have
added 20 lines to the `lab3_test 21 20` output. Removed.

---

## 9. Assumptions and limitations

From the handout (relied on by the design):

* **Only the parent calls `clone()`.** A thread calling `clone()` is not rejected, but
  its children would have the thread as `parent`, so their IDs are counted separately
  from its siblings'. The first one would get ID 1 and its trapframe mapping would
  collide with thread 1's in the shared page table (`panic: mappages: remap`).
* **At most 20 threads at a time.** Enforced: the 21st `clone()` returns -1.
* **The parent waits for all its threads and exits last.** Required, not just assumed:
  reaping the parent frees the shared address space, which panics
  (`freewalk: leaf`) if any thread's trapframe is still mapped (§4.6).
* **Threads need not share file descriptors.** Each has its own copies (§4.4).

Our own limitations:

* **Thread stacks are never freed.** `thread_create()` returns 0 rather than the thread's
  PID, and the test reaps threads with a plain `wait()`, so nothing ties a stack to its
  thread. The memory is reclaimed when the process exits.
* **`sz` is a snapshot.** Each thread records the parent's `sz` at `clone()` time.
  Only the parent may grow memory (`sbrk`, and therefore `malloc` when it needs more
  space); a thread calling `sbrk` would start from its stale `sz` and try to map pages
  the parent may already have mapped (`panic: mappages: remap`). `malloc()` is also
  not thread-safe. Both hold in `lab3_test`, where only the
  parent allocates.
* **`exec()` or `kill()` of a process with live threads is not handled**, in line with
  the handout's assumptions.
* **Output from unsynchronized threads interleaves.** xv6's `printf()` writes one
  character at a time, so lines printed concurrently by two threads mix (originally
  `clonetest` printed "Child: clone returned 0" and "Parent: clone returned PID 4"
  at the same time, giving `CPhairlendt::  clcolnoen ...`). `clonetest` now prints the
  parent's lines only after `wait()` returns, and in `lab3_test` all printing happens
  under the lock.

---

## 10. Notes on the handout

| Handout | Issue | How we handled it |
|---|---|---|
| Defines `struct lock_t { uint locked; };` | The required, unmodified test declares `lock_t lock;`, which does not compile with only a `struct` tag. | `typedef struct lock_t {...} lock_t;` (§5.1) |
| Sample output ends with "…6 rounds played in total**!**" | The test's `printf` has no "!", so real output never matches exactly. | Test kept unmodified. |
| "Replace `kernel/trampoline.S` with the one provided" | Our trampoline is written independently; it behaves the same (§4.5). The listing's capitalized `Sret` assembles fine. | Kept ours; equivalent. |
| Tip: two `userret` calls, one for threads and one for `thread_id == 0` | One expression covers both, since `PGSIZE * 0 = 0`. | Single expression (§4.5). |
| Threads "do not need to share file descriptors" | Read literally, threads could have none, but the test needs threads to print. | Copies, as `fork()` makes (§4.4). |
| "Do not create a separate page table for a child", yet start from `fork()`/`allocproc()` | `allocproc()` builds a page table. | `allocproc_thread()` (§4.3). |

---

## 11. Mapping to the grading rubric

| Rubric item | Where |
|---|---|
| `clone()` implementation | §4.2–4.5; `kernel/proc.c` (`allocproc_thread`, `clone`), `kernel/sysproc.c` |
| Modifications to `wait()` | §4.6; `freeproc()` in `kernel/proc.c` (`wait()` itself unchanged) |
| Other related kernel changes | §4.1, §4.5; `kernel/proc.h`, `kernel/trap.c`, `kernel/trampoline.S`, syscall plumbing |
| `thread_create()` | §5.2; `user/thread.c` |
| Spin lock routines | §5.3; `user/thread.c`, `user/thread.h` |
| Writeup and demo | §7 for results; checklist below |

### Report and demo checklist

- [ ] Screenshot of `lab3_test 10 3`
- [ ] Screenshot of `lab3_test 21 20`
- [ ] Demo video: boot with `make qemu` showing `hart 1 starting` / `hart 2 starting`,
      then `lab3_test 10 3` and `lab3_test 21 20`
- [ ] Contributions of each member
- [ ] `make clean` before packaging the source
