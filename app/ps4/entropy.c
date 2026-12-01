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
    // Mbed TLS can ask for 128 bytes. libSceRandom accepts up to 64 per call.
    const size_t max_request = 64;
    for (size_t offset = 0; offset < length;) {
        const size_t remaining = length - offset;
        const size_t chunk = remaining < max_request ? remaining : max_request;
        if (sceRandomGetRandomNumber(output + offset, chunk) != 0)
            return MBEDTLS_ERR_ENTROPY_SOURCE_FAILED;
        offset += chunk;
    }
    *written = length;
    return 0;
}
