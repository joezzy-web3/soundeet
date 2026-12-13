#include <stdio.h>
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <unistd.h>
#include <time.h>
#include <sys/syspage.h>
#include <sys/neutrino.h>
#include <sys/dispatch.h>
#include "soundeet.h"
#define MAX_SENSORS SD_MAX_SENSORS
#define SETTLE_NS 5000000000LL /* suppression holds 5 s after cause */
#define SILENT_NS 5000000000LL /* sensors report every 1 s; 5 s of nothing means it is not reporting */
#define TICK_PULSE (_PULSE_CODE_MINAVAIL + 1)
#define STATE_DIR "/tmp"
#define STATE_FILE STATE_DIR "/soundeet_state"
#define CAUSES_FILE "/tmp/soundeet_causes.conf" /* EFFECT CAUSE per line; see config/causes.conf */
/* UNVERIFIED*: was active before a reboot, no fresh reading since. A reboot is a gap in
   observation, not proof the condition is still there or has gone; the first fresh
   reading decides. The _ACK variant remembers the operator had already acknowledged. */
enum { NORMAL, ACTIVE_UNACK, ACTIVE_ACK, CLEARED_UNACK, SUPPRESSED, UNVERIFIED, UNVERIFIED_ACK };
static const char *sname[] = {"normal","ACTIVE-UNACK","active-acked","cleared-unack","suppressed",
                              "UNVERIFIED-UNACK","unverified-acked"};
static uint32_t last_seq[MAX_SENSORS], epoch_of[MAX_SENSORS];
static int state[MAX_SENSORS], cause[MAX_SENSORS];
/* First-out per incident. An incident is a cause sensor and its consequences from the
   cause table, keyed by the cause (its root); first_of[root] is the earliest alarm in it,
   or -1. So an unrelated earlier alarm no longer hides the root cause of a blackout. */
static int first_of[MAX_SENSORS];
static uint64_t since[MAX_SENSORS], last_high[MAX_SENSORS];
/* Silent sensors: once a sensor has reported it is known, and the core expects it to keep
   reporting. last_rx is the core's own clock at its last message (any message, resends
   too); silent[] is set when that is older than SILENT_NS. known[] is saved, so a sensor
   that dies while the core is down or across a reboot is still caught. */
static uint8_t known[MAX_SENSORS], silent[MAX_SENSORS];
static uint64_t last_rx[MAX_SENSORS];
/* Last reading per sensor, for the dashboard only. Not saved: after a restart a
   sensor shows no value until it reports again. */
