// SPDX-License-Identifier: GPL-2.0-only
#ifndef IPXE_PROFILE_H
#define IPXE_PROFILE_H
struct profiler {
    const char *name;
};
#define profile_start(profiler) do { (void)(profiler); } while (0)
#define profile_stop(profiler) do { (void)(profiler); } while (0)
#define profile_exclude(profiler) do { (void)(profiler); } while (0)
#endif
