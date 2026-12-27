// SPDX-License-Identifier: GPL-2.0
// Copyright (C) 2026 Sam Demeulemeester
//
// Force-included in the lite build: values the boot params can't hold, so that
// gcc drops the frame buffer and EFI system table code.

#include "bootparams.h"

#undef  VIDEO_TYPE_VLFB
#undef  VIDEO_TYPE_EFI
#define VIDEO_TYPE_VLFB         0x100
#define VIDEO_TYPE_EFI          0x100

#undef  EFI32_LOADER_SIGNATURE
#undef  EFI64_LOADER_SIGNATURE
#define EFI32_LOADER_SIGNATURE  (1ULL << 32)
#define EFI64_LOADER_SIGNATURE  (1ULL << 32)
