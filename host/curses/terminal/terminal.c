/**
 * 2ine; an OS/2 emulator for Linux.
 *
 * Please see the file LICENSE.txt in the source's root directory.
 *
 *  This file written by Ryan C. Gordon.
 */
#include "host/terminal.h"
#include <stdio.h>
#include <unistd.h>
#include <ctype.h>
#include <string.h>
#include <termios.h>
#include <poll.h>
#include <errno.h>
#include <pthread.h>
#include <signal.h>
#include <sys/ioctl.h>

/* The wide-character curses interface draws the code page's glyphs. */
#ifndef _XOPEN_SOURCE_EXTENDED
#define _XOPEN_SOURCE_EXTENDED 1
#endif
#include <curses.h>

#include <locale.h>
#include <stdlib.h>
#include <wchar.h>

enum
{
    TEXT_BACK_BLACK = 0x00,
    TEXT_BACK_BLUE = 0x10,
    TEXT_BACK_GREEN = 0x20,
    TEXT_BACK_CYAN = 0x30,
    TEXT_BACK_RED = 0x40,
    TEXT_BACK_MAGENTA = 0x50,
    TEXT_BACK_YELLOW = 0x60,
    TEXT_BACK_BROWN = 0x60,
    TEXT_BACK_WHITE = 0x70,

    TEXT_FORE_BLACK = 0x00,
    TEXT_FORE_BLUE = 0x01,
    TEXT_FORE_GREEN = 0x02,
    TEXT_FORE_CYAN = 0x03,
    TEXT_FORE_RED = 0x04,
    TEXT_FORE_MAGENTA = 0x05,
    TEXT_FORE_YELLOW = 0x06,
    TEXT_FORE_BROWN = 0x06,
    TEXT_FORE_WHITE = 0x07,

    TEXT_INTENSITY = 0x08,
    TEXT_BLINK = 0x80,
    TEXT_BACK_MASK = 0x70,
    TEXT_FORE_MASK = 0x07
};

/* The VIO screen captured when output is redirected. */
enum
{
    LOG_ROWS = 25,
    LOG_COLUMNS = 80
};

/* Code page 437 box-drawing characters drawn with curses line graphics. */
enum
{
    CP437_HORIZONTAL = 0xC4,
    CP437_VERTICAL = 0xB3,
    CP437_DOWN_RIGHT = 0xDA,
    CP437_DOWN_LEFT = 0xBF,
    CP437_UP_RIGHT = 0xC0,
    CP437_UP_LEFT = 0xD9,
    ASCII_DELETE = 0x7f,
    /* Code page 437 draws glyphs for the control codes; curses would print
       them as two-column ^X pairs. */
    CP437_CONTROL_COUNT = 0x20,
    CP437_HIGH_FIRST = 0x80,
    CP437_HIGH_COUNT = 0x80,
    CP437_RIGHT_POINTER = 0x10,
    CP437_LEFT_POINTER = 0x11,
    CP437_UP_ARROW = 0x18,
    CP437_DOWN_ARROW = 0x19,
    CP437_RIGHT_ARROW = 0x1a,
    CP437_LEFT_ARROW = 0x1b,
    CP437_UP_TRIANGLE = 0x1e,
    CP437_DOWN_TRIANGLE = 0x1f
};

/* Whether the locale can draw the code page's glyphs as Unicode. */
static int wide_output;

/* Code page 437's glyphs for the control codes 0x00 to 0x1f, for 0x7f, and for
   0x80 to 0xff, as Unicode. */
static const wchar_t cp437_control[CP437_CONTROL_COUNT] = {
    0x0020, 0x263a, 0x263b, 0x2665, 0x2666, 0x2663, 0x2660, 0x2022, 0x25d8, 0x25cb, 0x25d9,
    0x2642, 0x2640, 0x266a, 0x266b, 0x263c, 0x25ba, 0x25c4, 0x2195, 0x203c, 0x00b6, 0x00a7,
    0x25ac, 0x21a8, 0x2191, 0x2193, 0x2192, 0x2190, 0x221f, 0x2194, 0x25b2, 0x25bc};
