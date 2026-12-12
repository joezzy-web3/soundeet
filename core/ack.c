#include <stdio.h>
#include <stdlib.h>
#include <sys/neutrino.h>
#include <sys/dispatch.h>
#include "soundeet.h"
int main(int c, char **v) {
  setvbuf(stdout, NULL, _IOLBF, 0); /* line-buffered, so log files fill as it runs and a kill loses nothing */
  sd_opack_t m = { SD_OP_ACK, c > 1 ? (uint16_t)atoi(v[1]) : 0xFFFF };
  int coid = name_open(CORE_NAME, 0);
  if (coid == -1) { perror("core"); return 1; }
  if (MsgSend(coid, &m, sizeof m, NULL, 0) == -1) { perror("ack"); return 1; }
  printf("ack sent\n");
  return 0;
}
