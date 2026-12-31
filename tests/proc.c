#include "proc.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

extern char **environ;

// Signal handlers cannot receive a context pointer.
static volatile sig_atomic_t interrupted;
static Session *active;
static bool cleaning;

static void on_signal(int s) {
  (void)s;
  interrupted = 1;
}

// Runs on abort() from a stray assertion or fault. Only kill, waitpid,
// fork, exec and close are safe here, so rm removes the directory.
static void on_fatal(int s) {
  if (active) {
    for (size_t i = 0; i < active->count; i++)
      if (active->proc[i].pid > 0 && !active->proc[i].reaped)
        kill(-active->proc[i].pid, SIGKILL);
    for (size_t i = 0; i < active->count; i++)
      while (active->proc[i].pid > 0 && !active->proc[i].reaped &&
             waitpid(active->proc[i].pid, NULL, 0) < 0 && errno == EINTR)
        ;
    if (active->temp[0]) {
      pid_t pid = fork();
      if (!pid) {
        execl("/bin/rm", "rm", "-rf", "--", active->temp, (char *)NULL);
        _exit(127);
      }
      while (pid > 0 && waitpid(pid, NULL, 0) < 0 && errno == EINTR)
        ;
    }
  }
  signal(s, SIG_DFL);
  raise(s);
}

long long now_ms(void) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void sleep_ms(long long ms) {
  struct timespec ts = {ms / 1000, (ms % 1000) * 1000000};
  while (nanosleep(&ts, &ts) < 0 && errno == EINTR && !interrupted)
    ;
}

void session_init(Session *s, long long timeout_ms) {
  *s = (Session){.deadline = now_ms() + timeout_ms};
  active = s;
  atexit(proc_cleanup);
  struct sigaction sa = {.sa_handler = on_signal};
  sigemptyset(&sa.sa_mask);
  sigaction(SIGINT, &sa, NULL);
  sigaction(SIGTERM, &sa, NULL);
  sigaction(SIGHUP, &sa, NULL);
  sa.sa_handler = on_fatal;
  sa.sa_flags = SA_RESETHAND;
  sigaction(SIGABRT, &sa, NULL);
  sigaction(SIGSEGV, &sa, NULL);
  sigaction(SIGBUS, &sa, NULL);
  signal(SIGPIPE, SIG_IGN);
}

void session_temp(Session *s, const char *prefix) {
  snprintf(s->temp, sizeof s->temp, "%s/%s-XXXXXX", prefix, "ymtui-test");
  CHECK(mkdtemp(s->temp));
}

void session_fd(Session *s, int fd) {
  CHECK(fd >= 0 && s->fds < sizeof s->fd / sizeof *s->fd);
  fcntl(fd, F_SETFD, FD_CLOEXEC);
  s->fd[s->fds++] = fd;
}

void session_forget(Session *s, int fd) {
  for (size_t i = 0; i < s->fds; i++)
    if (s->fd[i] == fd) {
      s->fd[i] = s->fd[--s->fds];
      return;
    }
}

void session_close(Session *s, int fd) {
  if (fd < 0)
    return;
  session_forget(s, fd);
  close(fd);
}

static void nonblock(int fd) {
  CHECK(fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK) == 0);
}

static int open_pty(int *slave) {
  int master = posix_openpt(O_RDWR | O_NOCTTY);
  CHECK(master >= 0 && !grantpt(master) && !unlockpt(master));
  CHECK(fcntl(master, F_SETFD, FD_CLOEXEC) == 0);
  const char *name = ptsname(master);
  CHECK(name);
  *slave = open(name, O_RDWR | O_NOCTTY | O_CLOEXEC);
  CHECK(*slave >= 0);
  struct winsize ws = {.ws_row = 30, .ws_col = 100};
  ioctl(master, TIOCSWINSZ, &ws);
  nonblock(master);
  return master;
}