static const wchar_t cp437_delete = 0x2302;
static const wchar_t cp437_high[CP437_HIGH_COUNT] = {
    0x00c7, 0x00fc, 0x00e9, 0x00e2, 0x00e4, 0x00e0, 0x00e5, 0x00e7, 0x00ea, 0x00eb, 0x00e8,
    0x00ef, 0x00ee, 0x00ec, 0x00c4, 0x00c5, 0x00c9, 0x00e6, 0x00c6, 0x00f4, 0x00f6, 0x00f2,
    0x00fb, 0x00f9, 0x00ff, 0x00d6, 0x00dc, 0x00a2, 0x00a3, 0x00a5, 0x20a7, 0x0192, 0x00e1,
    0x00ed, 0x00f3, 0x00fa, 0x00f1, 0x00d1, 0x00aa, 0x00ba, 0x00bf, 0x2310, 0x00ac, 0x00bd,
    0x00bc, 0x00a1, 0x00ab, 0x00bb, 0x2591, 0x2592, 0x2593, 0x2502, 0x2524, 0x2561, 0x2562,
    0x2556, 0x2555, 0x2563, 0x2551, 0x2557, 0x255d, 0x255c, 0x255b, 0x2510, 0x2514, 0x2534,
    0x252c, 0x251c, 0x2500, 0x253c, 0x255e, 0x255f, 0x255a, 0x2554, 0x2569, 0x2566, 0x2560,
    0x2550, 0x256c, 0x2567, 0x2568, 0x2564, 0x2565, 0x2559, 0x2558, 0x2552, 0x2553, 0x256b,
    0x256a, 0x2518, 0x250c, 0x2588, 0x2584, 0x258c, 0x2590, 0x2580, 0x03b1, 0x00df, 0x0393,
    0x03c0, 0x03a3, 0x03c3, 0x00b5, 0x03c4, 0x03a6, 0x0398, 0x03a9, 0x03b4, 0x221e, 0x03c6,
    0x03b5, 0x2229, 0x2261, 0x00b1, 0x2265, 0x2264, 0x2320, 0x2321, 0x00f7, 0x2248, 0x00b0,
    0x2219, 0x00b7, 0x221a, 0x207f, 0x00b2, 0x25a0, 0x00a0};

static wchar_t cp437_unicode(uint8_t viochar)
{
    if (viochar < CP437_CONTROL_COUNT)
        return cp437_control[viochar];
    if (viochar == ASCII_DELETE)
        return cp437_delete;
    if (viochar >= CP437_HIGH_FIRST)
        return cp437_high[viochar - CP437_HIGH_FIRST];
    return viochar;
}

/* A one-column stand-in for a code page 437 control-code glyph. */
static chtype control_glyph(uint8_t viochar)
{
    switch (viochar)
    {
        case CP437_RIGHT_POINTER:
        case CP437_RIGHT_ARROW:
            return ACS_RARROW;
        case CP437_LEFT_POINTER:
        case CP437_LEFT_ARROW:
            return ACS_LARROW;
        case CP437_UP_ARROW:
        case CP437_UP_TRIANGLE:
            return ACS_UARROW;
        case CP437_DOWN_ARROW:
        case CP437_DOWN_TRIANGLE:
            return ACS_DARROW;
        default:
            return viochar ? '*' : ' ';
    }
}

static int redirected;
static unsigned char log_cells[LOG_ROWS][LOG_COLUMNS];
static unsigned char log_dirty[LOG_ROWS];

/* Terminal input sequences (ECMA-48 CSI and SS3, as xterm and the Linux
   console send them). */
