# SPDX-License-Identifier: GPL-3.0-only
# Regression guard for the alpha 6 TLS record change.
#
# Reducing MBEDTLS_SSL_IN_CONTENT_LEN breaks Amazon's endpoints: with a 4 KiB
# receive buffer, www.amazon.com fails the handshake with
#   -0x7200 - SSL - An invalid SSL record was received
# because the server sends a 7.6 KB record. Only the outgoing buffer may be
# reduced, and only because our own requests are small.
if(NOT DEFINED CONFIG)
    message(FATAL_ERROR "CONFIG must point at lunacore_dtls_config.h")
endif()
if(NOT EXISTS "${CONFIG}")
    message(FATAL_ERROR "TLS configuration not found: ${CONFIG}")
endif()

file(READ "${CONFIG}" contents)

if(contents MATCHES "define[ \t]+MBEDTLS_SSL_IN_CONTENT_LEN")
    message(FATAL_ERROR
        "lunacore_dtls_config.h must not reduce MBEDTLS_SSL_IN_CONTENT_LEN: "
        "Amazon endpoints send TLS records larger than 4 KiB")
endif()

if(NOT contents MATCHES "define[ \t]+MBEDTLS_SSL_OUT_CONTENT_LEN[ \t\n]+4096")
    message(FATAL_ERROR
        "lunacore_dtls_config.h should keep MBEDTLS_SSL_OUT_CONTENT_LEN at 4096")
endif()
