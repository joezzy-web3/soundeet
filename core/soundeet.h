#ifndef SOUNDEET_H
#define SOUNDEET_H
#include <stdint.h>
#include <time.h>
#include <unistd.h>
#include <sys/iomsg.h>
#include <sys/neutrino.h>
#define CORE_NAME "soundeet_core"
#define SD_ALARM  (_IO_MAX + 1)
#define SD_OP_ACK (_IO_MAX + 2)
#define SD_LIMIT 50
typedef struct {
  uint16_t type;   /* SD_ALARM */
  uint16_t sensor; /* sensor id */
  uint32_t seq;    /* per-sensor number */
  uint64_t t_ns;   /* time detected */
  int32_t value;   /* reading */
  uint32_t epoch;  /* sensor run id */
} sd_alarm_t;
typedef struct { uint32_t seq; uint8_t dup; } sd_ack_t;
typedef struct { uint16_t type; uint16_t sensor; } sd_opack_t; /* 0xFFFF = all */
/* Run id for one start of a sender. Not its pid: pids repeat (above all after a
   reboot), and a repeated run id makes the core drop fresh readings as duplicates.
   /dev/urandom returns zeros on the target, so mix clock, cycle counter and pid. */
static inline uint32_t sd_run_id(void) {
  struct timespec t; clock_gettime(CLOCK_REALTIME, &t);
  uint64_t x = (uint64_t)t.tv_sec * 1000000000ULL + t.tv_nsec;
  x ^= ClockCycles() * 0x9E3779B97F4A7C15ULL ^ (uint64_t)getpid() << 40;
  x ^= x >> 33; x *= 0xFF51AFD7ED558CCDULL; x ^= x >> 33;
  uint32_t r = (uint32_t)(x ^ x >> 32);
  return r ? r : 1;
}
#endif