enum
{
    ASCII_ESCAPE = 0x1b,
    /* How long the rest of a sequence may trail its ESC before the ESC counts
       as the Esc key. */
    ESCAPE_TIMEOUT_MS = 50,
    WAIT_FOREVER = -1,
    /* Parameter values are small; larger ones are clamped. */
    PARAMETER_LIMIT = 9999,
    CSI_PARAMETER_FIRST = 0x30,
    CSI_PARAMETER_LAST = 0x3f,
    CSI_INTERMEDIATE_FIRST = 0x20,
    CSI_INTERMEDIATE_LAST = 0x2f,
    /* The modifier parameter is 1 + (shift 1 | alt 2 | ctrl 4). */
    MODIFIER_MASK = LX_TERMINAL_SHIFT | LX_TERMINAL_ALT | LX_TERMINAL_CTRL
};

/* One byte read past the end of a key, returned by the next read. */
static int input_pushback = -1;

/* Set when the terminal's window changes size (SIGWINCH). */
static volatile sig_atomic_t resize_pending;

static void window_resized(int signal_number)
{
    (void)signal_number;
    resize_pending = 1;
}

static int read_byte(int timeout_ms)
{
    if (input_pushback >= 0)
    {
        int byte = input_pushback;
        input_pushback = -1;
        return byte;
    }
    struct pollfd input = {STDIN_FILENO, POLLIN, 0};
    int ready;
    do
    {
        ready = poll(&input, 1, timeout_ms);
        /* A size change ends an indefinite wait so the screen can be redrawn. */
        if (ready < 0 && errno == EINTR && resize_pending && timeout_ms == WAIT_FOREVER)
            return -1;
    } while (ready < 0 && errno == EINTR);
    if (ready <= 0 || !(input.revents & (POLLIN | POLLHUP)))
        return -1;
    unsigned char byte;
    ssize_t count;
    do
        count = read(STDIN_FILENO, &byte, 1);
    while (count < 0 && errno == EINTR);
    return count == 1 ? byte : -1;
}

int lx_host_terminal_read_input(int wait)
{
    return read_byte(wait ? WAIT_FOREVER : 0);
}

/* The `number ~` keys: VT220 editing keys and function keys. */
static int tilde_key(int number)
{
    static const struct
    {
        int number, code;
    } keys[] = {{1, LX_TERMINAL_KEY_HOME},      {2, LX_TERMINAL_KEY_INSERT},
                {3, LX_TERMINAL_KEY_DELETE},    {4, LX_TERMINAL_KEY_END},
                {5, LX_TERMINAL_KEY_PAGE_UP},   {6, LX_TERMINAL_KEY_PAGE_DOWN},
                {7, LX_TERMINAL_KEY_HOME},      {8, LX_TERMINAL_KEY_END},
                {11, LX_TERMINAL_KEY_F1},       {12, LX_TERMINAL_KEY_F1 + 1},
                {13, LX_TERMINAL_KEY_F1 + 2},   {14, LX_TERMINAL_KEY_F1 + 3},
                {15, LX_TERMINAL_KEY_F1 + 4},   {17, LX_TERMINAL_KEY_F1 + 5},
                {18, LX_TERMINAL_KEY_F1 + 6},   {19, LX_TERMINAL_KEY_F1 + 7},
                {20, LX_TERMINAL_KEY_F1 + 8},   {21, LX_TERMINAL_KEY_F1 + 9},
                {23, LX_TERMINAL_KEY_F1 + 10},  {24, LX_TERMINAL_KEY_F12}};
    for (size_t i = 0; i < sizeof keys / sizeof keys[0]; i++)
        if (keys[i].number == number)
            return keys[i].code;
    return -1;
}

