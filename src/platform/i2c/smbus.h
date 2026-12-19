#pragma once

#include <stdint.h>

static inline int32_t i2c_smbus_read_byte_data(int fd, uint8_t command) {
  (void)fd;
  (void)command;
  return -1;
}
