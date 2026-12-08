/* Public domain. No rights reserved. Wholly AI-authored. */
#ifndef TWOINE_HOST_TERMINAL_H
#define TWOINE_HOST_TERMINAL_H
#include <stdint.h>
int lx_host_terminal_open(int *width, int *height);
void lx_host_terminal_close(void);
/* Whether the terminal's size changed since the last call; if so, store the
   new size. The screen is then blank: the caller draws its cells again. A
   waiting lx_host_terminal_read_key or lx_host_terminal_read_mouse returns 0
   when a size change interrupts it. */
int lx_host_terminal_resized(int *width, int *height);
void lx_host_terminal_refresh(void);
void lx_host_terminal_flush_input(void);
/* Binary input delivers every key to the reader, including the control keys
   the terminal otherwise acts on (interrupt, suspend, flow control). */
void lx_host_terminal_binary_input(int enabled);
/* Return one input byte, or -1 at EOF/when nonblocking input is unavailable. */
int lx_host_terminal_read_input(int wait);

/* One key press, decoded from the terminal's input sequences. */
enum
{
    /* A character key: `character` holds its byte. */
    LX_TERMINAL_KEY_CHARACTER,
    LX_TERMINAL_KEY_UP,
    LX_TERMINAL_KEY_DOWN,
    LX_TERMINAL_KEY_LEFT,
    LX_TERMINAL_KEY_RIGHT,
    LX_TERMINAL_KEY_HOME,
    LX_TERMINAL_KEY_END,
    LX_TERMINAL_KEY_PAGE_UP,
    LX_TERMINAL_KEY_PAGE_DOWN,
    LX_TERMINAL_KEY_INSERT,
    LX_TERMINAL_KEY_DELETE,
    /* F1 to F12 are consecutive. */
    LX_TERMINAL_KEY_F1,
    LX_TERMINAL_KEY_F12 = LX_TERMINAL_KEY_F1 + 11
};

/* Modifiers the terminal reported with the key. */
enum
{
    LX_TERMINAL_SHIFT = 1,
    LX_TERMINAL_ALT = 2,
    LX_TERMINAL_CTRL = 4
};

typedef struct
{
    int code;
    unsigned char character;
    unsigned modifiers;
} LxTerminalKey;

/* Read one key. Returns 0 at EOF/when nonblocking input is unavailable. Shares
   the input stream with lx_host_terminal_read_input. Keys and mouse events
   arrive on one stream; each is queued for its own reader, and the two
   readers may be different threads. */
int lx_host_terminal_read_key(int wait, LxTerminalKey *key);

/* Buttons held down in a mouse event. */
enum
{
    LX_TERMINAL_BUTTON_LEFT = 1,
    LX_TERMINAL_BUTTON_RIGHT = 2,
    LX_TERMINAL_BUTTON_MIDDLE = 4
};

/* Which mouse events the terminal reports. */
enum
{
    LX_TERMINAL_MOUSE_OFF,
    /* Button presses and releases, and movement while a button is down. */
    LX_TERMINAL_MOUSE_BUTTONS,
    /* Also movement with no button down. */
    LX_TERMINAL_MOUSE_MOTION
};

/* One mouse event: the pointer's character cell (from 0), the buttons down
   after the event and whether the pointer moved. */
typedef struct
{
    int x, y;
    unsigned buttons;
    int moved;
} LxTerminalMouse;

/* Select the mouse reporting mode. Returns 0 when input or output is not a
   terminal, which has no mouse. */
int lx_host_terminal_mouse(int mode);
/* Read one mouse event. Returns 0 at EOF/when nonblocking input is unavailable. */
int lx_host_terminal_read_mouse(int wait, LxTerminalMouse *event);
/* The number of mouse events waiting, and the most the queue holds. */
int lx_host_terminal_mouse_pending(int *capacity);
void lx_host_terminal_flush_mouse(void);
void lx_host_terminal_cursor(int x, int y);
/* Cells contain a PC character byte followed by its color/attribute byte. */
void lx_host_terminal_cells(int x, int y, const uint16_t *cells, int count, int cursor_x,
                            int cursor_y, int commit);
#endif
