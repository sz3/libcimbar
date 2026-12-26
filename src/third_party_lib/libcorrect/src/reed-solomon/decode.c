#include "correct/reed-solomon/encode.h"

// calculate all syndromes of the received polynomial at the roots of the generator
// using Horner's rule directly on the big-endian encoded bytes (skipping any
// virtual zero padding on shortened blocks).
// returns true if syndromes are all zero
static bool reed_solomon_find_syndromes(const uint8_t *encoded, size_t encoded_length,
                                        const field_element_t *generator_root_mul,
                                        field_element_t *syndromes, size_t min_distance) {
    field_element_t nonzero = 0;
    size_t i = 0;
    for (; i + 8 <= min_distance; i += 8) {
        const field_element_t *m = generator_root_mul + i * 256;
        field_element_t s0 = 0, s1 = 0, s2 = 0, s3 = 0;
        field_element_t s4 = 0, s5 = 0, s6 = 0, s7 = 0;
        for (size_t j = 0; j < encoded_length; j++) {
            field_element_t e = encoded[j];
            s0 = m[s0] ^ e;
            s1 = m[256 + s1] ^ e;
            s2 = m[512 + s2] ^ e;
            s3 = m[768 + s3] ^ e;
            s4 = m[1024 + s4] ^ e;
            s5 = m[1280 + s5] ^ e;
            s6 = m[1536 + s6] ^ e;
            s7 = m[1792 + s7] ^ e;
        }
        syndromes[i + 0] = s0;
        syndromes[i + 1] = s1;
        syndromes[i + 2] = s2;
        syndromes[i + 3] = s3;
        syndromes[i + 4] = s4;
        syndromes[i + 5] = s5;
        syndromes[i + 6] = s6;
        syndromes[i + 7] = s7;
        nonzero |= s0 | s1 | s2 | s3 | s4 | s5 | s6 | s7;
    }
    for (; i < min_distance; i++) {
        const field_element_t *m = generator_root_mul + i * 256;
        field_element_t s0 = 0;
        for (size_t j = 0; j < encoded_length; j++) {
            s0 = m[s0] ^ encoded[j];
        }
        syndromes[i] = s0;
        nonzero |= s0;
    }
    return nonzero == 0;
}

// Berlekamp-Massey algorithm to find LFSR that describes syndromes
// returns number of errors and writes the error locator polynomial to rs->error_locator
static unsigned int reed_solomon_find_error_locator(correct_reed_solomon *rs, size_t num_erasures) {
    unsigned int numerrors = 0;

    memset(rs->error_locator.coeff, 0, (rs->min_distance + 1) * sizeof(field_element_t));

    // initialize to f(x) = 1
    rs->error_locator.coeff[0] = 1;
    rs->error_locator.order = 0;

    memcpy(rs->last_error_locator.coeff, rs->error_locator.coeff, (rs->min_distance + 1) * sizeof(field_element_t));
    rs->last_error_locator.order = rs->error_locator.order;

    field_element_t discrepancy;
    field_element_t last_discrepancy = 1;
    unsigned int delay_length = 1;

    for (unsigned int i = rs->error_locator.order; i < rs->min_distance - num_erasures; i++) {
        discrepancy = rs->syndromes[i];
        for (unsigned int j = 1; j <= numerrors; j++) {
            discrepancy = field_add(rs->field, discrepancy,
                                    field_mul(rs->field, rs->error_locator.coeff[j], rs->syndromes[i - j]));
        }

        if (!discrepancy) {
            // our existing LFSR describes the new syndrome as well
            // leave it as-is but update the number of delay elements
            //   so that if a discrepancy occurs later we can eliminate it
            delay_length++;
            continue;
        }

        if (2 * numerrors <= i) {
            // there's a discrepancy, but we still have room for more taps
            // lengthen LFSR by one tap and set weight to eliminate discrepancy

            // shift the last locator by the delay length, multiply by discrepancy,
            //   and divide by the last discrepancy
            // we move down because we're shifting up, and this prevents overwriting
            for (int j = rs->last_error_locator.order; j >= 0; j--) {
                // the bounds here will be ok since we have a headroom of numerrors
                rs->last_error_locator.coeff[j + delay_length] = field_div(
                    rs->field, field_mul(rs->field, rs->last_error_locator.coeff[j], discrepancy), last_discrepancy);
            }
            for (int j = delay_length - 1; j >= 0; j--) {
                rs->last_error_locator.coeff[j] = 0;
            }

            // locator = locator - last_locator
            // we will also update last_locator to be locator before this loop takes place
            field_element_t temp;
            for (int j = 0; j <= (rs->last_error_locator.order + delay_length); j++) {
                temp = rs->error_locator.coeff[j];
                rs->error_locator.coeff[j] =
                    field_add(rs->field, rs->error_locator.coeff[j], rs->last_error_locator.coeff[j]);
                rs->last_error_locator.coeff[j] = temp;
            }
            unsigned int temp_order = rs->error_locator.order;
            rs->error_locator.order = rs->last_error_locator.order + delay_length;
            rs->last_error_locator.order = temp_order;

            // now last_locator is locator before we started,
            //   and locator is (locator - (discrepancy/last_discrepancy) * x^(delay_length) * last_locator)

            numerrors = i + 1 - numerrors;
            last_discrepancy = discrepancy;
            delay_length = 1;
            continue;
        }

        // no more taps
        // unlike the previous case, we are preserving last locator,
        //    but we'll update locator as before
        // we're basically flattening the two loops from the previous case because
        //    we no longer need to update last_locator
        for (int j = rs->last_error_locator.order; j >= 0; j--) {
            rs->error_locator.coeff[j + delay_length] =
                field_add(rs->field, rs->error_locator.coeff[j + delay_length],
                          field_div(rs->field, field_mul(rs->field, rs->last_error_locator.coeff[j], discrepancy),
                                    last_discrepancy));
        }
        rs->error_locator.order = (rs->last_error_locator.order + delay_length > rs->error_locator.order)
                                      ? rs->last_error_locator.order + delay_length
                                      : rs->error_locator.order;
        delay_length++;
    }
    return rs->error_locator.order;
}