/* The keys a CSI or SS3 sequence names by its final letter. */
static int letter_key(int final)
{
    switch (final)
    {
        case 'A':
            return LX_TERMINAL_KEY_UP;
        case 'B':
            return LX_TERMINAL_KEY_DOWN;
        case 'C':
            return LX_TERMINAL_KEY_RIGHT;
        case 'D':
            return LX_TERMINAL_KEY_LEFT;
        case 'H':
            return LX_TERMINAL_KEY_HOME;
        case 'F':
            return LX_TERMINAL_KEY_END;
        case 'P':
        case 'Q':
        case 'R':
        case 'S':
            return LX_TERMINAL_KEY_F1 + (final - 'P');
        default:
            return -1;
    }
}

/* What a decoded input sequence is. */
enum
{
    INPUT_NONE,
    INPUT_KEY,
    INPUT_MOUSE
};

/* The SGR mouse report `ESC [ < button ; column ; row M` (`m` on release). */
enum
{
    SGR_MOUSE_PARAMETERS = 3,
    SGR_BUTTON_MASK = 0x03,
    SGR_NO_BUTTON = 3,
    SGR_MOTION = 0x20,
    SGR_WHEEL = 0x40,
    SGR_WHEEL_DOWN = 1,
    SGR_MODIFIER_SHIFT = 0x04,
    SGR_MODIFIER_ALT = 0x08,
    SGR_MODIFIER_CTRL = 0x10
};

/* The buttons held down, from the press and release reports. */
static unsigned mouse_buttons;

/* Decode an SGR mouse report. A wheel notch has no OS/2 mouse event; it
   becomes a cursor key. */
static int mouse_report(const int *parameters, int release, LxTerminalKey *key,
                        LxTerminalMouse *mouse)
{
    static const unsigned buttons[] = {LX_TERMINAL_BUTTON_LEFT, LX_TERMINAL_BUTTON_MIDDLE,
                                       LX_TERMINAL_BUTTON_RIGHT};
    int code = parameters[0];
    if (code & SGR_WHEEL)
    {
        if (release || (code & SGR_BUTTON_MASK) > SGR_WHEEL_DOWN)
            return INPUT_NONE;
        memset(key, 0, sizeof *key);
        key->code = (code & SGR_BUTTON_MASK) == SGR_WHEEL_DOWN ? LX_TERMINAL_KEY_DOWN
                                                               : LX_TERMINAL_KEY_UP;
        return INPUT_KEY;
    }
    int button = code & SGR_BUTTON_MASK;
    int moved = !!(code & SGR_MOTION);
    if (!moved && button != SGR_NO_BUTTON)
    {
        if (release)
            mouse_buttons &= ~buttons[button];
        else
            mouse_buttons |= buttons[button];
    }
    else if (moved && button == SGR_NO_BUTTON)
        mouse_buttons = 0;
    mouse->x = parameters[1] > 0 ? parameters[1] - 1 : 0;
    mouse->y = parameters[2] > 0 ? parameters[2] - 1 : 0;
    mouse->buttons = mouse_buttons;
    mouse->moved = moved;
    return INPUT_MOUSE;
}

/* Decode the rest of a CSI (`ESC [`) or SS3 (`ESC O`) sequence whose first
   byte is `byte`. Returns INPUT_NONE for a sequence that names no key. */
