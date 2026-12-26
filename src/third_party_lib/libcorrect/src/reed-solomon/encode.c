#include "correct/reed-solomon/encode.h"

ssize_t correct_reed_solomon_encode(correct_reed_solomon *rs, const uint8_t *msg, size_t msg_length, uint8_t *encoded) {
    if (msg_length > rs->message_length) {
        return -1;
    }

    size_t d = rs->min_distance;
    field_element_t parity[256];
    memset(parity, 0, d);

    if (d > 0) {
        const field_element_t *mul_table = rs->generator_mul_table;
        for (size_t i = 0; i < msg_length; i++) {
            field_element_t fb = msg[i] ^ parity[0];
            const field_element_t *row = mul_table + (size_t)fb * d;
            for (size_t k = 0; k + 1 < d; k++) {
                parity[k] = parity[k + 1] ^ row[k];
            }
            parity[d - 1] = row[d - 1];
        }
    }

    if (encoded != msg) {
        memmove(encoded, msg, msg_length);
    }
    memcpy(encoded + msg_length, parity, d);

    return rs->block_length;
}
