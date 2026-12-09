/* SPDX-License-Identifier: GPL-3.0-only */
#include <stddef.h>
#include <orbis/Net.h>

#include <arpa/inet.h>
#include <errno.h>
#include <netdb.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <time.h>

struct Result {
    struct addrinfo info;
    struct sockaddr_in address;
};

static int resolve_ipv4(const char *name, struct in_addr *address)
{
    if (inet_pton(AF_INET, name, address) == 1) return 0;
    const int pool = sceNetPoolCreate("luna-dns", 32 * 1024, 0);
    if (pool < 0) return EAI_AGAIN;
    const int resolver = sceNetResolverCreate("luna-dns", pool, 0);
    int status = EAI_AGAIN;
    if (resolver >= 0) {
        OrbisNetInAddr result = {0};
        if (sceNetResolverStartNtoa(resolver, name, &result, 4000000, 1, 0) >= 0) {
            address->s_addr = result.s_addr;
            status = 0;
        }
        sceNetResolverDestroy(resolver);
    }
    sceNetPoolDestroy(pool);
    return status;
}

int getaddrinfo(const char *node, const char *service, const struct addrinfo *hints,
                struct addrinfo **result)
{
    *result = NULL;
    const int family = hints ? hints->ai_family : AF_UNSPEC;
    const int flags = hints ? hints->ai_flags : 0;
    if (family != AF_UNSPEC && family != AF_INET) return EAI_FAMILY;
    if (!node && !service) return EAI_NONAME;

    unsigned long port = 0;
    if (service) {
        char *end = NULL;
        port = strtoul(service, &end, 10);
        if (!*service || strspn(service, "0123456789") != strlen(service) || *end || port > 65535)
            return EAI_SERVICE;
    }

    struct in_addr address;
    if (!node)
        address.s_addr = htonl(flags & AI_PASSIVE ? INADDR_ANY : INADDR_LOOPBACK);
    else if (inet_pton(AF_INET, node, &address) != 1) {
        if ((flags & AI_NUMERICHOST) || strchr(node, ':')) return EAI_NONAME;
        if (strcmp(node, "localhost") == 0)
            address.s_addr = htonl(INADDR_LOOPBACK);
        else {
            const int status = resolve_ipv4(node, &address);
            if (status) return status;
        }
    }

    struct Result *entry = calloc(1, sizeof(*entry));
    if (!entry) return EAI_MEMORY;
    entry->address.sin_len = sizeof(entry->address);
    entry->address.sin_family = AF_INET;
    entry->address.sin_port = htons((unsigned short)port);
    entry->address.sin_addr = address;
    entry->info.ai_family = AF_INET;
    entry->info.ai_socktype = hints && hints->ai_socktype ? hints->ai_socktype : SOCK_STREAM;
    entry->info.ai_protocol = hints ? hints->ai_protocol : 0;
    entry->info.ai_addrlen = sizeof(entry->address);
    entry->info.ai_addr = (struct sockaddr *)&entry->address;
    *result = &entry->info;
    return 0;
}

void freeaddrinfo(struct addrinfo *info)
{
    while (info) {
        struct addrinfo *next = info->ai_next;
        free(info);
        info = next;
    }
}

// PS4 worker threads get an explicit stack. Orbis' default pthread stack is
// small, and the WebRTC, decode and audio workers hold the largest frames;
// PSBox (RafaelNGP/psbox-cloud-gaming, GPL-3.0-or-later) records 1 MB as the
// size that works there. The toolchain links this file with
// -Wl,--wrap=pthread_create, so every thread created without its own attribute
// set -- including the ones inside libpeer and FFmpeg -- starts with this
// stack. A caller that sets its own attribute keeps it.
extern int __real_pthread_create(pthread_t*, const pthread_attr_t*,
                                 void* (*)(void*), void*);

int __wrap_pthread_create(pthread_t* thread, const pthread_attr_t* attr,
                          void* (*routine)(void*), void* arg)
{
    pthread_attr_t custom;
    int made = 0;
    if (!attr && pthread_attr_init(&custom) == 0)
    {
        if (pthread_attr_setstacksize(&custom, (size_t)(1024 * 1024)) == 0)
        {
            attr = &custom;
            made = 1;
        }
    }
    const int result = __real_pthread_create(thread, attr, routine, arg);
    if (made)
        pthread_attr_destroy(&custom);
    return result;
}

/*
 * Alpha 11 hardware evidence: a native HTTPS request whose journal timestamps
 * span 75.0 s reported elapsed_ms=11, and a 207 s device-code wait never reached
 * a 60 s std::chrono::steady_clock deadline. Both are CLOCK_MONOTONIC: it does
 * not advance with real time on this firmware (a failed clock_gettime leaves the
 * caller's timespec untouched, which is why the values are small but not zero).
 *
 * Every deadline that still names std::chrono::steady_clock - region latency,
 * UI animation, third-party code - reaches the kernel through this symbol, so it
 * is repaired once here instead of at every call site. CLOCK_REALTIME is the
 * clock the journal's own timestamps prove, and the result is clamped so a step
 * backwards cannot make a timeout wait forever. A forward step can only make a
 * deadline expire earlier.
 *
 * LunaONE's own streaming and HTTP deadlines use core/platform_clock.hpp, which
 * applies the same rule explicitly; this wrapper is the safety net for the rest.
 * Linked with --wrap=clock_gettime (cmake/PS4-openorbis.cmake).
 */
extern int __real_clock_gettime(clockid_t clock_id, struct timespec *value);

/* The whole monotonic family is suspect on this firmware, not just
 * CLOCK_MONOTONIC: libcurl picks CLOCK_MONOTONIC, but pthread timeouts and
 * third-party code can ask for the raw or precise variant. All of them are
 * served from the wall clock that the journal's own timestamps prove. */
static int is_monotonic_clock(clockid_t clock_id)
{
    if (clock_id == CLOCK_MONOTONIC) return 1;
#ifdef CLOCK_MONOTONIC_RAW
    if (clock_id == CLOCK_MONOTONIC_RAW) return 1;
#endif
#ifdef CLOCK_MONOTONIC_PRECISE
    if (clock_id == CLOCK_MONOTONIC_PRECISE) return 1;
#endif
#ifdef CLOCK_MONOTONIC_FAST
    if (clock_id == CLOCK_MONOTONIC_FAST) return 1;
#endif
#ifdef CLOCK_UPTIME
    if (clock_id == CLOCK_UPTIME) return 1;
#endif
#ifdef CLOCK_UPTIME_PRECISE
    if (clock_id == CLOCK_UPTIME_PRECISE) return 1;
#endif
    return 0;
}

int __wrap_clock_gettime(clockid_t clock_id, struct timespec *value)
{
    if (!value) {
        errno = EINVAL;
        return -1;
    }
    if (!is_monotonic_clock(clock_id))
        return __real_clock_gettime(clock_id, value);

    struct timespec wall;
    if (__real_clock_gettime(CLOCK_REALTIME, &wall) != 0)
        return -1; /* errno was set by the real call */

    long long now = (long long)wall.tv_sec * 1000000000LL + wall.tv_nsec;
    static long long last = 0;
    long long previous;
    do {
        previous = last;
        if (now < previous) now = previous;
    } while (!__atomic_compare_exchange_n(&last, &previous, now, 0,
                                          __ATOMIC_RELAXED, __ATOMIC_RELAXED));

    value->tv_sec = (time_t)(now / 1000000000LL);
    value->tv_nsec = (long)(now % 1000000000LL);
    return 0;
}
