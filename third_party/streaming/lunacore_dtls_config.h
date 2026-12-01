// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#ifdef __ORBIS__
// Only the outgoing TLS record size is reduced. libcurl writes small requests,
// so a 4 KiB send buffer is always enough.
//
// The incoming size must stay at the 16 KiB default: with a 4 KiB receive
// buffer, www.amazon.com fails the handshake with
//   -0x7200 - SSL - An invalid SSL record was received
// because the server sends a 7.6 KB record. tests/tls_config_test.cmake keeps
// this from being reintroduced.
#define MBEDTLS_SSL_OUT_CONTENT_LEN 4096
#endif