static int32_t last_val[MAX_SENSORS];
static uint8_t has_val[MAX_SENSORS];
#define STATE_MAGIC 0x53445334u /* "SDS4": state file layout version */
typedef struct {
  uint32_t magic;
  uint64_t boot_time, mono_ns; /* which boot wrote it, and its monotonic time then */
  int state[MAX_SENSORS], first_of[MAX_SENSORS];
  uint64_t since[MAX_SENSORS], last_high[MAX_SENSORS];
  uint32_t last_seq[MAX_SENSORS], epoch_of[MAX_SENSORS];
  uint8_t known[MAX_SENSORS];
} snap_t;
static uint64_t boot_time(void) { return SYSPAGE_ENTRY(qtime)->boot_time; }
static uint64_t mono_ns(void) {
  struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t);
  return (uint64_t)t.tv_sec * 1000000000ULL + t.tv_nsec;
}
static int save_failed;
static int save(void) { /* 0 = durably saved, -1 = not */
  /* write .tmp, flush it to disk, then rename: a crash or power cut leaves
     either the old list or the new one, never half a file */
  snap_t s = { STATE_MAGIC, boot_time(), mono_ns() };
  memcpy(s.state, state, sizeof state); memcpy(s.first_of, first_of, sizeof first_of);
  memcpy(s.since, since, sizeof since); memcpy(s.last_high, last_high, sizeof last_high);
  memcpy(s.last_seq, last_seq, sizeof last_seq); memcpy(s.epoch_of, epoch_of, sizeof epoch_of);
  memcpy(s.known, known, sizeof known);
  const char *why = NULL;
  int fd = open(STATE_FILE ".tmp", O_WRONLY | O_CREAT | O_TRUNC, 0644);
  if (fd < 0) why = "open";
  else {
    if (write(fd, &s, sizeof s) != sizeof s) why = "write";
    else if (fsync(fd) != 0) why = "fsync";
    if (close(fd) != 0 && !why) why = "close";
    if (!why && rename(STATE_FILE ".tmp", STATE_FILE) != 0) why = "rename";
  }
  if (!why) { /* make the rename itself durable: sync the directory too */
    static int dir_sync_unsupported;
    int d = open(STATE_DIR, O_RDONLY);
    if (d < 0) why = "open dir";
    else {
      if (fsync(d) != 0) {
        if (errno == EINVAL || errno == ENOTSUP || errno == ENOSYS || errno == EBADF) {
          /* this filesystem cannot sync a directory: say so once, don't claim more */
          if (!dir_sync_unsupported)
            printf("note: %s cannot sync a directory (%s); the rename is only as durable as this filesystem makes it\n",
                   STATE_DIR, strerror(errno));
          dir_sync_unsupported = 1;
        } else why = "fsync dir";
      }
      close(d);
    }
  }
  if (why && !save_failed)
    printf("WARNING: alarm list NOT saved to %s (%s: %s); a restart would lose it\n",
           STATE_FILE, why, strerror(errno));
  else if (!why && save_failed) printf("alarm list saving works again\n");
  save_failed = why != NULL;
  return why ? -1 : 0;
}
static int load(void) {
  snap_t s; int fd = open(STATE_FILE, O_RDONLY);
  if (fd < 0) return -1;
  int ok = read(fd, &s, sizeof s) == sizeof s && s.magic == STATE_MAGIC;
  close(fd);
  if (!ok) { printf("ignoring %s: unreadable or old format\n", STATE_FILE); return -1; }
  memcpy(state, s.state, sizeof state); memcpy(first_of, s.first_of, sizeof first_of);
  memcpy(since, s.since, sizeof since); memcpy(last_high, s.last_high, sizeof last_high);
  memcpy(last_seq, s.last_seq, sizeof last_seq); memcpy(epoch_of, s.epoch_of, sizeof epoch_of);
  memcpy(known, s.known, sizeof known);
  /* After a reboot the monotonic clock restarts and senders get new run ids, so saved
     times and sequence numbers mean nothing: keep the alarms, drop the bookkeeping.
     A changed boot time or a clock that went backwards both mean a reboot. */
  if (s.boot_time != boot_time() || mono_ns() < s.mono_ns) {
    memset(since, 0, sizeof since); memset(last_high, 0, sizeof last_high);
    memset(last_seq, 0, sizeof last_seq); memset(epoch_of, 0, sizeof epoch_of);
    int u = 0;
    for (int i = 0; i < MAX_SENSORS; i++) {
      if (state[i] == ACTIVE_UNACK) { state[i] = UNVERIFIED; u++; }
      else if (state[i] == ACTIVE_ACK) { state[i] = UNVERIFIED_ACK; u++; }
    }
    printf("reboot since save (boot time %llu, now %llu): alarm times and sequence numbers reset,"
           " %d active alarms unverified until their sensors report\n",
           (unsigned long long)s.boot_time, (unsigned long long)boot_time(), u);
  }
  int n = 0; for (int i = 0; i < MAX_SENSORS; i++) if (state[i] != NORMAL) n++;
  return n;
}
/* The cause table comes from CAUSES_FILE. It is checked as a whole: one bad line and
   the core keeps its built-in table and says why, because a typo must never quietly
   turn suppression off (or on) for the wrong sensors. */
