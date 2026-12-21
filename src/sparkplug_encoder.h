#ifndef APP_SPARKPLUG_ENCODER_H
#define APP_SPARKPLUG_ENCODER_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

/* Encode a Sparkplug B NDATA payload. */
size_t sparkplug_encode(
    uint16_t register0,
    uint16_t register1,
    uint64_t timestamp_ms,
    uint8_t seq,
    uint8_t *buffer,
    size_t buffer_size);

/* Encode a Sparkplug B NBIRTH payload. */
size_t sparkplug_encode_nbirth(
    uint16_t register0,
    uint16_t register1,
    uint64_t timestamp_ms,
    uint64_t bd_seq,
    uint8_t *buffer,
    size_t buffer_size);

/* Encode a Sparkplug B NDEATH Last Will payload. */
size_t sparkplug_encode_ndeath(
    uint64_t bd_seq,
    uint8_t *buffer,
    size_t buffer_size);

/* Decode and validate a Sparkplug B Rebirth command. */
bool sparkplug_decode_rebirth(
    const uint8_t *buffer,
    size_t length);

#endif /* APP_SPARKPLUG_ENCODER_H */