#include <stdio.h>
#include <errno.h>
#include <unistd.h>
#include <sys/neutrino.h>
#include <sys/dispatch.h>
#include "soundeet.h"
#define MAX_SENSORS 64
static uint32_t last_seq[MAX_SENSORS];
static uint32_t epoch_of[MAX_SENSORS];
int main(void) {
  name_attach_t *a = name_attach(NULL, CORE_NAME, 0);
  if (!a) { perror("name_attach"); return 1; }
  printf("core pid %d ready\n", getpid());
  for (;;) {
    sd_alarm_t m;
    int rcvid = MsgReceive(a->chid, &m, sizeof m, NULL);
    if (rcvid <= 0) continue;
    if (m.type == _IO_CONNECT) { MsgReply(rcvid, EOK, NULL, 0); continue; }
    if (m.type != SD_ALARM || m.sensor >= MAX_SENSORS) { MsgError(rcvid, ENOSYS); continue; }
    if (m.epoch != epoch_of[m.sensor]) { epoch_of[m.sensor] = m.epoch; last_seq[m.sensor] = 0; }
    sd_ack_t ack = { m.seq, m.seq <= last_seq[m.sensor] };
    if (!ack.dup) {
      last_seq[m.sensor] = m.seq;
      printf("ACCEPTED sensor %u seq %u value %d\n", m.sensor, m.seq, m.value);
    }
    MsgReply(rcvid, EOK, &ack, sizeof ack);
  }
}
