#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <errno.h>
#include <unistd.h>
#include <sys/neutrino.h>
#include <sys/dispatch.h>
#include <sys/iomsg.h>
#define NAME "soundeet_gate"
typedef struct { uint16_t type; uint16_t sub; int seq; } gate_msg_t;

static int server(void) {
  name_attach_t *a = name_attach(NULL, NAME, 0);
  if (!a) { perror("name_attach"); return 1; }
  printf("server pid %d ready\n", getpid());
  for (;;) {
    gate_msg_t m;
    int rcvid = MsgReceive(a->chid, &m, sizeof m, NULL);
    if (rcvid <= 0) continue;
    if (m.type == _IO_CONNECT) { MsgReply(rcvid, EOK, NULL, 0); continue; }
    if (m.type > _IO_BASE && m.type <= _IO_MAX) { MsgError(rcvid, ENOSYS); continue; }
    printf("server got alarm %d\n", m.seq);
    MsgReply(rcvid, EOK, &m.seq, sizeof m.seq);
  }
}

static int client(void) {
  int coid = -1, seq = 0;
  for (;;) {
    if (coid == -1) {
      coid = name_open(NAME, 0);
      if (coid == -1) { printf("client: server down, retrying\n"); sleep(1); continue; }
    }
    gate_msg_t m = {1, 0, ++seq};
    int ack;
    if (MsgSend(coid, &m, sizeof m, &ack, sizeof ack) == -1) {
      printf("client: alarm %d failed (%s), still alive\n", seq, strerror(errno));
      name_close(coid); coid = -1; continue;
    }
    printf("client: alarm %d acked\n", ack);
    sleep(1);
  }
}

int main(int c, char **v) {
  return (c > 1 && !strcmp(v[1], "server")) ? server() : client();
}
