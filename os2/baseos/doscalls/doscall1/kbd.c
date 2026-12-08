/**
 * 2ine; an OS/2 emulator for Linux.
 *
 * Please see the file LICENSE.txt in the source's root directory.
 *
 *  This file written by Ryan C. Gordon.
 */
/* Kbd*: keyboard input for text sessions, read from the host terminal. */

#include "os2/baseos/doscalls/internal.h"
#include "os2/include/bsesub.h"
#include "host/terminal.h"
#include "host/clock.h"

/* The echo pair and the binary/ASCII pair each select one of two modes. */
#define ECHO_MASK (KEYBOARD_ECHO_ON | KEYBOARD_ECHO_OFF)
#define INPUT_MODE_MASK (KEYBOARD_BINARY_MODE | KEYBOARD_ASCII_MODE)
/* Every fsMask bit KbdSetStatus accepts, through KEYBOARD_SHIFT_REPORT. */
#define STATUS_MASK 0x01ffu

static USHORT keyboard_codepage = CODEPAGE_US;
static KBDINFO keyboard_status = {sizeof(KBDINFO), KEYBOARD_ECHO_ON | KEYBOARD_ASCII_MODE, '\r', 0,
                                  0};

/* PC/AT scan codes and the character an enhanced-keyboard key reports. */
enum
{
    SCAN_ESCAPE = 0x01,
    SCAN_BACKSPACE = 0x0e,
    SCAN_TAB = 0x0f,
    SCAN_ENTER = 0x1c,
    SCAN_BACKSLASH = 0x2b,
    SCAN_SPACE = 0x39,
    SCAN_F1 = 0x3b,
    SCAN_F11 = 0x85,
    SCAN_SHIFT_F1 = 0x54,
    SCAN_SHIFT_F11 = 0x87,
    SCAN_CTRL_F1 = 0x5e,
    SCAN_CTRL_F11 = 0x89,
    SCAN_ALT_F1 = 0x68,
    SCAN_ALT_F11 = 0x8b,
    SCAN_ALT_1 = 0x78,
    /* F1 to F10 are one run of scan codes; F11 and F12 another. */
    FIRST_RUN_FUNCTION_KEYS = 10,
    ASCII_BACKSPACE = 0x08,
    ASCII_ESCAPE = 0x1b,
    ASCII_DELETE = 0x7f,
    CONTROL_LETTER_LAST = 0x1a,
    /* Ctrl with a letter yields the letter's low five bits. */
    CONTROL_CHARACTER_MASK = 0x1f,
    /* KBDTRANS.fsXlate when the translation is complete. */
    KBDXLATE_COMPLETE = 1,
    /* The grey (non-keypad) cursor and editing keys carry this prefix. */
    EXTENDED_KEY_PREFIX = 0xe0
};

/* The grey cursor and editing keys: scan code alone and with Ctrl or Alt. */
static const struct
{
    UCHAR plain, ctrl, alt;
} navigation_scans[] = {
    [LX_TERMINAL_KEY_UP] = {0x48, 0x8d, 0x98},        [LX_TERMINAL_KEY_DOWN] = {0x50, 0x91, 0xa0},
    [LX_TERMINAL_KEY_LEFT] = {0x4b, 0x73, 0x9b},      [LX_TERMINAL_KEY_RIGHT] = {0x4d, 0x74, 0x9d},
    [LX_TERMINAL_KEY_HOME] = {0x47, 0x77, 0x97},      [LX_TERMINAL_KEY_END] = {0x4f, 0x75, 0x9f},
    [LX_TERMINAL_KEY_PAGE_UP] = {0x49, 0x84, 0x99},   [LX_TERMINAL_KEY_PAGE_DOWN] = {0x51, 0x76, 0xa1},
    [LX_TERMINAL_KEY_INSERT] = {0x52, 0x92, 0xa2},    [LX_TERMINAL_KEY_DELETE] = {0x53, 0x93, 0xa3},
};

/* The US keyboard's character rows: each key's unshifted and shifted
   character, in scan code order from the row's first scan code. */
static const struct
{
    UCHAR first_scan;
    const char *plain, *shifted;
} character_rows[] = {
    {0x02, "1234567890-=", "!@#$%^&*()_+"},
    {0x10, "qwertyuiop[]", "QWERTYUIOP{}"},
    {0x1e, "asdfghjkl;'`", "ASDFGHJKL:\"~"},
    {0x2c, "zxcvbnm,./", "ZXCVBNM<>?"},
};