static int sequence_input(int csi, int byte, LxTerminalKey *key, LxTerminalMouse *mouse)
{
    /* The Linux console sends F1 to F5 as `ESC [ [ A` to `ESC [ [ E`. */
    if (csi && byte == '[')
    {
        byte = read_byte(ESCAPE_TIMEOUT_MS);
        if (byte < 'A' || byte > 'E')
            return INPUT_NONE;
        key->code = LX_TERMINAL_KEY_F1 + (byte - 'A');
        return INPUT_KEY;
    }
    int parameters[SGR_MOUSE_PARAMETERS] = {0};
    int count = 0;
    int sgr_mouse = csi && byte == '<';
    while (byte >= CSI_PARAMETER_FIRST && byte <= CSI_PARAMETER_LAST)
    {
        if (byte == ';')
            count++;
        else if (byte <= '9' && count < SGR_MOUSE_PARAMETERS &&
                 parameters[count] <= PARAMETER_LIMIT)
            parameters[count] = parameters[count] * 10 + (byte - '0');
        byte = read_byte(ESCAPE_TIMEOUT_MS);
    }
    while (byte >= CSI_INTERMEDIATE_FIRST && byte <= CSI_INTERMEDIATE_LAST)
        byte = read_byte(ESCAPE_TIMEOUT_MS);
    if (byte < 0)
        return INPUT_NONE;
    if (sgr_mouse)
        return byte == 'M' || byte == 'm' ? mouse_report(parameters, byte == 'm', key, mouse)
                                          : INPUT_NONE;
    if (parameters[1] > 0)
        key->modifiers = (unsigned)(parameters[1] - 1) & MODIFIER_MASK;
    int code = -1;
    if (csi && byte == '~')
        code = tilde_key(parameters[0]);
    else if (csi && byte == 'Z')
    {
        /* Back tab: Shift+Tab. */
        key->character = '\t';
        key->modifiers |= LX_TERMINAL_SHIFT;
        code = LX_TERMINAL_KEY_CHARACTER;
    }
    else
        code = letter_key(byte);
    if (code < 0)
        return INPUT_NONE;
    key->code = code;
    return INPUT_KEY;
}

/* Read and decode one key or mouse event. Returns INPUT_NONE at EOF/when no
   input arrives within the timeout. */
static int decode_input(int timeout_ms, LxTerminalKey *key, LxTerminalMouse *mouse)
{
    for (;;)
    {
        memset(key, 0, sizeof *key);
        int byte = read_byte(timeout_ms);
        if (byte < 0)
            return INPUT_NONE;
        key->code = LX_TERMINAL_KEY_CHARACTER;
        key->character = (unsigned char)byte;
        if (byte != ASCII_ESCAPE)
            return INPUT_KEY;
        int next = read_byte(ESCAPE_TIMEOUT_MS);
        if (next < 0)
            return INPUT_KEY;
        if (next == ASCII_ESCAPE)
        {
            /* Two Esc presses, or Esc before a sequence. */
            input_pushback = next;
            return INPUT_KEY;
        }
        if (next == '[' || next == 'O')
        {
            int first = read_byte(ESCAPE_TIMEOUT_MS);
            if (first >= 0)
            {
                key->character = 0;
                int input = sequence_input(next == '[', first, key, mouse);
                if (input != INPUT_NONE)
                    return input;
                /* An unrecognised sequence is not an event. */
                continue;
            }
        }
        /* ESC before a character is the terminal's encoding of Alt. */
        key->character = (unsigned char)next;
        key->modifiers = LX_TERMINAL_ALT;
        return INPUT_KEY;
    }
}

/* Keys and mouse events share the input stream but have separate readers,
   possibly on different threads. One reader at a time decodes the stream and
   queues each event for the reader it belongs to. */
enum
{
    EVENT_QUEUE_CAPACITY = 64
};

static pthread_mutex_t input_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t input_changed = PTHREAD_COND_INITIALIZER;
static int input_decoding;
static LxTerminalKey key_queue[EVENT_QUEUE_CAPACITY];
static unsigned key_first, key_count;
static LxTerminalMouse mouse_queue[EVENT_QUEUE_CAPACITY];
static unsigned mouse_first, mouse_count;

/* Queue a decoded event. A full queue drops the new event. */
static void queue_input(int input, const LxTerminalKey *key, const LxTerminalMouse *mouse)
{
    if (input == INPUT_KEY && key_count < EVENT_QUEUE_CAPACITY)
        key_queue[(key_first + key_count++) % EVENT_QUEUE_CAPACITY] = *key;
    else if (input == INPUT_MOUSE && mouse_count < EVENT_QUEUE_CAPACITY)
        mouse_queue[(mouse_first + mouse_count++) % EVENT_QUEUE_CAPACITY] = *mouse;
}

