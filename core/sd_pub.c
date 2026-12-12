/* Dashboard publisher: asks the Alarm Core for its alarm list 4 times a second and
   prints it as one JSON line per poll on stdout. It only reads; it never changes an
   alarm. The dashboard bridge runs it over ssh and reads the lines.
   If the core does not answer (crashed, restarting), it prints {"core":false,...}.
   It exits when stdout goes away (the bridge stopped), so it never lingers. */
#include <stdio.h>
#include <errno.h>
#include <signal.h>
#include <time.h>
#include <unistd.h>
#include <sys/neutrino.h>
#include <sys/dispatch.h>
#include "soundeet.h"
#define POLL_US 250000
static uint64_t now_ms(void) {
  struct timespec t; clock_gettime(CLOCK_REALTIME, &t);
  return (uint64_t)t.tv_sec * 1000ULL + t.tv_nsec / 1000000;
}
int main(void) {
  signal(SIGPIPE, SIG_DFL);
  int coid = -1;
  uint64_t seq = 0;
  for (;;) {
    sd_list_t l; uint16_t req = SD_GET_LIST; int ok = 0;
    if (coid < 0) coid = name_open(CORE_NAME, 0);
    if (coid >= 0) {
      if (MsgSend(coid, &req, sizeof req, &l, sizeof l) != -1) ok = 1; /* core replies EOK */
      else { name_close(coid); coid = -1; }
    }
    seq++;
    int w;
    if (!ok) w = printf("{\"seq\":%llu,\"t\":%llu,\"core\":false}\n",
                        (unsigned long long)seq, (unsigned long long)now_ms());
    else {
      w = printf("{\"seq\":%llu,\"t\":%llu,\"core\":true,\"pid\":%u,\"saveOk\":%u,\"limit\":%d,\"rows\":[",
                 (unsigned long long)seq, (unsigned long long)now_ms(), l.pid, l.save_ok, l.limit);
      int first = 1;
      for (unsigned i = 0; i < l.n && i < SD_MAX_SENSORS; i++) {
        sd_row_t *r = &l.row[i];
        if (!r->state && !r->flags && r->cause < 0) continue; /* never seen, nothing to show */
        if (w >= 0) w = printf("%s[%u,%u,%u,%d,%d]", first ? "" : ",", i, r->state, r->flags, r->cause, r->value);
        first = 0;
      }
      if (w >= 0) w = printf("]}\n");
    }
    if (w < 0 || fflush(stdout) != 0) return 0; /* reader gone */
    usleep(POLL_US);
  }
}
