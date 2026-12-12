#include <stdio.h>
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <unistd.h>
#include <sys/neutrino.h>
#include <sys/dispatch.h>
#include "soundeet.h"
#define MAX_SENSORS 64
#define SETTLE_NS 5000000000LL /* suppression holds 5 s after cause */
#define STATE_FILE "/tmp/soundeet_state"
enum { NORMAL, ACTIVE_UNACK, ACTIVE_ACK, CLEARED_UNACK, SUPPRESSED };
static const char *sname[] = {"normal","ACTIVE-UNACK","active-acked","cleared-unack","suppressed"};
static uint32_t last_seq[MAX_SENSORS], epoch_of[MAX_SENSORS];
static int state[MAX_SENSORS], cause[MAX_SENSORS], first_out = -1;
static uint64_t since[MAX_SENSORS], last_high[MAX_SENSORS];
typedef struct {
  int state[MAX_SENSORS], first_out;
  uint64_t since[MAX_SENSORS], last_high[MAX_SENSORS];
  uint32_t last_seq[MAX_SENSORS], epoch_of[MAX_SENSORS];
} snap_t;
static void save(void) { /* write to .tmp then rename, so a crash never leaves half a file */
  snap_t s;
  memcpy(s.state, state, sizeof state); s.first_out = first_out;
  memcpy(s.since, since, sizeof since); memcpy(s.last_high, last_high, sizeof last_high);
  memcpy(s.last_seq, last_seq, sizeof last_seq); memcpy(s.epoch_of, epoch_of, sizeof epoch_of);
  int fd = open(STATE_FILE ".tmp", O_WRONLY | O_CREAT | O_TRUNC, 0644);
  if (fd < 0) return;
  int ok = write(fd, &s, sizeof s) == sizeof s;
  close(fd);
  if (ok) rename(STATE_FILE ".tmp", STATE_FILE);
}
static int load(void) {
  snap_t s; int fd = open(STATE_FILE, O_RDONLY);
  if (fd < 0) return -1;
  int ok = read(fd, &s, sizeof s) == sizeof s;
  close(fd);
  if (!ok) return -1;
  memcpy(state, s.state, sizeof state); first_out = s.first_out;
  memcpy(since, s.since, sizeof since); memcpy(last_high, s.last_high, sizeof last_high);
  memcpy(last_seq, s.last_seq, sizeof last_seq); memcpy(epoch_of, s.epoch_of, sizeof epoch_of);
  int n = 0; for (int i = 0; i < MAX_SENSORS; i++) if (state[i] != NORMAL) n++;
  return n;
}
static int any_left(void) {
  for (int i = 0; i < MAX_SENSORS; i++)
    if (state[i] != NORMAL && state[i] != SUPPRESSED) return 1;
  return 0;
}
static void show(void) {
  if (!any_left()) first_out = -1;
  printf("---- alarm list ----\n");
  for (int i = 0; i < MAX_SENSORS; i++) if (state[i] != NORMAL) {
    printf("sensor %2d  %-14s", i, sname[state[i]]);
    if (i == first_out) printf(" << FIRST-OUT");
    if (state[i] == SUPPRESSED) printf(" (cause: sensor %d)", cause[i]);
    printf("\n");
  }
  printf("--------------------\n");
}
static int masked(int s, uint64_t t) {
  int c = cause[s];
  return c >= 0 && last_high[c] && (int64_t)(t - last_high[c]) < SETTLE_NS;
}
static void on_value(sd_alarm_t *m) {
  int s = m->sensor, high = m->value >= SD_LIMIT, old = state[s];
  if (high) last_high[s] = m->t_ns;
  if (high && masked(s, m->t_ns)) { if (old == NORMAL) state[s] = SUPPRESSED; }
  else if (high && (old == NORMAL || old == CLEARED_UNACK || old == SUPPRESSED)) {
    state[s] = ACTIVE_UNACK; since[s] = m->t_ns;
    if (first_out == -1 || m->t_ns < since[first_out]) first_out = s;
  } else if (!high && old == ACTIVE_UNACK) state[s] = CLEARED_UNACK;
  else if (!high && (old == ACTIVE_ACK || old == SUPPRESSED)) state[s] = NORMAL;
  if (state[s] != old) {
    printf("sensor %d: %s -> %s\n", s, sname[old], sname[state[s]]);
    show();
  }
}
static void on_ack(int s) {
  for (int i = 0; i < MAX_SENSORS; i++) if (s == 0xFFFF || s == i) {
    int old = state[i];
    if (old == ACTIVE_UNACK) state[i] = ACTIVE_ACK;
    else if (old == CLEARED_UNACK) state[i] = NORMAL;
    if (state[i] != old) printf("operator ack sensor %d: %s -> %s\n", i, sname[old], sname[state[i]]);
  }
  show();
}
int main(void) {
  setvbuf(stdout, NULL, _IOLBF, 0); /* line-buffered, so log files fill as it runs and a kill loses nothing */
  for (int i = 0; i < MAX_SENSORS; i++) cause[i] = -1;
  cause[1] = 2; for (int i = 11; i <= 14; i++) cause[i] = 10; /* blackout: 11-14 follow bus 10 */
  int n = load();
  name_attach_t *a = name_attach(NULL, CORE_NAME, 0);
  if (!a) { perror("name_attach"); return 1; }
  printf("core pid %d ready\n", getpid());
  if (n >= 0) { printf("restored %d alarms from %s\n", n, STATE_FILE); show(); }
  for (;;) {
    union { uint16_t type; sd_alarm_t al; sd_opack_t op; } u;
    int rcvid = MsgReceive(a->chid, &u, sizeof u, NULL);
    if (rcvid <= 0) continue;
    if (u.type == _IO_CONNECT) { MsgReply(rcvid, EOK, NULL, 0); continue; }
    if (u.type == SD_OP_ACK) { on_ack(u.op.sensor); save(); MsgReply(rcvid, EOK, NULL, 0); continue; }
    if (u.type != SD_ALARM || u.al.sensor >= MAX_SENSORS) { MsgError(rcvid, ENOSYS); continue; }
    sd_alarm_t *m = &u.al;
    if (m->epoch != epoch_of[m->sensor]) { epoch_of[m->sensor] = m->epoch; last_seq[m->sensor] = 0; }
    sd_ack_t ack = { m->seq, m->seq <= last_seq[m->sensor] };
    if (!ack.dup) { last_seq[m->sensor] = m->seq; on_value(m); save(); }
    MsgReply(rcvid, EOK, &ack, sizeof ack);
  }
}