Proc *proc_spawn(Session *s, const char *name, char *const argv[],
                 char *const env[], bool pty) {
  CHECK(s->count < sizeof s->proc / sizeof *s->proc);
  Proc *p = &s->proc[s->count++];
  *p = (Proc){.name = name, .pid = -1, .out = -1, .err = -1, .pty = pty};
  int slave = -1, out[2] = {-1, -1}, err[2] = {-1, -1};
  if (pty)
    p->out = open_pty(&slave);
  else {
    CHECK(!pipe(out) && !pipe(err));
    for (int i = 0; i < 2; i++) {
      fcntl(out[i], F_SETFD, FD_CLOEXEC);
      fcntl(err[i], F_SETFD, FD_CLOEXEC);
    }
    p->out = out[0];
    p->err = err[0];
    nonblock(p->out);
    nonblock(p->err);
  }
  posix_spawn_file_actions_t fa;
  posix_spawnattr_t attr;
  CHECK(!posix_spawn_file_actions_init(&fa) && !posix_spawnattr_init(&attr));
  if (pty) {
    for (int i = 0; i < 3; i++)
      posix_spawn_file_actions_adddup2(&fa, slave, i);
    posix_spawn_file_actions_addclose(&fa, slave);
    posix_spawn_file_actions_addclose(&fa, p->out);
  } else {
    posix_spawn_file_actions_addopen(&fa, 0, "/dev/null", O_RDONLY, 0);
    posix_spawn_file_actions_adddup2(&fa, out[1], 1);
    posix_spawn_file_actions_adddup2(&fa, err[1], 2);
    posix_spawn_file_actions_addclose(&fa, out[1]);
    posix_spawn_file_actions_addclose(&fa, err[1]);
    posix_spawn_file_actions_addclose(&fa, out[0]);
    posix_spawn_file_actions_addclose(&fa, err[0]);
  }
  // Each child leads its own group so descendants die with it.
  posix_spawnattr_setflags(&attr, POSIX_SPAWN_SETPGROUP);
  posix_spawnattr_setpgroup(&attr, 0);
  int rc = posix_spawnp(&p->pid, argv[0], &fa, &attr, argv,
                        env ? env : environ);
  posix_spawn_file_actions_destroy(&fa);
  posix_spawnattr_destroy(&attr);
  if (slave >= 0)
    close(slave);
  if (out[1] >= 0)
    close(out[1]);
  if (err[1] >= 0)
    close(err[1]);
  if (rc) {
    p->pid = -1;
    fprintf(stderr, "cannot start %s: %s\n", name, strerror(rc));
    CHECK(!rc);
  }
  return p;
}

long long proc_until(const Session *s, long long timeout_ms) {
  long long until = now_ms() + timeout_ms;
  return until < s->deadline ? until : s->deadline;
}

long long proc_left(const Session *s, long long until) {
  if (until > s->deadline)
    until = s->deadline;
  long long left = until - now_ms();
  return left > 0 ? left : 0;
}

static void capture(Capture *c, const char *data, size_t n) {
  if (n > PROC_KEEP) {
    c->dropped += c->len + n - PROC_KEEP;
    data += n - PROC_KEEP;
    n = PROC_KEEP;
    c->len = 0;
  }
  if (c->len + n > PROC_KEEP) {
    size_t drop = c->len + n - PROC_KEEP;
    memmove(c->data, c->data + drop, c->len - drop);
    c->len -= drop;
    c->dropped += drop;
  }
  if (c->len + n + 1 > c->cap) {
    size_t cap = c->cap ? c->cap * 2 : 4096;
    while (cap < c->len + n + 1)
      cap *= 2;
    char *data_new = realloc(c->data, cap);
    CHECK(data_new);
    c->data = data_new;
    c->cap = cap;
  }
  memcpy(c->data + c->len, data, n);
  c->len += n;
  c->data[c->len] = 0;
}

// Drains one descriptor. Returns false once it reaches end of file.
static bool drain(int *fd, Capture *c, bool pty) {
  char buf[65536];
  for (;;) {
    ssize_t n = read(*fd, buf, sizeof buf);
    if (n > 0) {
      capture(c, buf, (size_t)n);
      continue;
    }
    if (n < 0 && errno == EINTR)
      continue;
    if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
      return true;
    // Linux reports EIO on a PTY master after the last slave closes.
    if (n < 0 && !(pty && errno == EIO))
      fprintf(stderr, "read: %s\n", strerror(errno));
    close(*fd);
    *fd = -1;
    return false;
  }
}

static void reap(Proc *p) {
  if (p->pid <= 0 || p->reaped)
    return;
  pid_t r;
  while ((r = waitpid(p->pid, &p->status, WNOHANG)) < 0 && errno == EINTR)
    ;
  if (r == p->pid || (r < 0 && errno == ECHILD))
    p->reaped = true;
}

