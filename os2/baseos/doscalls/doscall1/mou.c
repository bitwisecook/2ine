/* Public domain. No rights reserved. Wholly AI-authored. */
/* Mou*: the text-session mouse, read from the host terminal's mouse reports.
   A session whose input or output is not a terminal has no mouse: MouOpen
   then reports that no device is present, as OS/2 does without a mouse driver.
   The terminal draws its own pointer, so the pointer-drawing entries have
   nothing to do. */

#include "os2/baseos/doscalls/internal.h"
#include "os2/include/bsesub.h"
#include "host/terminal.h"
#include "host/clock.h"

enum
{
    /* The one handle MouOpen issues. */
    MOUSE_HANDLE = 1,
    /* Every event MouSetEventMask can select. */
    EVENT_MASK_ALL = MOUSE_MOTION | MOUSE_MOTION_WITH_BN1_DOWN | MOUSE_BN1_DOWN |
                     MOUSE_MOTION_WITH_BN2_DOWN | MOUSE_BN2_DOWN | MOUSE_MOTION_WITH_BN3_DOWN |
                     MOUSE_BN3_DOWN,
    /* The buttons of the device the terminal stands for. */
    BUTTON_COUNT = 3
};

static int mouse_open;
static USHORT event_mask = EVENT_MASK_ALL;
static PTRLOC pointer;

static int valid(HMOU hmou)
{
    return mouse_open && hmou == MOUSE_HANDLE;
}

/* Movement with no button down needs the terminal's all-motion reports. */
static void report_events(void)
{
    lx_host_terminal_mouse(event_mask & MOUSE_MOTION ? LX_TERMINAL_MOUSE_MOTION
                                                     : LX_TERMINAL_MOUSE_BUTTONS);
}

APIRET16 MouOpen(PSZ pszDvrName, PHMOU phmou)
{
    TRACE_NATIVE("MouOpen(%p, %p)", pszDvrName, phmou);
    if (!phmou)
        return ERROR_MOUSE_INV_PARMS;
    if (!lx_host_terminal_mouse(LX_TERMINAL_MOUSE_BUTTONS))
        return ERROR_MOUSE_NO_DEVICE;
    mouse_open = 1;
    event_mask = EVENT_MASK_ALL;
    report_events();
    *phmou = MOUSE_HANDLE;
    return NO_ERROR;
}

APIRET16 MouClose(HMOU hmou)
{
    TRACE_NATIVE("MouClose(%u)", hmou);
    if (!valid(hmou))
        return ERROR_MOUSE_INV_HANDLE;
    mouse_open = 0;
    lx_host_terminal_mouse(LX_TERMINAL_MOUSE_OFF);
    lx_host_terminal_flush_mouse();
    return NO_ERROR;
}

APIRET16 MouFlushQue(HMOU hmou)
{
    TRACE_NATIVE("MouFlushQue(%u)", hmou);
    if (!valid(hmou))
        return ERROR_MOUSE_INV_HANDLE;
    lx_host_terminal_flush_mouse();
    return NO_ERROR;
}

APIRET16 MouGetNumQueEl(PMOUQUEINFO qmouqi, HMOU hmou)
{
    TRACE_NATIVE("MouGetNumQueEl(%p, %u)", qmouqi, hmou);
    if (!valid(hmou))
        return ERROR_MOUSE_INV_HANDLE;
    if (!qmouqi)
        return ERROR_MOUSE_INV_PARMS;
    int capacity = 0;
    qmouqi->cEvents = (USHORT)lx_host_terminal_mouse_pending(&capacity);
    qmouqi->cmaxEvents = (USHORT)capacity;
    return NO_ERROR;
}

APIRET16 MouSetEventMask(PUSHORT pfsEvents, HMOU hmou)
{
    TRACE_NATIVE("MouSetEventMask(%p, %u)", pfsEvents, hmou);
    if (!valid(hmou))
        return ERROR_MOUSE_INV_HANDLE;
    if (!pfsEvents || (*pfsEvents & ~EVENT_MASK_ALL))
        return ERROR_MOUSE_INV_PARMS;
    event_mask = *pfsEvents;
    report_events();
    return NO_ERROR;
}

