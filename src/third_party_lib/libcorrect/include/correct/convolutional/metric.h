#include "correct/convolutional.h"

// measure the hamming distance of two bit strings
// implemented as population count of x XOR y
static inline distance_t metric_distance(unsigned int x, unsigned int y) {
    return popcount(x ^ y);
}

static inline distance_t metric_soft_distance_linear(unsigned int hard_x, const uint8_t *soft_y, size_t len) {
    distance_t dist = 0;
    for (unsigned int i = 0; i < len; i++) {
        dist += (hard_x & 1) ? (soft_max - soft_y[i]) : soft_y[i];
        hard_x >>= 1;
    }
    return dist;
}

static inline void metric_fill_soft_distances_linear(const uint8_t *soft_y, size_t rate,
                                                     distance_t *distances) {
    distances[0] = 0;
    for (size_t k = 0; k < rate; k++) {
        distance_t a = soft_y[k];
        distance_t b = soft_max - a;
        size_t stride = (size_t)1 << k;
        for (size_t j = 0; j < stride; j++) {
            distance_t base_d = distances[j];
            distances[j] = base_d + a;
            distances[j + stride] = base_d + b;
        }
    }
}

distance_t metric_soft_distance_quadratic(unsigned int hard_x, const uint8_t *soft_y, size_t len);
