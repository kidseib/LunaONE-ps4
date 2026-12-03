// SPDX-License-Identifier: GPL-3.0-only
//
// The self-check is one translation unit in two section files: the system
// probes (process, memory, filesystem, storage, TLS stack, curl) and the
// network probes (DNS, TCP, libcurl transfers, the native transport).
// Both are textually included here, in this order, and share the reporting
// helpers declared in the first section.
//
// The two sections declare their contents inside lunaone::ps4's anonymous
// namespace, so every include they need belongs above the first section:
// a header included between them would nest its own namespaces there and
// shadow the global ones the probes use.
#include "luna/amazon_auth.hpp"
#include "luna/device_code_pacing.hpp"

#include "selfcheck_system.inc"
#include "selfcheck_network.inc"