static void builtin_causes(int *c) {
  for (int i = 0; i < MAX_SENSORS; i++) c[i] = -1;
  c[1] = 2; for (int i = 11; i <= 14; i++) c[i] = 10; /* blackout: 11-14 follow bus 10 */
}
static void load_causes(void) {
  int c[MAX_SENSORS], links = 0, line = 0; char buf[256]; const char *why = NULL;
  for (int i = 0; i < MAX_SENSORS; i++) c[i] = -1;
  FILE *f = fopen(CAUSES_FILE, "r");
  if (!f) {
    builtin_causes(cause);
    printf("cause table: %s not found (%s); using the built-in table\n", CAUSES_FILE, strerror(errno));
    return;
  }
  while (!why && fgets(buf, sizeof buf, f)) {
    line++;
    char *h = strchr(buf, '#'); if (h) *h = 0;
    int e, k, used; char extra;
    if (sscanf(buf, " %c", &extra) != 1) continue;               /* blank or comment */
    if (sscanf(buf, "%d %d%n", &e, &k, &used) != 2 || sscanf(buf + used, " %c", &extra) == 1)
      why = "expected two sensor numbers: EFFECT CAUSE";
    else if (e < 0 || e >= MAX_SENSORS || k < 0 || k >= MAX_SENSORS) why = "sensor number outside 0-63";
    else if (e == k) why = "a sensor cannot cause itself";
    else if (c[e] >= 0) why = "this effect is already listed";
    else { c[e] = k; links++; }
  }
  fclose(f);
  for (int i = 0; !why && i < MAX_SENSORS; i++)
    if (c[i] >= 0 && c[c[i]] >= 0) { why = "a cause has a cause of its own (chains are not supported)"; line = 0; }
  if (why) {
    builtin_causes(cause);
    if (line) printf("cause table: %s line %d: %s; using the built-in table\n", CAUSES_FILE, line, why);
    else printf("cause table: %s: %s; using the built-in table\n", CAUSES_FILE, why);
    return;
  }
  memcpy(cause, c, sizeof c);
  printf("cause table: %d links from %s\n", links, CAUSES_FILE);
}
static int root(int s) { return cause[s] >= 0 ? cause[s] : s; }
static int has_members(int r) { /* only cause groups mark a first-out, not lone alarms */
  for (int i = 0; i < MAX_SENSORS; i++) if (cause[i] == r) return 1;
  return 0;
}
static int incident_open(int r) { /* anything in it still to show the operator */
  for (int i = 0; i < MAX_SENSORS; i++)
    if (root(i) == r && state[i] != NORMAL && state[i] != SUPPRESSED) return 1;
  return 0;
}
static void show(void) {
  for (int r = 0; r < MAX_SENSORS; r++) if (first_of[r] >= 0 && !incident_open(r)) first_of[r] = -1;
  printf("---- alarm list ----\n");
  for (int i = 0; i < MAX_SENSORS; i++) if (state[i] != NORMAL || silent[i]) {
    printf("sensor %2d  %-16s", i, sname[state[i]]);
    if (first_of[root(i)] == i && has_members(root(i))) printf(" << FIRST-OUT");
    if (state[i] == SUPPRESSED) printf(" (cause: sensor %d)", cause[i]);
    if (silent[i]) printf(" !! NOT REPORTING");
    printf("\n");
  }
  printf("--------------------\n");
}
static void get_list(sd_list_t *l) {
  memset(l, 0, sizeof *l);
  l->pid = getpid(); l->save_ok = !save_failed; l->limit = SD_LIMIT; l->n = MAX_SENSORS;
  for (int i = 0; i < MAX_SENSORS; i++) {
    sd_row_t *r = &l->row[i];
    int rt = root(i);
    r->state = state[i]; r->cause = cause[i]; r->value = last_val[i];
    r->flags = (first_of[rt] == i && has_members(rt) && incident_open(rt) ? SD_F_FIRSTOUT : 0)
             | (silent[i] ? SD_F_SILENT : 0) | (known[i] ? SD_F_KNOWN : 0)
             | (has_val[i] ? SD_F_VALUE : 0) | (has_val[i] && last_val[i] >= SD_LIMIT ? SD_F_HIGH : 0);
  }
}
static void check_silent(void) { /* runs every second */
  uint64_t now = mono_ns(); int changed = 0;
  for (int i = 0; i < MAX_SENSORS; i++)
    if (known[i] && !silent[i] && now - last_rx[i] > SILENT_NS) {
      silent[i] = 1; changed = 1;
      printf("sensor %d: NOT REPORTING (nothing for %llu s)\n", i,
             (unsigned long long)((now - last_rx[i]) / 1000000000ULL));
    }
  if (changed) show();
}
static int masked(int s, uint64_t t) {
  int c = cause[s];
  return c >= 0 && last_high[c] && (int64_t)(t - last_high[c]) < SETTLE_NS;
}
static void on_value(sd_alarm_t *m) {
  int s = m->sensor, high = m->value >= SD_LIMIT, old = state[s];
  if (high) last_high[s] = m->t_ns;
  if (old == UNVERIFIED || old == UNVERIFIED_ACK) { /* first reading after a reboot */
    if (high) {
      state[s] = old == UNVERIFIED ? ACTIVE_UNACK : ACTIVE_ACK; since[s] = m->t_ns;
      if (first_of[root(s)] < 0) first_of[root(s)] = s;
    } else state[s] = old == UNVERIFIED ? CLEARED_UNACK : NORMAL;
  }
  else if (high && masked(s, m->t_ns)) { if (old == NORMAL) state[s] = SUPPRESSED; }
  else if (high && (old == NORMAL || old == CLEARED_UNACK || old == SUPPRESSED)) {
    state[s] = ACTIVE_UNACK; since[s] = m->t_ns;
    int r = root(s), f = first_of[r];
    if (f < 0 || since[s] < since[f]) first_of[r] = s;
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
    else if (old == UNVERIFIED) state[i] = UNVERIFIED_ACK;
    else if (old == CLEARED_UNACK) state[i] = NORMAL;
    if (state[i] != old) printf("operator ack sensor %d: %s -> %s\n", i, sname[old], sname[state[i]]);
  }
  show();
}
int main(void) {
  setvbuf(stdout, NULL, _IOLBF, 0); /* line-buffered, so log files fill as it runs and a kill loses nothing */
  for (int i = 0; i < MAX_SENSORS; i++) first_of[i] = -1;
  load_causes();
  int n = load();
  name_attach_t *a = name_attach(NULL, CORE_NAME, 0);
  if (!a) { perror("name_attach"); return 1; }
  printf("core pid %d ready\n", getpid());
  if (n >= 0) { printf("restored %d alarms from %s\n", n, STATE_FILE); show(); }
  /* known sensors get SILENT_NS from now to report, then the 1 s tick checks them */
  for (int i = 0; i < MAX_SENSORS; i++) last_rx[i] = mono_ns();
  struct sigevent ev; timer_t tid;
  int self = ConnectAttach(0, 0, a->chid, _NTO_SIDE_CHANNEL, 0);
  SIGEV_PULSE_INIT(&ev, self, SIGEV_PULSE_PRIO_INHERIT, TICK_PULSE, 0);
  struct itimerspec it = { { 1, 0 }, { 1, 0 } };
  if (self == -1 || timer_create(CLOCK_MONOTONIC, &ev, &tid) == -1 || timer_settime(tid, 0, &it, NULL) == -1) {
    perror("silent-sensor timer"); return 1;
  }
  for (;;) {
    union { uint16_t type; struct _pulse pulse; sd_alarm_t al; sd_opack_t op; } u;
    int rcvid = MsgReceive(a->chid, &u, sizeof u, NULL);
    if (rcvid == 0) { if (u.pulse.code == TICK_PULSE) check_silent(); continue; }
    if (rcvid < 0) continue;
    if (u.type == _IO_CONNECT) { MsgReply(rcvid, EOK, NULL, 0); continue; }
    if (u.type == SD_GET_LIST) { sd_list_t l; get_list(&l); MsgReply(rcvid, EOK, &l, sizeof l); continue; }
    if (u.type == SD_OP_ACK) { /* the operator is told if the ack could not be saved */
      on_ack(u.op.sensor);
      if (save() != 0) MsgError(rcvid, EIO); else MsgReply(rcvid, EOK, NULL, 0);
      continue;
    }
    if (u.type != SD_ALARM || u.al.sensor >= MAX_SENSORS) { MsgError(rcvid, ENOSYS); continue; }
    sd_alarm_t *m = &u.al;
    int s = m->sensor, back = silent[s], before = state[s];
    last_rx[s] = mono_ns(); known[s] = 1; silent[s] = 0;
    if (back) printf("sensor %d: reporting again\n", s);
    if (m->epoch != epoch_of[m->sensor]) { epoch_of[m->sensor] = m->epoch; last_seq[m->sensor] = 0; }
    sd_ack_t ack = { m->seq, m->seq <= last_seq[m->sensor] };
    /* Apply first, so the engineer sees the alarm even if the disk is failing; but confirm
       only once it is durably saved. If saving fails the sender gets EIO, keeps the reading
       and resends; the resend is a duplicate for the alarm logic and just retries the save. */
    if (!ack.dup) { last_seq[m->sensor] = m->seq; last_val[s] = m->value; has_val[s] = 1; on_value(m); }
    if (back && state[s] == before) show(); /* on_value shows the list only on a state change */
    if ((!ack.dup || save_failed) && save() != 0) { MsgError(rcvid, EIO); continue; }
    MsgReply(rcvid, EOK, &ack, sizeof ack);
  }
}