/* The scan code of the US-layout key that types a character, or 0. */
static UCHAR character_scan(int ch)
{
    if (ch == ' ')
        return SCAN_SPACE;
    if (ch == '\\' || ch == '|')
        return SCAN_BACKSLASH;
    if (ch <= ' ' || ch >= ASCII_DELETE)
        return 0;
    for (size_t row = 0; row < sizeof character_rows / sizeof character_rows[0]; row++)
    {
        const char *found = strchr(character_rows[row].plain, ch);
        if (found)
            return (UCHAR)(character_rows[row].first_scan + (found - character_rows[row].plain));
        found = strchr(character_rows[row].shifted, ch);
        if (found)
            return (UCHAR)(character_rows[row].first_scan + (found - character_rows[row].shifted));
    }
    return 0;
}

static USHORT shift_state(unsigned modifiers)
{
    return (USHORT)((modifiers & LX_TERMINAL_SHIFT ? KBDSTF_LEFTSHIFT : 0) |
                    (modifiers & LX_TERMINAL_CTRL ? KBDSTF_CONTROL : 0) |
                    (modifiers & LX_TERMINAL_ALT ? KBDSTF_ALT : 0));
}

static void function_key(PKBDKEYINFO info, const LxTerminalKey *key)
{
    int index = key->code - LX_TERMINAL_KEY_F1;
    int first = SCAN_F1, second = SCAN_F11;
    if (key->modifiers & LX_TERMINAL_ALT)
        first = SCAN_ALT_F1, second = SCAN_ALT_F11;
    else if (key->modifiers & LX_TERMINAL_CTRL)
        first = SCAN_CTRL_F1, second = SCAN_CTRL_F11;
    else if (key->modifiers & LX_TERMINAL_SHIFT)
        first = SCAN_SHIFT_F1, second = SCAN_SHIFT_F11;
    info->chScan = (UCHAR)(index < FIRST_RUN_FUNCTION_KEYS ? first + index
                                                           : second + index - FIRST_RUN_FUNCTION_KEYS);
}

static void character_key(PKBDKEYINFO info, const LxTerminalKey *key)
{
    int ch = key->character;
    if (key->modifiers & LX_TERMINAL_ALT)
    {
        /* Alt with a key reports the key's scan code and no character; the
           digit row has its own Alt scan codes. */
        UCHAR scan = character_scan(ch);
        if (scan >= character_rows[0].first_scan &&
            scan < character_rows[0].first_scan + strlen(character_rows[0].plain))
            scan = (UCHAR)(SCAN_ALT_1 + scan - character_rows[0].first_scan);
        info->chScan = scan;
        return;
    }
    if (ch == '\n' || ch == '\r')
    {
        info->chChar = '\r';
        info->chScan = SCAN_ENTER;
    }
    else if (ch == ASCII_BACKSPACE || ch == ASCII_DELETE)
    {
        info->chChar = ASCII_BACKSPACE;
        info->chScan = SCAN_BACKSPACE;
    }
    else if (ch == '\t')
    {
        /* Shift+Tab reports the Tab scan code and no character. */
        info->chChar = key->modifiers & LX_TERMINAL_SHIFT ? 0 : '\t';
        info->chScan = SCAN_TAB;
    }
    else if (ch == ASCII_ESCAPE)
    {
        info->chChar = ASCII_ESCAPE;
        info->chScan = SCAN_ESCAPE;
    }
    else if (ch > 0 && ch <= CONTROL_LETTER_LAST)
    {
        /* Ctrl+letter arrives as the control character. */
        info->chChar = (UCHAR)ch;
        info->chScan = character_scan('a' + ch - 1);
        info->fsState |= KBDSTF_CONTROL;
    }
    else
    {
        info->chChar = (UCHAR)ch;
        info->chScan = character_scan(ch);
    }
}

/* Translate a terminal key press to the record OS/2 returns for that key. */
static void key_info(PKBDKEYINFO info, const LxTerminalKey *key)
{
    memset(info, 0, sizeof(*info));
    info->fsState = keyboard_status.fsState;
    if (!key)
        return;
    info->fbStatus = KBDTRF_FINAL_CHAR_IN;
    info->fsState |= shift_state(key->modifiers);
    info->time = (ULONG)(lx_host_monotonic_us() / US_PER_MS);
    if (key->code == LX_TERMINAL_KEY_CHARACTER)
        character_key(info, key);
    else if (key->code >= LX_TERMINAL_KEY_F1 && key->code <= LX_TERMINAL_KEY_F12)
        function_key(info, key);
    else if (key->code > 0 &&
             (size_t)key->code < sizeof navigation_scans / sizeof navigation_scans[0])
    {
        if (key->modifiers & LX_TERMINAL_ALT)
            info->chScan = navigation_scans[key->code].alt;
        else
        {
            info->chChar = EXTENDED_KEY_PREFIX;
            info->chScan = key->modifiers & LX_TERMINAL_CTRL ? navigation_scans[key->code].ctrl
                                                             : navigation_scans[key->code].plain;
            info->fbStatus |= KBDTRF_EXTENDED_KEY_IN;
        }
    }
}

