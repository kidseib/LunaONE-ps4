/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Force-included before every C and C++ translation unit of the PS4 build
 * (see cmake/PS4-openorbis.cmake). It corrects one ABI detail of the
 * OpenOrbis 0.5.4 libc that silently corrupts every stat() result.
 *
 * OpenOrbis declares mode_t as `unsigned int` (32 bit). The PS4 kernel is
 * FreeBSD 9 derived, and its struct stat stores a 16-bit st_mode followed by a
 * 16-bit st_nlink. libc's stat()/fstat() hand the kernel structure to the
 * caller without converting it, so with a 32-bit mode_t every member after
 * st_mode is read eight bytes late: st_size actually reads st_blocks and
 * st_uid reads st_gid.
 *
 * Declaring the narrow type before <bits/alltypes.h> is first included makes
 * the libc structure match the kernel field for field (120 bytes, st_mode at
 * offset 8, st_uid at 12, st_size at 72). The static_assert in app_paths.cpp
 * keeps it that way, and the console self-check compares a libc stat() with a
 * native sceKernelStat() so a regression is visible in one run.
 */
#ifndef LUNAONE_PS4_ABI_H
#define LUNAONE_PS4_ABI_H

#if defined(__ORBIS__)

#if !defined(__DEFINED_mode_t)
typedef unsigned short mode_t;
#define __DEFINED_mode_t 1
#endif

#endif /* __ORBIS__ */

#endif /* LUNAONE_PS4_ABI_H */