// find the roots of the error locator polynomial
// Chien search
static bool reed_solomon_factorize_error_locator(field_t field, unsigned int num_skip,
                                                 polynomial_t locator, field_element_t *roots) {
    unsigned int order = locator.order;
    if (order == 0) {
        return locator.coeff[0] != 0;
    }

    unsigned int root = num_skip;
    unsigned int target = order + num_skip;
    memset(roots + num_skip, 0, order * sizeof(field_element_t));

    unsigned int nnz = 0;
    field_logarithm_t deg[256];
    field_logarithm_t cur_exp[256];
    for (unsigned int k = 1; k <= order; k++) {
        field_element_t c = locator.coeff[k];
        if (c != 0) {
            field_logarithm_t lg = field.log[c];
            deg[nnz] = (field_logarithm_t)k;
            cur_exp[nnz] = (lg == 255) ? 0 : lg;
            nnz++;
        }
    }

    field_element_t c0 = locator.coeff[0];
    if (c0 == 0) {
        roots[root++] = 0;
        if (root == target) {
            return true;
        }
    }

    const field_element_t *exp_tbl = field.exp;
    unsigned int m = 0;
    for (; m + 4 <= 255; m += 4) {
        field_element_t a0 = c0, a1 = c0, a2 = c0, a3 = c0;
        for (unsigned int j = 0; j < nnz; j++) {
            unsigned int d = deg[j];
            unsigned int e = cur_exp[j];
            a0 ^= exp_tbl[e];
            e += d;
            if (e >= 255) e -= 255;
            a1 ^= exp_tbl[e];
            e += d;
            if (e >= 255) e -= 255;
            a2 ^= exp_tbl[e];
            e += d;
            if (e >= 255) e -= 255;
            a3 ^= exp_tbl[e];
            e += d;
            if (e >= 255) e -= 255;
            cur_exp[j] = (field_logarithm_t)e;
        }
        if (a0 == 0) {
            roots[root++] = exp_tbl[m];
            if (root == target) return true;
        }
        if (a1 == 0) {
            roots[root++] = exp_tbl[m + 1];
            if (root == target) return true;
        }
        if (a2 == 0) {
            roots[root++] = exp_tbl[m + 2];
            if (root == target) return true;
        }
        if (a3 == 0) {
            roots[root++] = exp_tbl[m + 3];
            if (root == target) return true;
        }
    }
    for (; m < 255; m++) {
        field_element_t acc = c0;
        for (unsigned int j = 0; j < nnz; j++) {
            unsigned int e = cur_exp[j];
            acc ^= exp_tbl[e];
            e += deg[j];
            if (e >= 255) e -= 255;
            cur_exp[j] = (field_logarithm_t)e;
        }
        if (acc == 0) {
            roots[root++] = exp_tbl[m];
            if (root == target) return true;
        }
    }
    return root == target;
}