/* The key KbdPeek has read ahead. */
static LxTerminalKey keyboard_pending;
static int keyboard_has_pending;

static int read_key(int wait, LxTerminalKey *key)
{
    if (keyboard_has_pending)
    {
        *key = keyboard_pending;
        keyboard_has_pending = 0;
        return 1;
    }
    /* Programs wait here between redraws: take up a change of window size,
       and resume a wait that the change interrupted. */
    vioTerminalResized();
    while (!lx_host_terminal_read_key(wait, key))
        if (!wait || !vioTerminalResized())
            return 0;
    return 1;
}

APIRET16 KbdPeek(PKBDKEYINFO pkbci, HKBD hkbd)
{
    if (hkbd)
        return ERROR_KBD_INVALID_HANDLE;
    if (!pkbci)
        return ERROR_KBD_PARAMETER;
    vioTerminalResized();
    if (!keyboard_has_pending)
        keyboard_has_pending = lx_host_terminal_read_key(0, &keyboard_pending);
    key_info(pkbci, keyboard_has_pending ? &keyboard_pending : NULL);
    return NO_ERROR;
}

APIRET16 KbdGetCp(ULONG reserved, PUSHORT codepage, HKBD hkbd)
{
    if (hkbd)
        return ERROR_KBD_INVALID_HANDLE;
    if (reserved || !codepage)
        return ERROR_KBD_PARAMETER;
    *codepage = keyboard_codepage;
    return NO_ERROR;
}

APIRET16 KbdSetCp(USHORT reserved, USHORT codepage, HKBD hkbd)
{
    if (hkbd)
        return ERROR_KBD_INVALID_HANDLE;
    if (reserved)
        return ERROR_KBD_PARAMETER;
    if (codepage != CODEPAGE_US && codepage != CODEPAGE_MULTILINGUAL)
        return ERROR_KBD_INVALID_CODEPAGE;
    keyboard_codepage = codepage;
    return NO_ERROR;
}

APIRET16 KbdFlushBuffer(HKBD hkbd)
{
    if (hkbd)
        return ERROR_KBD_INVALID_HANDLE;
    keyboard_has_pending = 0;
    lx_host_terminal_flush_input();
    return NO_ERROR;
}

APIRET16 KbdCharIn(PKBDKEYINFO pkbci, USHORT fWait, HKBD hkbd)
{
    TRACE_NATIVE("KbdCharIn(%p, %u, %u)", pkbci, fWait, hkbd);
    if (hkbd)
        return ERROR_KBD_INVALID_HANDLE;
    if (!pkbci)
        return ERROR_KBD_PARAMETER;
    if (fWait > IO_NOWAIT)
        return ERROR_KBD_INVALID_IOWAIT;
    LxTerminalKey key;
    key_info(pkbci, read_key(fWait == IO_WAIT, &key) ? &key : NULL);
    return NO_ERROR;
}

APIRET16 KbdGetStatus(PKBDINFO pkbci, HKBD hkbd)
{
    TRACE_NATIVE("KbdGetStatus(%p, %u)", pkbci, hkbd);
    if (hkbd)
        return ERROR_KBD_INVALID_HANDLE;
    if (!pkbci || pkbci->cb != sizeof(*pkbci))
        return ERROR_KBD_INVALID_LENGTH;
    *pkbci = keyboard_status;
    return NO_ERROR;
}

APIRET16 KbdSetStatus(PKBDINFO pkbci, HKBD hkbd)
{
    TRACE_NATIVE("KbdSetStatus(%p, %u)", pkbci, hkbd);
    if (hkbd)
        return ERROR_KBD_INVALID_HANDLE;
    if (!pkbci || pkbci->cb != sizeof(*pkbci))
        return ERROR_KBD_INVALID_LENGTH;
    if ((pkbci->fsMask & ECHO_MASK) == ECHO_MASK)
        return ERROR_KBD_INVALID_ECHO_MASK;
    if ((pkbci->fsMask & INPUT_MODE_MASK) == INPUT_MODE_MASK)
        return ERROR_KBD_INVALID_INPUT_MASK;
    if (pkbci->fsMask & ~STATUS_MASK)
        return ERROR_KBD_INVALID_MASK;
    if (pkbci->fsMask & ECHO_MASK)
        keyboard_status.fsMask =
            (keyboard_status.fsMask & ~ECHO_MASK) | (pkbci->fsMask & ECHO_MASK);
    if (pkbci->fsMask & INPUT_MODE_MASK)
    {
        keyboard_status.fsMask =
            (keyboard_status.fsMask & ~INPUT_MODE_MASK) | (pkbci->fsMask & INPUT_MODE_MASK);
        /* Binary mode hands Ctrl+C, Ctrl+S and the like to the program as keys. */
        lx_host_terminal_binary_input(!!(keyboard_status.fsMask & KEYBOARD_BINARY_MODE));
    }
    if (pkbci->fsMask & KEYBOARD_MODIFY_STATE)
        keyboard_status.fsState = pkbci->fsState;
    if (pkbci->fsMask & KEYBOARD_MODIFY_INTERIM)
        keyboard_status.fsInterim = pkbci->fsInterim;
    if (pkbci->fsMask & KEYBOARD_MODIFY_TURNAROUND)
        keyboard_status.chTurnAround = pkbci->chTurnAround;
    return NO_ERROR;
}

