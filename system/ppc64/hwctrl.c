// SPDX-License-Identifier: GPL-2.0
//
// PowerPC (ppc64le) miscellaneous hardware control.

#include "opal.h"

#include "hwctrl.h"

//------------------------------------------------------------------------------
// Public Functions
//------------------------------------------------------------------------------

void hwctrl_init(void)
{
    // Nothing to do: the firmware interface is set up by the startup code.
}

void reboot(void)
{
    opal_reboot();

    while (1);
}

void floppy_off()
{
    // No floppy on this architecture.
}

void cursor_off()
{
    // No text-mode cursor on this architecture.
}