// use error locator and syndromes to find the error evaluator polynomial
void reed_solomon_find_error_evaluator(field_t field, polynomial_t locator, polynomial_t syndromes,
                                       polynomial_t error_evaluator) {
    // the error evaluator, omega(x), is S(x)*Lamba(x) mod x^(2t)
    // where S(x) is a polynomial constructed from the syndromes
    //   S(1) + S(2)*x + ... + S(2t)*x(2t - 1)
    // and Lambda(x) is the error locator
    // the modulo is implicit here -- we have limited the max length of error_evaluator,
    //   which polynomial_mul will interpret to mean that it should not compute
    //   powers larger than that, which is the same as performing mod x^(2t)
    polynomial_mul(field, locator, syndromes, error_evaluator);
}

// use error locator, error roots and syndromes to find the error values
// that is, the elements in the finite field which can be added to the received
//   polynomial at the locations of the error roots in order to produce the
//   transmitted polynomial
// forney algorithm
void reed_solomon_find_error_values(correct_reed_solomon *rs) {
    // error value e(j) = -(X(j)^(1-c) * omega(X(j)^-1))/(lambda'(X(j)^-1))
    // where X(j)^-1 is a root of the error locator, omega(X) is the error evaluator,
    //   lambda'(X) is the first formal derivative of the error locator,
    //   and c is the first consecutive root of the generator used in encoding

    // first find omega(X), the error evaluator
    // we generate S(x), the polynomial constructed from the roots of the syndromes
    // this is *not* the polynomial constructed by expanding the products of roots
    // S(x) = S(1) + S(2)*x + ... + S(2t)*x(2t - 1)
    polynomial_t syndrome_poly;
    syndrome_poly.order = rs->min_distance - 1;
    syndrome_poly.coeff = rs->syndromes;
    memset(rs->error_evaluator.coeff, 0, (rs->error_evaluator.order + 1) * sizeof(field_element_t));
    reed_solomon_find_error_evaluator(rs->field, rs->error_locator, syndrome_poly, rs->error_evaluator);

    // now find lambda'(X)
    rs->error_locator_derivative.order = rs->error_locator.order - 1;
    polynomial_formal_derivative(rs->field, rs->error_locator, rs->error_locator_derivative);

    // calculate each e(j)
    for (unsigned int i = 0; i < rs->error_locator.order; i++) {
        if (rs->error_roots[i] == 0) {
            continue;
        }
        field_element_t val = field_div(
            rs->field, polynomial_eval_lut(rs->field, rs->error_evaluator, rs->element_exp[rs->error_roots[i]]),
            polynomial_eval_lut(rs->field, rs->error_locator_derivative, rs->element_exp[rs->error_roots[i]]));
        if (rs->first_consecutive_root != 1) {
            val = field_mul(rs->field, field_pow(rs->field, rs->error_roots[i], rs->first_consecutive_root - 1), val);
        }
        rs->error_vals[i] = val;
    }
}

static void reed_solomon_find_error_locations(const field_logarithm_t *root_to_location,
                                              const field_element_t *error_roots,
                                              field_logarithm_t *error_locations,
                                              unsigned int num_errors) {
    for (unsigned int i = 0; i < num_errors; i++) {
        if (error_roots[i] == 0) {
            continue;
        }
        error_locations[i] = root_to_location[error_roots[i]];
    }
}

// erasure method -- take given locations and convert to roots
// this is the inverse of reed_solomon_find_error_locations
static void reed_solomon_find_error_roots_from_locations(field_t field, field_logarithm_t generator_root_gap,
                                                         const field_logarithm_t *error_locations,
                                                         field_element_t *error_roots, unsigned int num_errors) {
    for (unsigned int i = 0; i < num_errors; i++) {
        field_element_t loc = field_pow(field, field.exp[error_locations[i]], generator_root_gap);
        // field_element_t loc = field.exp[error_locations[i]];
        error_roots[i] = field_div(field, 1, loc);
        // error_roots[i] = loc;
    }
}

// erasure method -- given the roots of the error locator, create the polynomial
static polynomial_t reed_solomon_find_error_locator_from_roots(field_t field, unsigned int num_errors,
                                                               field_element_t *error_roots,
                                                               polynomial_t error_locator,
                                                               polynomial_t *scratch) {
    // multiply out roots to build the error locator polynomial
    return polynomial_init_from_roots(field, num_errors, error_roots, error_locator, scratch);
}

