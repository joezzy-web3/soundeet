#ifndef SOUNDEET_H
#define SOUNDEET_H
#include <stdint.h>
#include <sys/iomsg.h>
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
#endif
