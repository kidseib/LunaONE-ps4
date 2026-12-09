/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once

#ifdef LUNAONE_PS4
#define MBEDTLS_NO_PLATFORM_ENTROPY
#define MBEDTLS_ENTROPY_HARDWARE_ALT
#endif

/* The PS4 serves malloc from a few hundred megabytes of flexible memory, and
 * libcurl allocates a TLS record buffer in each direction per connection.
 * Only the outgoing buffer is reduced: our own records can be small, but the
 * incoming one must stay at the 16 KiB default because Amazon's endpoints send
 * records larger than 4 KiB (measured: www.amazon.com returns a 7.6 KB record,
 * and a 4 KiB receive buffer fails the handshake with -0x7200, "An invalid SSL
 * record was received"; api.amazon.com happens to fit in one 827-byte record,
 * which is why the difference only shows on the second host).
 * app/ps4/build-https-deps.sh builds the Mbed TLS library with this same
 * header, so the library and its users agree. */
#if defined(__ORBIS__)
#define MBEDTLS_SSL_OUT_CONTENT_LEN 4096
#endif
#ifndef MBEDTLS_SSL_DTLS_SRTP
#define MBEDTLS_SSL_DTLS_SRTP
#endif
