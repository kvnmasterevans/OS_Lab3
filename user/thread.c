#include "kernel/types.h"
#include "kernel/riscv.h"
#include "user/user.h"
#include "user/thread.h"

// Create a child thread that runs start_routine(arg).
// Allocates a PGSIZE user stack and calls clone() with the stack's top
// address, since the RISC-V stack grows downward.
// Returns 0 to the caller on success, -1 on failure.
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

void
lock_init(struct lock_t *lock)
{
  lock->locked = 0;
}

// Spin until the lock is acquired, using the atomic test-and-set
// (RISC-V amoswap.w.aq), as in kernel/spinlock.c.
void
lock_acquire(struct lock_t *lock)
{
  while(__sync_lock_test_and_set(&lock->locked, 1) != 0)
    ;

  // Keep the critical section's memory accesses after the acquire.
  __sync_synchronize();
}

void
lock_release(struct lock_t *lock)
{
  // Make the critical section's stores visible before releasing.
  __sync_synchronize();

  // Set locked = 0 with release semantics (compiles to a fence
  // followed by an aligned word store, which is atomic on RISC-V).
  __sync_lock_release(&lock->locked);
}