/* The terminal reports whole character cells; there is no finer motion to scale. */
APIRET16 MouSetScaleFact(PSCALEFACT pmouscf, HMOU hmou)
{
    TRACE_NATIVE("MouSetScaleFact(%p, %u)", pmouscf, hmou);
    if (!valid(hmou))
        return ERROR_MOUSE_INV_HANDLE;
    return pmouscf ? NO_ERROR : ERROR_MOUSE_INV_PARMS;
}

APIRET16 MouRemovePtr(PNOPTRRECT pmourtRect, HMOU hmou)
{
    TRACE_NATIVE("MouRemovePtr(%p, %u)", pmourtRect, hmou);
    if (!valid(hmou))
        return ERROR_MOUSE_INV_HANDLE;
    return pmourtRect ? NO_ERROR : ERROR_MOUSE_INV_PARMS;
}

APIRET16 MouGetPtrPos(PPTRLOC pmouLoc, HMOU hmou)
{
    TRACE_NATIVE("MouGetPtrPos(%p, %u)", pmouLoc, hmou);
    if (!valid(hmou))
        return ERROR_MOUSE_INV_HANDLE;
    if (!pmouLoc)
        return ERROR_MOUSE_INV_PARMS;
    *pmouLoc = pointer;
    return NO_ERROR;
}

/* The event word for a terminal event: each button down reports as pressed or,
   when the pointer moved, as moved while down. */
static USHORT event_flags(const LxTerminalMouse *event)
{
    static const struct
    {
        unsigned button;
        USHORT down, moved;
    } buttons[BUTTON_COUNT] = {
        {LX_TERMINAL_BUTTON_LEFT, MOUSE_BN1_DOWN, MOUSE_MOTION_WITH_BN1_DOWN},
        {LX_TERMINAL_BUTTON_RIGHT, MOUSE_BN2_DOWN, MOUSE_MOTION_WITH_BN2_DOWN},
        {LX_TERMINAL_BUTTON_MIDDLE, MOUSE_BN3_DOWN, MOUSE_MOTION_WITH_BN3_DOWN},
    };
    USHORT flags = 0;
    for (int i = 0; i < BUTTON_COUNT; i++)
        if (event->buttons & buttons[i].button)
            flags |= event->moved ? buttons[i].moved : buttons[i].down;
    if (!event->buttons && event->moved)
        flags = MOUSE_MOTION;
    return flags;
}

APIRET16 MouReadEventQue(PMOUEVENTINFO pmouevEvent, PUSHORT pfWait, HMOU hmou)
{
    TRACE_NATIVE("MouReadEventQue(%p, %p, %u)", pmouevEvent, pfWait, hmou);
    if (!valid(hmou))
        return ERROR_MOUSE_INV_HANDLE;
    if (!pmouevEvent || !pfWait || *pfWait > MOU_WAIT)
        return ERROR_MOUSE_INV_PARMS;
    /* Without an event the record is all zero, including its time. */
    memset(pmouevEvent, 0, sizeof *pmouevEvent);
    LxTerminalMouse event;
    for (;;)
    {
        if (!lx_host_terminal_read_mouse(*pfWait == MOU_WAIT, &event))
        {
            /* A change of window size interrupts a wait: redraw and resume. */
            if (*pfWait == MOU_WAIT && vioTerminalResized())
                continue;
            break;
        }
        pointer.row = (USHORT)event.y;
        pointer.col = (USHORT)event.x;
        USHORT flags = event_flags(&event);
        /* An event the mask leaves out is not queued. The all-buttons-up
           event has no mask bit and is always reported. */
        if (flags && !(flags & event_mask))
            continue;
        pmouevEvent->fs = flags & event_mask;
        pmouevEvent->time = (ULONG)(lx_host_monotonic_us() / US_PER_MS);
        pmouevEvent->row = (SHORT)event.y;
        pmouevEvent->col = (SHORT)event.x;
        break;
    }
    return NO_ERROR;
}