/* Take the next event of one kind, decoding input until one arrives. */
static int read_event(int wanted, int wait, LxTerminalKey *key, LxTerminalMouse *mouse)
{
    int found = 0;
    pthread_mutex_lock(&input_lock);
    for (;;)
    {
        if (wanted == INPUT_KEY && key_count)
        {
            *key = key_queue[key_first];
            key_first = (key_first + 1) % EVENT_QUEUE_CAPACITY;
            key_count--;
            found = 1;
            break;
        }
        if (wanted == INPUT_MOUSE && mouse_count)
        {
            *mouse = mouse_queue[mouse_first];
            mouse_first = (mouse_first + 1) % EVENT_QUEUE_CAPACITY;
            mouse_count--;
            found = 1;
            break;
        }
        if (input_decoding)
        {
            /* Another reader is decoding: it queues what belongs here. */
            if (!wait)
                break;
            pthread_cond_wait(&input_changed, &input_lock);
            continue;
        }
        input_decoding = 1;
        pthread_mutex_unlock(&input_lock);
        LxTerminalKey decoded_key;
        LxTerminalMouse decoded_mouse;
        int input = decode_input(wait ? WAIT_FOREVER : 0, &decoded_key, &decoded_mouse);
        pthread_mutex_lock(&input_lock);
        input_decoding = 0;
        queue_input(input, &decoded_key, &decoded_mouse);
        pthread_cond_broadcast(&input_changed);
        if (input == INPUT_NONE)
            break;
    }
    pthread_mutex_unlock(&input_lock);
    return found;
}

int lx_host_terminal_read_key(int wait, LxTerminalKey *key)
{
    LxTerminalMouse mouse;
    return read_event(INPUT_KEY, wait, key, &mouse);
}

int lx_host_terminal_read_mouse(int wait, LxTerminalMouse *event)
{
    LxTerminalKey key;
    return read_event(INPUT_MOUSE, wait, &key, event);
}

int lx_host_terminal_mouse_pending(int *capacity)
{
    pthread_mutex_lock(&input_lock);
    int count = (int)mouse_count;
    pthread_mutex_unlock(&input_lock);
    if (capacity)
        *capacity = EVENT_QUEUE_CAPACITY;
    return count;
}

void lx_host_terminal_flush_mouse(void)
{
    /* Take in the reports the terminal has already sent, then drop them. */
    LxTerminalMouse event;
    while (lx_host_terminal_read_mouse(0, &event))
    {
    }
    pthread_mutex_lock(&input_lock);
    mouse_first = mouse_count = 0;
    pthread_mutex_unlock(&input_lock);
}

/* xterm mouse reporting: button events with drag (1002) or all motion (1003),
   in the SGR encoding (1006), which has no coordinate limit. */
static int mouse_mode;

static void write_mouse_mode(int mode)
{
    static const char *const sequences[] = {
        "\033[?1003l\033[?1002l\033[?1006l",
        "\033[?1003l\033[?1002h\033[?1006h",
        "\033[?1002h\033[?1003h\033[?1006h",
    };
    fputs(sequences[mode], stdout);
    fflush(stdout);
}

/* Leave the user's terminal without mouse reporting when the process exits. */
static void restore_mouse_mode(void)
{
    if (mouse_mode != LX_TERMINAL_MOUSE_OFF)
        write_mouse_mode(LX_TERMINAL_MOUSE_OFF);
    mouse_mode = LX_TERMINAL_MOUSE_OFF;
}

int lx_host_terminal_mouse(int mode)
{
    static int registered;
    if (!isatty(STDIN_FILENO) || !isatty(STDOUT_FILENO))
        return 0;
    if (mode < LX_TERMINAL_MOUSE_OFF || mode > LX_TERMINAL_MOUSE_MOTION)
        return 0;
    if (mode != LX_TERMINAL_MOUSE_OFF && !registered)
    {
        registered = 1;
        atexit(restore_mouse_mode);
    }
    if (mode != mouse_mode)
        write_mouse_mode(mode);
    mouse_mode = mode;
    if (mode == LX_TERMINAL_MOUSE_OFF)
        mouse_buttons = 0;
    return 1;
}