/* The character a US-layout key types for a scan code, or 0. */
static UCHAR scan_character(UCHAR scan, int shifted)
{
    if (scan == SCAN_SPACE)
        return ' ';
    if (scan == SCAN_BACKSLASH)
        return shifted ? '|' : '\\';
    if (scan == SCAN_ENTER)
        return '\r';
    if (scan == SCAN_TAB)
        return '\t';
    if (scan == SCAN_ESCAPE)
        return ASCII_ESCAPE;
    if (scan == SCAN_BACKSPACE)
        return ASCII_BACKSPACE;
    for (size_t row = 0; row < sizeof character_rows / sizeof character_rows[0]; row++)
    {
        size_t index = (size_t)(scan - character_rows[row].first_scan);
        if (scan >= character_rows[row].first_scan && index < strlen(character_rows[row].plain))
            return (UCHAR)(shifted ? character_rows[row].shifted : character_rows[row].plain)[index];
    }
    return 0;
}

/* Translate the record's scan code under its shift state, on the US layout.
   Alt and the dead-key and NLS states of the full translate table are not
   modelled: Alt leaves the key without a character. */
APIRET16 KbdXlate(PKBDTRANS pkbdtrans, HKBD hkbd)
{
    TRACE_NATIVE("KbdXlate(%p, %u)", pkbdtrans, hkbd);
    if (hkbd)
        return ERROR_KBD_INVALID_HANDLE;
    if (!pkbdtrans)
        return ERROR_KBD_PARAMETER;
    int shifted = !!(pkbdtrans->fsState & (KBDSTF_LEFTSHIFT | KBDSTF_RIGHTSHIFT));
    UCHAR ch = scan_character(pkbdtrans->chScan, shifted);
    /* Caps Lock inverts Shift for the letters only. */
    if ((pkbdtrans->fsState & KBDSTF_CAPSLOCK_ON) && ((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z')))
        ch = scan_character(pkbdtrans->chScan, !shifted);
    if (pkbdtrans->fsState & KBDSTF_ALT)
        ch = 0;
    else if ((pkbdtrans->fsState & KBDSTF_CONTROL) && ((ch | 0x20) >= 'a' && (ch | 0x20) <= 'z'))
        ch &= CONTROL_CHARACTER_MASK;
    pkbdtrans->chChar = ch;
    pkbdtrans->fbStatus = KBDTRF_FINAL_CHAR_IN;
    pkbdtrans->fsXlate = KBDXLATE_COMPLETE;
    return NO_ERROR;
}

APIRET16 KbdStringIn(PCHAR pch, PSTRINGINBUF pchin, USHORT flag, HKBD hkbd)
{
    TRACE_NATIVE("KbdStringIn(%p, %p, %u, %u)", pch, pchin, flag, hkbd);
    if (hkbd)
        return ERROR_KBD_INVALID_HANDLE;
    if (flag > IO_NOWAIT)
        return ERROR_KBD_INVALID_IOWAIT;
    if (!pch || !pchin)
        return ERROR_INVALID_PARAMETER;
    int count = 0;
    int chr = -1;
    while (count < pchin->cb)
    {
        LxTerminalKey key;
        KBDKEYINFO info;
        if (!read_key(flag == IO_WAIT, &key))
        {
            chr = -1;
            break;
        }
        key_info(&info, &key);
        /* Keys that type no character are not part of the string. */
        if (!info.chChar || info.chChar == EXTENDED_KEY_PREFIX)
            continue;
        chr = info.chChar;
        if (chr == '\r')
            break;
        pch[count++] = chr;
    }
    if (count < pchin->cb && chr >= 0)
    {
        pch[count] = '\r';
    }
    if (pchin)
        pchin->cchIn = count;
    return NO_ERROR;
}
