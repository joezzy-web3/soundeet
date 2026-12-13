#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <time.h>
#include <unistd.h>
#include <sys/neutrino.h>
#include <sys/dispatch.h>
#include "soundeet.h"
static uint64_t now_ns(void) {
  struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);
  return (uint64_t)ts.tv_sec * 1000000000ull + ts.tv_nsec;
}
int main(int c, char **v) {
  setvbuf(stdout, NULL, _IOLBF, 0); /* line-buffered, so log files fill as it runs and a kill loses nothing */
  uint16_t id = c > 1 ? atoi(v[1]) : 1;
  int coid = -1; uint32_t seq = 0, run = sd_run_id();
  for (;;) {
    ++seq;
    int high = ((seq + id * 3) / 15) % 2;
    sd_alarm_t m = { SD_ALARM, id, seq, now_ns(), high ? 80 : 20, run };
    sd_ack_t ack; int warned = 0;
    for (;;) { /* hold until the core confirms it has saved it */
      if (coid == -1 && (coid = name_open(CORE_NAME, 0)) == -1) {
        printf("sensor %u: core down, holding seq %u\n", id, seq);
        sleep(1); continue;
      }
      if (MsgSend(coid, &m, sizeof m, &ack, sizeof ack) == 0) break;
      if (errno == EIO) { /* core got it but could not save it: keep it, resend */
        if (!warned) printf("sensor %u: seq %u not saved by the core, holding and resending\n", id, seq);
        warned = 1;
      } else {
        printf("sensor %u: seq %u not delivered, resending\n", id, seq);
        name_close(coid); coid = -1;
      }
      usleep(200000);
    }
    sleep(1);
  }
}