static int binary_input;

static void apply_input_mode(void)
{
    if (binary_input)
        raw();
    else
    {
        noraw();
        cbreak();
    }
}

void lx_host_terminal_binary_input(int enabled)
{
    binary_input = enabled;
    /* A terminal that is not open yet takes the mode when it opens. */
    if (stdscr && !redirected)
        apply_input_mode();
}

void lx_host_terminal_flush_input(void)
{
    input_pushback = -1;
    pthread_mutex_lock(&input_lock);
    key_first = key_count = 0;
    pthread_mutex_unlock(&input_lock);
    if (isatty(STDIN_FILENO))
        tcflush(STDIN_FILENO, TCIFLUSH);
    if (stdscr)
        flushinp();
}

int lx_host_terminal_open(int *width, int *height)
{
    redirected = !isatty(STDOUT_FILENO);
    if (redirected)
    {
        memset(log_cells, ' ', sizeof log_cells);
        memset(log_dirty, 0, sizeof log_dirty);
        *width = 80;
        *height = 25;
        return 1;
    }
    /* An OS/2 program's environment carries OS/2's own LANG (en_US), which
       names no host locale. Without a multibyte locale from the environment,
       take a UTF-8 one: terminals are assumed to use UTF-8. */
    static const char *const locales[] = {"", "C.UTF-8", "en_US.UTF-8", "UTF-8"};
    for (size_t i = 0; i < sizeof locales / sizeof locales[0]; i++)
        if (setlocale(LC_CTYPE, locales[i]) && MB_CUR_MAX > 1)
            break;
    if (initscr() == NULL)
    {
        fprintf(stderr, "ncurses: initscr() failed\n");
        return 0;
    }

    apply_input_mode();
    /* curses acts on a size change only inside its own input calls, which
       are not used here. */
    struct sigaction resize = {0};
    resize.sa_handler = window_resized;
    sigemptyset(&resize.sa_mask);
    sigaction(SIGWINCH, &resize, NULL);
    wide_output = MB_CUR_MAX > 1;
    keypad(stdscr, TRUE);
    noecho();
    start_color();
    use_default_colors();

    static const short curses_colormap[] = {COLOR_BLACK, COLOR_BLUE,    COLOR_GREEN,  COLOR_CYAN,
                                            COLOR_RED,   COLOR_MAGENTA, COLOR_YELLOW, COLOR_WHITE};

    if (COLORS >= 64)
    { // foreground and background
        for (uint32_t i = 0; i < 8; i++)
        {
            for (uint32_t j = 0; j < 8; j++)
            {
                const int pair = (int)(i | (j << 3));
                init_pair(pair, curses_colormap[i], (j == 0) ? -1 : curses_colormap[j]);
            }
        }
    }
    else if (COLORS >= 8)
    { // just foregrounds
        for (int i = 0; i < 8; i++)
            init_pair(i, curses_colormap[i], COLOR_BLACK);
    }

    // (otherwise, we won't set colors at all.)

    int scrh, scrw;
    getmaxyx(stdscr, scrh, scrw);

    *width = scrw;
    *height = scrh;
    return 1;
}

int lx_host_terminal_resized(int *width, int *height)
{
    if (redirected || !stdscr || !resize_pending)
        return 0;
    resize_pending = 0;
    struct winsize size;
    if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &size) == 0 && size.ws_row && size.ws_col)
        resizeterm(size.ws_row, size.ws_col);
    /* Start from a blank screen and repaint all of it on the next refresh. */
    erase();
    clearok(stdscr, TRUE);
    int rows, columns;
    getmaxyx(stdscr, rows, columns);
    *width = columns;
    *height = rows;
    return 1;
}

