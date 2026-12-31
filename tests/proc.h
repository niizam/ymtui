#ifndef YMTUI_PROC_H
#define YMTUI_PROC_H
#include <stdbool.h>
#include <stddef.h>
#include <sys/types.h>

// Captured output keeps the newest PROC_KEEP bytes.
#define PROC_KEEP (256 * 1024)

typedef struct {
  char *data;
  size_t len, cap, dropped;
} Capture;

typedef struct {
  const char *name;
  pid_t pid;
  int out, err; // Pipes, or the PTY master in out.
  bool pty, reaped, killed;
  int status;
  Capture output, errors;
} Proc;

// Children, descriptors and the temporary directory are released by
// proc_cleanup, which runs at exit, after a failed check and on signals.
typedef struct {
  Proc proc[4];
  size_t count;
  int fd[8];
  size_t fds;
  char temp[256];
  long long deadline;
} Session;

long long now_ms(void);
void session_init(Session *, long long timeout_ms);
void session_temp(Session *, const char *prefix);
void session_fd(Session *, int fd);
void session_forget(Session *, int fd);
void session_close(Session *, int fd);
Proc *proc_spawn(Session *, const char *name, char *const argv[],
                 char *const env[], bool pty);
// Milliseconds left before the earlier of the operation and overall deadline.
long long proc_left(const Session *, long long until);
long long proc_until(const Session *, long long timeout_ms);
// Reads every ready descriptor without blocking. Returns false on timeout.
bool proc_pump(Session *, long long until);
bool proc_wait(Session *, Proc *, long long until);
void proc_stop(Session *, Proc *);
void proc_dump(const Session *);
void proc_cleanup(void);
void proc_fail(const char *file, int line, const char *expr);
#define CHECK(x)                                                               \
  do {                                                                         \
    if (!(x))                                                                  \
      proc_fail(__FILE__, __LINE__, #x);                                       \
  } while (0)
#endif