bool proc_pump(Session *s, long long until) {
  struct pollfd fds[8];
  int *owner[8];
  Capture *caps[8];
  bool ptys[8];
  nfds_t n = 0;
  for (size_t i = 0; i < s->count; i++) {
    Proc *p = &s->proc[i];
    reap(p);
    if (p->out >= 0) {
      fds[n] = (struct pollfd){p->out, POLLIN, 0};
      owner[n] = &p->out;
      caps[n] = &p->output;
      ptys[n++] = p->pty;
    }
    if (p->err >= 0) {
      fds[n] = (struct pollfd){p->err, POLLIN, 0};
      owner[n] = &p->err;
      caps[n] = &p->errors;
      ptys[n++] = false;
    }
  }
  if (interrupted && !cleaning)
    proc_fail(__FILE__, __LINE__, "interrupted");
  long long left = proc_left(s, until);
  int ready = poll(fds, n, left > 100 ? 100 : (int)left);
  if (ready < 0 && errno != EINTR)
    CHECK(ready >= 0);
  for (nfds_t i = 0; ready > 0 && i < n; i++)
    if (fds[i].revents)
      drain(owner[i], caps[i], ptys[i]);
  for (size_t i = 0; i < s->count; i++)
    reap(&s->proc[i]);
  if (interrupted && !cleaning)
    proc_fail(__FILE__, __LINE__, "interrupted");
  return proc_left(s, until) > 0;
}

bool proc_wait(Session *s, Proc *p, long long until) {
  while (!p->reaped)
    if (!proc_pump(s, until))
      return false;
  // Collect what the child wrote just before exiting.
  for (int i = 0; i < 4; i++)
    proc_pump(s, now_ms());
  return true;
}

static bool group_alive(const Proc *p) {
  return p->pid > 0 && (!p->reaped || kill(-p->pid, 0) == 0);
}

void proc_stop(Session *s, Proc *p) {
  if (p->pid <= 0)
    return;
  reap(p);
  if (!group_alive(p))
    return;
  kill(-p->pid, SIGTERM);
  // The grace period runs past the overall deadline.
  long long saved = s->deadline, until = now_ms() + 3000;
  s->deadline = until;
  while (!p->reaped && now_ms() < until)
    proc_pump(s, until);
  s->deadline = saved;
  // Descendants may outlive their parent.
  if (group_alive(p) && (!p->reaped || kill(-p->pid, 0) == 0)) {
    if (!p->reaped)
      p->killed = true;
    kill(-p->pid, SIGKILL);
  }
  until = now_ms() + 3000;
  while (!p->reaped && now_ms() < until) {
    reap(p);
    sleep_ms(10);
  }
  reap(p);
}

static void dump_capture(const char *name, const char *stream,
                         const Capture *c) {
  if (!c->len)
    return;
  fprintf(stderr, "--- %s %s (%zu bytes",
          name, stream, c->len);
  if (c->dropped)
    fprintf(stderr, ", %zu earlier bytes dropped", c->dropped);
  fprintf(stderr, ") ---\n%.*s\n", (int)c->len, c->data);
}

void proc_dump(const Session *s) {
  for (size_t i = 0; i < s->count; i++) {
    const Proc *p = &s->proc[i];
    dump_capture(p->name, p->pty ? "terminal" : "stdout", &p->output);
    dump_capture(p->name, "stderr", &p->errors);
  }
}

static void remove_tree(const char *path) {
  DIR *d = opendir(path);
  if (!d) {
    unlink(path);
    return;
  }
  struct dirent *e;
  while ((e = readdir(d))) {
    if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, ".."))
      continue;
    char child[4096];
    struct stat st;
    if (snprintf(child, sizeof child, "%s/%s", path, e->d_name) >=
        (int)sizeof child)
      continue;
    if (!lstat(child, &st) && S_ISDIR(st.st_mode))
      remove_tree(child);
    else
      unlink(child);
  }
  closedir(d);
  rmdir(path);
}

static void session_remove_temp(Session *s) {
  if (s->temp[0])
    remove_tree(s->temp);
  s->temp[0] = 0;
}

void proc_cleanup(void) {
  Session *s = active;
  if (!s)
    return;
  active = NULL;
  cleaning = true;
  for (size_t i = s->count; i-- > 0;)
    proc_stop(s, &s->proc[i]);
  for (size_t i = 0; i < s->count; i++) {
    Proc *p = &s->proc[i];
    if (p->out >= 0)
      close(p->out);
    if (p->err >= 0)
      close(p->err);
    p->out = p->err = -1;
    free(p->output.data);
    free(p->errors.data);
    p->output.data = p->errors.data = NULL;
  }
  s->count = 0;
  while (s->fds)
    close(s->fd[--s->fds]);
  session_remove_temp(s);
}

void proc_fail(const char *file, int line, const char *expr) {
  bool timeout = active && now_ms() >= active->deadline;
  fprintf(stderr, "%s:%d: check failed: %s%s\n", file, line, expr,
          timeout ? " (overall timeout)" : "");
  cleaning = true;
  if (active) {
    for (size_t i = 0; i < active->count; i++)
      proc_pump(active, now_ms());
    proc_dump(active);
  }
  proc_cleanup();
  _exit(1);
}
