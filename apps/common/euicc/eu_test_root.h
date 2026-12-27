/*
 * eUICC - the root of the test certificates of GSMA SGP.26 ("Test CI"), NIST
 * P-256: its subject key identifier.  Public, and trusted by nobody but test
 * equipment.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: Apache-2.0
 */
#ifndef EU_TEST_ROOT_H
#define EU_TEST_ROOT_H

#include <stdint.h>

static const uint8_t EU_TEST_ROOT[20] = {
    0xF5, 0x41, 0x72, 0xBD, 0xF9, 0x8A, 0x95, 0xD6, 0x5C, 0xBE,
    0xB8, 0x8A, 0x38, 0xA1, 0xC1, 0x1D, 0x80, 0x0A, 0x85, 0xC3};

#endif /* EU_TEST_ROOT_H */
