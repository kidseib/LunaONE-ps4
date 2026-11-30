/* SPDX-License-Identifier: GPL-3.0-only */
#include <stddef.h>
#include <orbis/Net.h>

#include <arpa/inet.h>
#include <netdb.h>
#include <stdlib.h>
#include <string.h>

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