// erasure method
static void reed_solomon_find_modified_syndromes(correct_reed_solomon *rs, field_element_t *syndromes, polynomial_t error_locator, field_element_t *modified_syndromes) {
    polynomial_t syndrome_poly;
    syndrome_poly.order = rs->min_distance - 1;
    syndrome_poly.coeff = syndromes;

    polynomial_t modified_syndrome_poly;
    modified_syndrome_poly.order = rs->min_distance - 1;
    modified_syndrome_poly.coeff = modified_syndromes;

    polynomial_mul(rs->field, error_locator, syndrome_poly, modified_syndrome_poly);
}

void correct_reed_solomon_decoder_create(correct_reed_solomon *rs) {
    rs->has_init_decode = true;
    rs->syndromes = calloc(rs->min_distance, sizeof(field_element_t));
    rs->syndrome_copy = calloc(rs->min_distance, sizeof(field_element_t));
    rs->modified_syndromes = calloc(2 * rs->min_distance, sizeof(field_element_t));
    rs->error_locator = polynomial_create(rs->min_distance);
    rs->erasure_locator = polynomial_create(rs->min_distance);
    rs->combined_locator = polynomial_create(rs->min_distance);
    rs->error_roots = calloc(2 * rs->min_distance, sizeof(field_element_t));
    rs->error_vals = malloc(rs->min_distance * sizeof(field_element_t));
    rs->error_locations = malloc(rs->min_distance * sizeof(field_logarithm_t));

    rs->last_error_locator = polynomial_create(rs->min_distance);
    rs->error_evaluator = polynomial_create(rs->min_distance - 1);
    rs->error_locator_derivative = polynomial_create(rs->min_distance - 1);

    // precompute multiplication table for each generator root (Horner syndrome evaluation)
    // total memory usage is min_distance * 256 bytes e.g. 32 * 256 = 8k
    rs->generator_root_mul = malloc(rs->min_distance * 256 * sizeof(field_element_t));
    for (unsigned int i = 0; i < rs->min_distance; i++) {
        field_element_t root = rs->generator_roots[i];
        field_element_t *row = rs->generator_root_mul + (size_t)i * 256;
        for (unsigned int x = 0; x < 256; x++) {
            row[x] = field_mul(rs->field, (field_element_t)x, root);
        }
    }

    // precompute O(1) root -> error location map
    memset(rs->root_to_location, 0, sizeof(rs->root_to_location));
    for (field_operation_t root = 1; root < 256; root++) {
        field_operation_t loc = field_div(rs->field, 1, (field_element_t)root);
        for (field_operation_t j = 0; j < 256; j++) {
            if (field_pow(rs->field, (field_element_t)j, rs->generator_root_gap) == loc) {
                rs->root_to_location[root] = rs->field.log[j];
                break;
            }
        }
    }

    // calculate and store the first min_distance powers of every element in the field
    // used during Forney error value calculation
    rs->element_exp = malloc(256 * sizeof(field_logarithm_t *));
    for (field_operation_t i = 0; i < 256; i++) {
        rs->element_exp[i] = malloc(rs->min_distance * sizeof(field_logarithm_t));
        polynomial_build_exp_lut(rs->field, i, rs->min_distance - 1, rs->element_exp[i]);
    }

    rs->init_from_roots_scratch[0] = polynomial_create(rs->min_distance);
    rs->init_from_roots_scratch[1] = polynomial_create(rs->min_distance);
}

static void reed_solomon_apply_corrections(const uint8_t *encoded, size_t encoded_length,
                                           size_t msg_length, uint8_t *msg,
                                           const field_logarithm_t *error_locations,
                                           const field_element_t *error_vals,
                                           unsigned int num_errors) {
    if (msg != encoded) {
        memmove(msg, encoded, msg_length);
    }
    for (unsigned int i = 0; i < num_errors; i++) {
        size_t loc = error_locations[i];
        if (loc < encoded_length) {
            size_t pos = encoded_length - 1 - loc;
            if (pos < msg_length) {
                msg[pos] ^= error_vals[i];
            }
        }
    }
}

