/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PC_QUICK_TURN_CORE_H
#define PC_QUICK_TURN_CORE_H

/* The life of g_PcQuickTurnRequest between the bind and the native lower-body
 * machine.
 *
 * A press lasts one frame, so one that Harry's state ignores (the look-around
 * idle) cannot turn him on a later frame. The exception is a press during the
 * walk<->run blend: the blend holds the leg animation for about a tenth of a
 * second and cannot take the turn, so that press waits for the blend to end.
 * It waits only while the machine keeps asking for it: one frame without
 * PcQuickTurn_Take and it is gone like any other. */
enum { PC_QT_NONE, PC_QT_PRESSED, PC_QT_WAITING, PC_QT_CARRIED };

/* Once on every frame that allows actions, before the player update.
 * Returns the new request. */
int PcQuickTurn_Input(int request, int pressed);

/* The native machine, on every tick it could start a turn. Returns 1 when a
 * turn is due on this tick. */
int PcQuickTurn_Take(int* request, int blending);

#endif
