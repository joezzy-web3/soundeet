#include <stdio.h>
#include <unistd.h>
#include <time.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <sys/neutrino.h>
#include <sys/dispatch.h>
#include "soundeet.h"
#define PORT 5005
static uint64_t now_ns(void) {
  struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t);
  return (uint64_t)t.tv_sec * 1000000000ULL + t.tv_nsec;
}
int main(void) {
  setvbuf(stdout, NULL, _IOLBF, 0); /* line-buffered, so log files fill as it runs and a kill loses nothing */
  int fd = socket(AF_INET, SOCK_DGRAM, 0);
  struct sockaddr_in a = {0};
  a.sin_family = AF_INET; a.sin_port = htons(PORT); a.sin_addr.s_addr = htonl(INADDR_ANY);
  if (bind(fd, (struct sockaddr *)&a, sizeof a) < 0) { perror("bind"); return 1; }
  uint32_t seq[64] = {0}, epoch = sd_run_id();
  int coid = -1;
  printf("udp_gw pid %d listening on UDP %d\n", getpid(), PORT);
  for (;;) {
    char buf[64]; int n = recv(fd, buf, sizeof buf - 1, 0);
    if (n <= 0) continue;
    buf[n] = 0;
    int s, v;
    if (sscanf(buf, "%d %d", &s, &v) != 2 || s < 0 || s >= 64) continue;
    sd_alarm_t m = { SD_ALARM, s, ++seq[s], now_ns(), v, epoch };
    sd_ack_t ack;
    for (;;) { /* hold and resend until the core acks */
      if (coid < 0) coid = name_open(CORE_NAME, 0);
      if (coid >= 0 && MsgSend(coid, &m, sizeof m, &ack, sizeof ack) == 0) break;
      if (coid >= 0) { name_close(coid); coid = -1; }
      usleep(200000);
    }
  }
}