ssize_t correct_reed_solomon_decode(correct_reed_solomon *rs, const uint8_t *encoded, size_t encoded_length,
                                    uint8_t *msg) {
    if (encoded_length > rs->block_length || encoded_length < rs->min_distance) {
        return -1;
    }

    // the message is the non-remainder part
    size_t msg_length = encoded_length - rs->min_distance;

    if (!rs->has_init_decode) {
        // initialize rs for decoding
        correct_reed_solomon_decoder_create(rs);
    }

    bool all_zero = reed_solomon_find_syndromes(encoded, encoded_length, rs->generator_root_mul,
                                                rs->syndromes, rs->min_distance);

    if (all_zero) {
        // syndromes were all zero, so there was no error in the message
        if (msg != encoded) {
            memmove(msg, encoded, msg_length);
        }
        return msg_length;
    }

    unsigned int order = reed_solomon_find_error_locator(rs, 0);
    rs->error_locator.order = order;

    if (!reed_solomon_factorize_error_locator(rs->field, 0, rs->error_locator, rs->error_roots)) {
        // roots couldn't be found, so there were too many errors to deal with
        // RS has failed for this message
        return -1;
    }

    reed_solomon_find_error_locations(rs->root_to_location, rs->error_roots, rs->error_locations,
                                      rs->error_locator.order);

    reed_solomon_find_error_values(rs);

    reed_solomon_apply_corrections(encoded, encoded_length, msg_length, msg,
                                   rs->error_locations, rs->error_vals, rs->error_locator.order);

    return msg_length;
}

ssize_t correct_reed_solomon_decode_with_erasures(correct_reed_solomon *rs, const uint8_t *encoded,
                                                  size_t encoded_length, const uint8_t *erasure_locations,
                                                  size_t erasure_length, uint8_t *msg) {
    if (!erasure_length) {
        return correct_reed_solomon_decode(rs, encoded, encoded_length, msg);
    }

    if (encoded_length > rs->block_length || encoded_length < rs->min_distance) {
        return -1;
    }

    if (erasure_length > rs->min_distance) {
        return -1;
    }

    // the message is the non-remainder part
    size_t msg_length = encoded_length - rs->min_distance;
    size_t pad_length = rs->block_length - encoded_length;

    if (!rs->has_init_decode) {
        // initialize rs for decoding
        correct_reed_solomon_decoder_create(rs);
    }

    bool all_zero = reed_solomon_find_syndromes(encoded, encoded_length, rs->generator_root_mul,
                                                rs->syndromes, rs->min_distance);

    if (all_zero) {
        // syndromes were all zero, so there was no error in the message
        if (msg != encoded) {
            memmove(msg, encoded, msg_length);
        }
        return msg_length;
    }

    for (unsigned int i = 0; i < erasure_length; i++) {
        // remap the coordinates of the erasures
        rs->error_locations[i] = (field_logarithm_t)(rs->block_length - (erasure_locations[i] + pad_length + 1));
    }

    reed_solomon_find_error_roots_from_locations(rs->field, rs->generator_root_gap, rs->error_locations,
                                                 rs->error_roots, (unsigned int)erasure_length);

    rs->erasure_locator =
        reed_solomon_find_error_locator_from_roots(rs->field, (unsigned int)erasure_length, rs->error_roots, rs->erasure_locator, rs->init_from_roots_scratch);

    reed_solomon_find_modified_syndromes(rs, rs->syndromes, rs->erasure_locator, rs->modified_syndromes);

    memcpy(rs->syndrome_copy, rs->syndromes, rs->min_distance * sizeof(field_element_t));

    for (unsigned int i = (unsigned int)erasure_length; i < rs->min_distance; i++) {
        rs->syndromes[i - erasure_length] = rs->modified_syndromes[i];
    }

    unsigned int order = reed_solomon_find_error_locator(rs, erasure_length);
    rs->error_locator.order = order;

    if (!reed_solomon_factorize_error_locator(rs->field, (unsigned int)erasure_length, rs->error_locator, rs->error_roots)) {
        // roots couldn't be found, so there were too many errors to deal with
        // RS has failed for this message
        return -1;
    }

    rs->combined_locator.order = rs->error_locator.order + (unsigned int)erasure_length;
    polynomial_mul(rs->field, rs->erasure_locator, rs->error_locator, rs->combined_locator);
    polynomial_t placeholder_poly = rs->error_locator;
    rs->error_locator = rs->combined_locator;

    reed_solomon_find_error_locations(rs->root_to_location, rs->error_roots, rs->error_locations,
                                      rs->error_locator.order);

    memcpy(rs->syndromes, rs->syndrome_copy, rs->min_distance * sizeof(field_element_t));

    reed_solomon_find_error_values(rs);

    reed_solomon_apply_corrections(encoded, encoded_length, msg_length, msg,
                                   rs->error_locations, rs->error_vals, rs->error_locator.order);

    rs->error_locator = placeholder_poly;

    return msg_length;
}
