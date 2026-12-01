// User-level thread library built on the clone() system call.
//
// Include after "kernel/types.h" (for uint), like user/user.h.

typedef struct lock_t {
  uint locked;      // 0 = free, 1 = held
} lock_t;

// Create a thread that runs start_routine(arg) on a new PGSIZE stack.
// Returns 0 in the caller on success, -1 on failure.
int thread_create(void *(start_routine)(void*), void *arg);

// Spin lock built on an atomic test-and-set.
void lock_init(struct lock_t *lock);
void lock_acquire(struct lock_t *lock);
void lock_release(struct lock_t *lock);