void lx_host_terminal_close(void)
{
    restore_mouse_mode();
    if (redirected)
        return;
    if (!stdscr)
        return;
    reset_shell_mode();
    printf("\n");
    fflush(stdout);
    delwin(stdscr);
    stdscr = NULL;
}

void lx_host_terminal_refresh(void)
{
    if (redirected)
    {
        for (int y = 0; y < LOG_ROWS; y++)
        {
            if (!log_dirty[y])
                continue;
            log_dirty[y] = 0;
            int length = LOG_COLUMNS;
            while (length && log_cells[y][length - 1] == ' ')
                length--;
            if (length)
            {
                fwrite(log_cells[y], 1, (size_t)length, stdout);
                fputc('\n', stdout);
            }
        }
        fflush(stdout);
        return;
    }
    refresh();
}

void lx_host_terminal_cursor(int x, int y)
{
    if (redirected)
        return;
    move(y, x);
    refresh();
}

void lx_host_terminal_cells(int x, int y, const uint16_t *cells, int count, int cursor_x,
                            int cursor_y, int commit)
{
    if (redirected)
    {
        for (int i = 0; i < count; i++)
        {
            int row = y + (x + i) / LOG_COLUMNS, column = (x + i) % LOG_COLUMNS;
            if (row < 0 || row >= LOG_ROWS || column < 0)
                continue;
            unsigned char ch = (unsigned char)(cells[i] & 0xff);
            if (ch < ' ' || ch == ASCII_DELETE)
                ch = ' ';
            if (log_cells[row][column] != ch)
            {
                log_cells[row][column] = ch;
                log_dirty[row] = 1;
            }
        }
        if (commit)
            lx_host_terminal_refresh();
        return;
    }
    const uint8_t *src = (const uint8_t *)cells;
    /* A screen larger than the window is clipped at the window's edges. */
    if (y < 0 || y >= LINES || x < 0 || x >= COLS)
        count = 0;
    else if (count > COLS - x)
        count = COLS - x;
    if (count > 0)
        move(y, x);

    for (int i = 0; i < count; i++)
    {
        const uint8_t viochar = *(src++);
        const uint8_t vioattr = *(src++);

        attr_t attr = 0;
        short pair = 0;

        if (COLORS >= 64)
        { // foreground and background
            pair = (short)(((vioattr & TEXT_BACK_MASK) >> 1) | (vioattr & TEXT_FORE_MASK));
        }
        else if (COLORS >= 8)
        { // just foregrounds
            pair = (short)(vioattr & TEXT_FORE_MASK);
        }

        if (vioattr & TEXT_INTENSITY)
            attr |= A_BOLD;
        if (vioattr & TEXT_BLINK)
            attr |= A_BLINK;

        if (wide_output)
        {
            const wchar_t glyph[2] = {cp437_unicode(viochar), 0};
            cchar_t cell;
            setcchar(&cell, glyph, attr, pair, NULL);
            add_wch(&cell);
            continue;
        }

        chtype ch;
        switch (viochar)
        {
            case CP437_HORIZONTAL:
                ch = ACS_HLINE;
                break;
            case CP437_VERTICAL:
                ch = ACS_VLINE;
                break;
            case CP437_DOWN_RIGHT:
                ch = ACS_ULCORNER;
                break;
            case CP437_DOWN_LEFT:
                ch = ACS_URCORNER;
                break;
            case CP437_UP_RIGHT:
                ch = ACS_LLCORNER;
                break;
            case CP437_UP_LEFT:
                ch = ACS_LRCORNER;
                break;
            default:
                ch = viochar < CP437_CONTROL_COUNT || viochar == ASCII_DELETE
                         ? control_glyph(viochar)
                         : (chtype)viochar;
                break;
        }

        addch(ch | attr | COLOR_PAIR(pair));
    }

    move(cursor_y, cursor_x);

    if (commit)
        refresh();
}
