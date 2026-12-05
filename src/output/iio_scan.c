#include "output/iio_scan.h"

#include <string.h>

static bool leme_iio_scan_number(const char **cursor, uint32_t *value) {
  const char *text = *cursor;
  uint32_t parsed = 0;
  size_t digits = 0;

  while (text[digits] >= '0' && text[digits] <= '9') {
    if (digits >= 3) {
      return false;
    }
    parsed = parsed * 10u + (uint32_t)(text[digits] - '0');
    digits++;
  }
  if (digits == 0) {
    return false;
  }
  *cursor = text + digits;
  *value = parsed;
  return true;
}

bool leme_iio_channel_parse(const char *type,
                            struct leme_iio_channel *channel) {
  struct leme_iio_channel parsed = {0};
  const char *cursor = type;

  if (strncmp(cursor, "be:", 3) == 0) {
    parsed.big_endian = true;
  } else if (strncmp(cursor, "le:", 3) != 0) {
    return false;
  }
  cursor += 3;
  if (*cursor == 's') {
    parsed.is_signed = true;
  } else if (*cursor != 'u') {
    return false;
  }
  cursor++;
  if (!leme_iio_scan_number(&cursor, &parsed.bits) || *cursor != '/') {
    return false;
  }
  cursor++;
  if (!leme_iio_scan_number(&cursor, &parsed.storage_bits) ||
      strncmp(cursor, ">>", 2) != 0) {
    return false;
  }
  cursor += 2;
  if (!leme_iio_scan_number(&cursor, &parsed.shift)) {
    return false;
  }
  if (*cursor == '\n') {
    cursor++;
  }
  if (*cursor != '\0') {
    return false;
  }
  if (parsed.storage_bits != 8 && parsed.storage_bits != 16 &&
      parsed.storage_bits != 32 && parsed.storage_bits != 64) {
    return false;
  }
  if (parsed.bits == 0 || parsed.shift > parsed.storage_bits ||
      parsed.bits > parsed.storage_bits - parsed.shift ||
      (!parsed.is_signed && parsed.bits == 64)) {
    return false;
  }
  *channel = parsed;
  return true;
}

size_t leme_iio_scan_layout(struct leme_iio_channel *channels, size_t count) {
  size_t size = 0;
  size_t largest = 0;
  uint32_t last = 0;

  for (size_t placed = 0; placed < count; placed++) {
    struct leme_iio_channel *next = NULL;

    for (size_t index = 0; index < count; index++) {
      struct leme_iio_channel *channel = &channels[index];

      if (placed > 0 && channel->index <= last) {
        continue;
      }
      if (next == NULL || channel->index < next->index) {
        next = channel;
      }
    }
    if (next == NULL || next->storage_bits < 8) {
      return 0;
    }
    const size_t bytes = next->storage_bits / 8;

    size = (size + bytes - 1) / bytes * bytes;
    next->offset = size;
    size += bytes;
    if (bytes > largest) {
      largest = bytes;
    }
    last = next->index;
  }
  if (largest == 0) {
    return 0;
  }
  return (size + largest - 1) / largest * largest;
}

bool leme_iio_scan_value(const struct leme_iio_channel *channel,
                         const uint8_t *record, size_t size, int64_t *value) {
  const size_t bytes = channel->storage_bits / 8;
  uint64_t raw = 0;

  if (bytes == 0 || bytes > sizeof(raw) || channel->offset > size ||
      size - channel->offset < bytes) {
    return false;
  }
  if (channel->bits == 0 || channel->shift >= 64 ||
      channel->bits > 64 - channel->shift) {
    return false;
  }
  for (size_t index = 0; index < bytes; index++) {
    const size_t at = channel->big_endian ? index : bytes - 1 - index;

    raw = (raw << 8) | (uint64_t)record[channel->offset + at];
  }
  raw >>= channel->shift;
  if (channel->bits < 64) {
    raw &= (UINT64_C(1) << channel->bits) - 1;
    if (channel->is_signed && (raw >> (channel->bits - 1)) != 0) {
      raw |= ~UINT64_C(0) << channel->bits;
    }
  }
  memcpy(value, &raw, sizeof(raw));
  return true;
}
