#ifndef LEME_IIO_SCAN_H
#define LEME_IIO_SCAN_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct leme_iio_channel {
  bool big_endian;
  bool is_signed;
  uint32_t bits;
  uint32_t storage_bits;
  uint32_t shift;
  uint32_t index;
  size_t offset;
};

bool leme_iio_channel_parse(const char *type, struct leme_iio_channel *channel);
size_t leme_iio_scan_layout(struct leme_iio_channel *channels, size_t count);
bool leme_iio_scan_value(const struct leme_iio_channel *channel,
                         const uint8_t *record, size_t size, int64_t *value);

#endif
