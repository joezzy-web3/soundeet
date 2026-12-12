#include <stdio.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
extern char **environ;
typedef struct { char *argv[3]; pid_t pid; int restarts; } child_t;
static child_t kids[] = {
  {{"/tmp/alarm_core", NULL, NULL}},
  {{"/tmp/sensor", "1", NULL}},
  {{"/tmp/sensor", "2", NULL}},
};
#define N (int)(sizeof kids / sizeof kids[0])
static void start(child_t *k) {
  if (posix_spawn(&k->pid, k->argv[0], NULL, NULL, k->argv, environ) != 0) {
    perror("posix_spawn"); k->pid = -1; return;
  }
  printf("supervisor: started %s %s pid %d\n", k->argv[0],
         k->argv[1] ? k->argv[1] : "", k->pid);
}
int main(void) {
  setvbuf(stdout, NULL, _IOLBF, 0); /* line-buffered, so log files fill as it runs and a kill loses nothing */
  for (int i = 0; i < N; i++) start(&kids[i]);
  for (;;) {
    int st; pid_t p = wait(&st);
    if (p == -1) { sleep(1); continue; }
    for (int i = 0; i < N; i++) if (kids[i].pid == p) {
      kids[i].restarts++;
      printf("supervisor: %s died, restart #%d\n", kids[i].argv[0], kids[i].restarts);
      usleep(200000);
      start(&kids[i]);
    }
  }
}
