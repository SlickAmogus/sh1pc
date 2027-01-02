/* pc_quick_turn_test.c — the Quick Turn request between the bind and the
 * native lower-body machine. */
/* NDEBUG is set by the RelWithDebInfo build; this test IS its assertions. */
#undef NDEBUG
#include <assert.h>
#include <stdio.h>

#include "pc_quick_turn_core.h"

/* One frame as the game runs it: the bind is sampled, then the native machine
 * asks for a turn if it runs on this frame. Returns 1 when a turn starts. */
static int frame(int* request, int pressed, int machineRuns, int blending)
{
    *request = PcQuickTurn_Input(*request, pressed);
    return machineRuns ? PcQuickTurn_Take(request, blending) : 0;
}

static void test_press_turns_at_once(void)
{
    int rq = PC_QT_NONE;
    assert(frame(&rq, 1, 1, 0) == 1);
    assert(rq == PC_QT_NONE);
    assert(frame(&rq, 0, 1, 0) == 0);
}

static void test_no_press_no_turn(void)
{
    int rq = PC_QT_NONE;
    assert(frame(&rq, 0, 1, 0) == 0);
    assert(frame(&rq, 0, 1, 1) == 0);
    assert(frame(&rq, 0, 1, 0) == 0);
}

/* The reported bug: the press was cleared on the first blending frame and the
 * turn never came. */
static void test_press_in_blend_turns_when_it_ends(void)
{
    int rq = PC_QT_NONE;
    assert(frame(&rq, 1, 1, 1) == 0);
    assert(frame(&rq, 0, 1, 1) == 0);
    assert(frame(&rq, 0, 1, 1) == 0);
    assert(frame(&rq, 0, 1, 0) == 1);
    assert(frame(&rq, 0, 1, 0) == 0);
    assert(rq == PC_QT_NONE);
}

static void test_press_on_last_blend_frame(void)
{
    int rq = PC_QT_NONE;
    assert(frame(&rq, 1, 1, 1) == 0);
    assert(frame(&rq, 0, 1, 0) == 1);
    assert(frame(&rq, 0, 1, 0) == 0);
}

static void test_two_presses_in_blend_turn_once(void)
{
    int rq = PC_QT_NONE;
    assert(frame(&rq, 1, 1, 1) == 0);
    assert(frame(&rq, 1, 1, 1) == 0);
    assert(frame(&rq, 0, 1, 0) == 1);
    assert(frame(&rq, 0, 1, 0) == 0);
}

/* A state that does not reach the machine (the look-around idle) must not
 * leave a turn waiting for the next movement input. */
static void test_ignored_press_is_dropped(void)
{
    int rq = PC_QT_NONE;
    assert(frame(&rq, 1, 0, 0) == 0);
    assert(frame(&rq, 0, 1, 0) == 0);
    assert(rq == PC_QT_NONE);
}

/* A press waiting for the blend is dropped once the machine stops running (a
 * hit, a cutscene), so it cannot turn Harry when control comes back. */
static void test_waiting_press_is_dropped_when_machine_stops(void)
{
    int rq = PC_QT_NONE;
    assert(frame(&rq, 1, 1, 1) == 0);
    assert(frame(&rq, 0, 0, 1) == 0);
    assert(frame(&rq, 0, 1, 0) == 0);
    assert(rq == PC_QT_NONE);
}

int main(void)
{
    test_press_turns_at_once();
    test_no_press_no_turn();
    test_press_in_blend_turns_when_it_ends();
    test_press_on_last_blend_frame();
    test_two_presses_in_blend_turn_once();
    test_ignored_press_is_dropped();
    test_waiting_press_is_dropped_when_machine_stops();
    printf("pc_quick_turn_test: OK\n");
    return 0;
}
