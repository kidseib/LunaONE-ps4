/* SPDX-License-Identifier: GPL-3.0-only */
#include <mbedtls/entropy.h>
#include "entropy_poll.h"

#include <stddef.h>

/* The OpenOrbis header only provides an untyped stub for this API.
 * The executable must load ORBIS_SYSMODULE_RANDOM before using TLS. */
extern int sceRandomGetRandomNumber(void *buffer, size_t size);

int mbedtls_hardware_poll(void *context, unsigned char *output, size_t length, size_t *written)
{
    (void)context;
    *written = 0;
    if (length && sceRandomGetRandomNumber(output, length) != 0)
        return MBEDTLS_ERR_ENTROPY_SOURCE_FAILED;
    *written = length;
    return 0;
}
