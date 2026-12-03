// SPDX-License-Identifier: GPL-3.0-only
//
// The self-check is one translation unit in two section files: the system
// probes (process, memory, filesystem, storage, TLS stack, curl) and the
// network probes (DNS, TCP, libcurl transfers, the native transport).
// Both are textually included here, in this order, and share the reporting
// helpers declared in the first section.
#include "selfcheck_system.inc"
#include "luna/amazon_auth.hpp"
#include "selfcheck_network.inc"
