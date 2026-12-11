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
  uint16_t id = c > 1 ? atoi(v[1]) : 1;
  int coid = -1; uint32_t seq = 0;
  for (;;) {
    sd_alarm_t m = { SD_ALARM, id, ++seq, now_ns(), (int)(seq * 10), (uint32_t)getpid() };
    m.epoch = (uint32_t)getpid();
    sd_ack_t ack;
    for (;;) { /* hold this alarm until the core confirms it */
      if (coid == -1 && (coid = name_open(CORE_NAME, 0)) == -1) {
        printf("sensor %u: core down, holding seq %u\n", id, seq);
        sleep(1); continue;
      }
      if (MsgSend(coid, &m, sizeof m, &ack, sizeof ack) == 0) break;
      printf("sensor %u: seq %u not delivered (%s), resending\n", id, seq, strerror(errno));
      name_close(coid); coid = -1;
    }
    printf("sensor %u: seq %u acked%s\n", id, ack.seq, ack.dup ? " (dup)" : "");
    sleep(1);
  }
}
