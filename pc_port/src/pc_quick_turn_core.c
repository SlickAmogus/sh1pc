/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "pc_quick_turn_core.h"

int PcQuickTurn_Input(int request, int pressed)
{
    if (pressed)
    {
        return PC_QT_PRESSED;
    }

    return (request == PC_QT_WAITING) ? PC_QT_CARRIED : PC_QT_NONE;
}

int PcQuickTurn_Take(int* request, int blending)
{
    if (*request == PC_QT_NONE)
    {
        return 0;
    }

    if (blending)
    {
        *request = PC_QT_WAITING;
        return 0;
    }

    *request = PC_QT_NONE;
    return 1;
}
