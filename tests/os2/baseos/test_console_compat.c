/* Public domain. No rights reserved. Wholly AI-authored. */
/* posix_openpt and cfmakeraw: the mouse checks run on a pseudo-terminal. */
#define _XOPEN_SOURCE 700
#define _DEFAULT_SOURCE 1
#define _DARWIN_C_SOURCE 1
#include "os2/include/bseerr.h"
#include "os2/include/bsedos.h"
#include "os2/include/bsedos16.h"
#include "os2/include/bsesub.h"
#include "emulator/runtime.h"
#include <dlfcn.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <termios.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define CHECK(test)                                                                                \
    do                                                                                             \
    {                                                                                              \
        if (!(test))                                                                               \
        {                                                                                          \
            fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #test);                             \
            exit(1);                                                                               \
        }                                                                                          \
    } while (0)
#define LOAD(module, function)                                                                     \
    __typeof__(function) *call_##function = dlsym(module, #function);                              \
    CHECK(call_##function)

/* Terminal input sequences arrive as the OS/2 key they stand for. */
static void special_keys(__typeof__(KbdCharIn) *call_KbdCharIn,
                         __typeof__(KbdStringIn) *call_KbdStringIn)
{
    static const struct
    {
        const char *input;
        UCHAR character, scan, status;
        USHORT state;
    } keys[] = {
        {"a", 'a', 0x1e, 0x40, 0},
        {"Q", 'Q', 0x10, 0x40, 0},
        {"5", '5', 0x06, 0x40, 0},
        {" ", ' ', 0x39, 0x40, 0},
        {"\x7f", 0x08, 0x0e, 0x40, 0},
        {"\t", '\t', 0x0f, 0x40, 0},
        {"\x01", 0x01, 0x1e, 0x40, KBDSTF_CONTROL},
        {"\x1b[A", 0xe0, 0x48, 0x42, 0},
        {"\x1bOB", 0xe0, 0x50, 0x42, 0},
        {"\x1b[H", 0xe0, 0x47, 0x42, 0},
        {"\x1b[4~", 0xe0, 0x4f, 0x42, 0},
        {"\x1b[5~", 0xe0, 0x49, 0x42, 0},
        {"\x1b[3~", 0xe0, 0x53, 0x42, 0},
        {"\x1b[1;5C", 0xe0, 0x74, 0x42, KBDSTF_CONTROL},
        {"\x1b[1;3D", 0x00, 0x9b, 0x40, KBDSTF_ALT},
        {"\x1b[1;2A", 0xe0, 0x48, 0x42, KBDSTF_LEFTSHIFT},
        {"\x1bOP", 0x00, 0x3b, 0x40, 0},
        {"\x1bOR", 0x00, 0x3d, 0x40, 0},
        {"\x1b[[C", 0x00, 0x3d, 0x40, 0},
        {"\x1b[21~", 0x00, 0x44, 0x40, 0},
        {"\x1b[24~", 0x00, 0x86, 0x40, 0},
        {"\x1b[1;2P", 0x00, 0x54, 0x40, KBDSTF_LEFTSHIFT},
        {"\x1b[15;5~", 0x00, 0x62, 0x40, KBDSTF_CONTROL},
        {"\x1b[23;3~", 0x00, 0x8b, 0x40, KBDSTF_ALT},
        {"\x1b[Z", 0x00, 0x0f, 0x40, KBDSTF_LEFTSHIFT},
        {"\x1bx", 0x00, 0x2d, 0x40, KBDSTF_ALT},
        {"\x1b" "1", 0x00, 0x78, 0x40, KBDSTF_ALT},
        {"\x1b", 0x1b, 0x01, 0x40, 0},
        /* An unrecognised sequence is skipped. */
        {"\x1b[99~z", 'z', 0x2c, 0x40, 0},
    };
    int saved = dup(STDIN_FILENO);
    CHECK(saved >= 0);
    for (size_t i = 0; i < sizeof keys / sizeof keys[0]; i++)
    {
        int input[2];
        CHECK(pipe(input) == 0);
        size_t length = strlen(keys[i].input);
        CHECK(write(input[1], keys[i].input, length) == (ssize_t)length);
        close(input[1]);
        CHECK(dup2(input[0], STDIN_FILENO) >= 0);
        close(input[0]);
        KBDKEYINFO key;
        CHECK(!call_KbdCharIn(&key, 1, 0));
        if (key.chChar != keys[i].character || key.chScan != keys[i].scan ||
            key.fbStatus != keys[i].status || key.fsState != keys[i].state)
        {
            fprintf(stderr, "key %zu: char %02x scan %02x status %02x state %04x\n", i, key.chChar,
                    key.chScan, key.fbStatus, key.fsState);
            exit(1);
        }
        CHECK(!call_KbdCharIn(&key, 1, 0) && !key.fbStatus);
    }
    /* Keys that type nothing are left out of a line. */
    int input[2];
    CHECK(pipe(input) == 0);
    CHECK(write(input[1], "a\x1b[Ab\n", 6) == 6);
    close(input[1]);
    CHECK(dup2(input[0], STDIN_FILENO) >= 0);
    close(input[0]);
    STRINGINBUF length = {8, 0};
    CHAR bytes[8] = {0};
    CHECK(!call_KbdStringIn(bytes, &length, 1, 0) && length.cchIn == 2);
    CHECK(bytes[0] == 'a' && bytes[1] == 'b' && bytes[2] == '\r');
    CHECK(dup2(saved, STDIN_FILENO) >= 0);
    close(saved);
}

static void keyboard(void *module)
{
    LOAD(module, KbdGetStatus);
    LOAD(module, KbdSetStatus);
    LOAD(module, KbdGetCp);
    LOAD(module, KbdSetCp);
    LOAD(module, KbdFlushBuffer);
    LOAD(module, KbdPeek);
    LOAD(module, KbdCharIn);
    LOAD(module, KbdStringIn);

    struct
    {
        USHORT before;
        KBDINFO info;
        USHORT after;
    } output = {0xa55a, {10}, 0x5aa5};

    CHECK(sizeof(KBDINFO) == 10);
    CHECK(!call_KbdGetStatus(&output.info, 0));
    CHECK(output.before == 0xa55a && output.after == 0x5aa5);
    CHECK(output.info.cb == 10 && output.info.chTurnAround == '\r');
    output.info.fsMask = 3;
    CHECK(call_KbdSetStatus(&output.info, 0) == ERROR_KBD_INVALID_ECHO_MASK);
    output.info.fsMask = 12;
    CHECK(call_KbdSetStatus(&output.info, 0) == ERROR_KBD_INVALID_INPUT_MASK);
    output.info.fsMask = 0x004a;
    output.info.chTurnAround = ';';
    CHECK(!call_KbdSetStatus(&output.info, 0));
    CHECK(!call_KbdGetStatus(&output.info, 0));
    CHECK(output.info.fsMask == 10 && output.info.chTurnAround == ';');
    USHORT cp;
    CHECK(!call_KbdSetCp(0, 850, 0));
    CHECK(!call_KbdGetCp(0, &cp, 0) && cp == 850);
    CHECK(call_KbdSetCp(0, 999, 0) == ERROR_KBD_INVALID_CODEPAGE);
    CHECK(!call_KbdGetCp(0, &cp, 0) && cp == 850);
    CHECK(call_KbdFlushBuffer(1) == ERROR_KBD_INVALID_HANDLE);
    CHECK(!call_KbdFlushBuffer(0));
    int input[2];
    CHECK(pipe(input) == 0);
    CHECK(write(input[1], "AB\nCD", 5) == 5);
    close(input[1]);
    int saved = dup(STDIN_FILENO);
    CHECK(saved >= 0 && dup2(input[0], STDIN_FILENO) >= 0);
    close(input[0]);
    KBDKEYINFO key;
    CHECK(!call_KbdPeek(&key, 0) && key.chChar == 'A' && (key.fbStatus & 0x40));
    CHECK(!call_KbdPeek(&key, 0) && key.chChar == 'A');
    CHECK(!call_KbdCharIn(&key, 1, 0) && key.chChar == 'A');
    CHECK(!call_KbdPeek(&key, 0) && key.chChar == 'B');
    CHECK(!call_KbdFlushBuffer(0));
    CHECK(!call_KbdCharIn(&key, 1, 0) && key.chChar == '\r');
    STRINGINBUF length = {1, 0};
    CHAR bytes[2] = {0, 0x55};
    CHECK(!call_KbdStringIn(bytes, &length, 1, 0) && length.cchIn == 1 && bytes[0] == 'C');
    CHECK(bytes[1] == 0x55);
    CHECK(!call_KbdCharIn(&key, 1, 0) && key.chChar == 'D');
    CHECK(!call_KbdPeek(&key, 0) && !key.fbStatus);
    CHECK(dup2(saved, STDIN_FILENO) >= 0);
    close(saved);
    special_keys(call_KbdCharIn, call_KbdStringIn);
    LOAD(module, KbdXlate);
    CHECK(sizeof(KBDTRANS) == 18);
    KBDTRANS translate = {0};
    translate.chScan = 0x21;
    CHECK(!call_KbdXlate(&translate, 0) && translate.chChar == 'f' && translate.fsXlate == 1);
    translate.fsState = KBDSTF_LEFTSHIFT;
    CHECK(!call_KbdXlate(&translate, 0) && translate.chChar == 'F');
    translate.fsState = KBDSTF_LEFTSHIFT | KBDSTF_CAPSLOCK_ON;
    CHECK(!call_KbdXlate(&translate, 0) && translate.chChar == 'f');
    translate.fsState = KBDSTF_CONTROL;
    CHECK(!call_KbdXlate(&translate, 0) && translate.chChar == 0x06);
    translate.fsState = KBDSTF_ALT;
    CHECK(!call_KbdXlate(&translate, 0) && translate.chChar == 0);
    translate.fsState = KBDSTF_RIGHTSHIFT;
    translate.chScan = 0x03;
    CHECK(!call_KbdXlate(&translate, 0) && translate.chChar == '@');
    translate.chScan = 0x48;
    CHECK(!call_KbdXlate(&translate, 0) && translate.chChar == 0);
    CHECK(call_KbdXlate(&translate, 1) == ERROR_KBD_INVALID_HANDLE);
}

/* Read what the session wrote to its terminal, for up to a second. */
static size_t terminal_output(int master, char *text, size_t capacity)
{
    size_t length = 0;
    struct pollfd output = {master, POLLIN, 0};
    while (length + 1 < capacity && poll(&output, 1, length ? 50 : 1000) > 0)
    {
        ssize_t count = read(master, text + length, capacity - 1 - length);
        if (count <= 0)
            break;
        length += (size_t)count;
    }
    text[length] = 0;
    return length;
}

static void terminal_input(int master, const char *text)
{
    size_t length = strlen(text);
    CHECK(write(master, text, length) == (ssize_t)length);
}

/* Without a terminal there is no mouse: MouOpen reports no device, issues no
   handle and leaves the caller's handle untouched, and every other entry
   rejects its handle. On a terminal, its mouse reports arrive as events. */
static void mouse(void *module)
{
    LOAD(module, MouOpen);
    LOAD(module, MouClose);
    LOAD(module, MouFlushQue);
    LOAD(module, MouGetNumQueEl);
    LOAD(module, MouSetEventMask);
    LOAD(module, MouSetScaleFact);
    LOAD(module, MouRemovePtr);
    LOAD(module, MouGetPtrPos);
    LOAD(module, MouReadEventQue);
    LOAD(module, KbdCharIn);

    CHECK(sizeof(MOUEVENTINFO) == 10 && sizeof(MOUQUEINFO) == 4 && sizeof(PTRLOC) == 4);
    CHECK(sizeof(NOPTRRECT) == 8 && sizeof(SCALEFACT) == 4);
    int saved_input = dup(STDIN_FILENO), saved_output = dup(STDOUT_FILENO);
    int nothing = open("/dev/null", O_RDWR);
    CHECK(saved_input >= 0 && saved_output >= 0 && nothing >= 0);
    CHECK(dup2(nothing, STDIN_FILENO) >= 0);
    HMOU handle = 0x5aa5;
    CHECK(call_MouOpen(NULL, &handle) == ERROR_MOUSE_NO_DEVICE && handle == 0x5aa5);
    CHECK(call_MouClose(0) == ERROR_MOUSE_INV_HANDLE);
    CHECK(call_MouFlushQue(0) == ERROR_MOUSE_INV_HANDLE);
    MOUQUEINFO queue = {0x1111, 0x2222};
    CHECK(call_MouGetNumQueEl(&queue, 0) == ERROR_MOUSE_INV_HANDLE);
    CHECK(queue.cEvents == 0x1111 && queue.cmaxEvents == 0x2222);
    USHORT mask = 0x007f;
    CHECK(call_MouSetEventMask(&mask, 0) == ERROR_MOUSE_INV_HANDLE);
    SCALEFACT scale = {1, 1};
    CHECK(call_MouSetScaleFact(&scale, 0) == ERROR_MOUSE_INV_HANDLE);
    NOPTRRECT area = {0, 0, 24, 79};
    CHECK(call_MouRemovePtr(&area, 0) == ERROR_MOUSE_INV_HANDLE);
    PTRLOC position = {0x3333, 0x4444};
    CHECK(call_MouGetPtrPos(&position, 0) == ERROR_MOUSE_INV_HANDLE);
    CHECK(position.row == 0x3333 && position.col == 0x4444);
    MOUEVENTINFO event = {0x5555, 0, 0, 0};
    USHORT wait = 0;
    CHECK(call_MouReadEventQue(&event, &wait, 0) == ERROR_MOUSE_INV_HANDLE);
    CHECK(event.fs == 0x5555);

    /* A pseudo-terminal stands for the user's terminal. */
    int master = posix_openpt(O_RDWR | O_NOCTTY);
    CHECK(master >= 0 && !grantpt(master) && !unlockpt(master));
    int terminal = open(ptsname(master), O_RDWR | O_NOCTTY);
    CHECK(terminal >= 0);
    struct termios mode;
    CHECK(!tcgetattr(terminal, &mode));
    cfmakeraw(&mode);
    CHECK(!tcsetattr(terminal, TCSANOW, &mode));
    fflush(stdout);
    CHECK(dup2(terminal, STDIN_FILENO) >= 0 && dup2(terminal, STDOUT_FILENO) >= 0);
    close(terminal);

    char written[128];
    CHECK(!call_MouOpen(NULL, &handle) && handle == 1);
    CHECK(terminal_output(master, written, sizeof written));
    CHECK(strstr(written, "\033[?1003h") && strstr(written, "\033[?1006h"));
    CHECK(call_MouReadEventQue(&event, &wait, 0) == ERROR_MOUSE_INV_HANDLE);
    CHECK(!call_MouReadEventQue(&event, &wait, handle) && !event.fs && !event.time);
    CHECK(!call_MouGetNumQueEl(&queue, handle) && !queue.cEvents && queue.cmaxEvents == 64);

    /* Left press, drag, release; right press and release; a wheel notch. */
    terminal_input(master, "\033[<0;11;6M\033[<32;12;6M\033[<0;12;6m\033[<2;1;1M\033[<2;1;1m");
    terminal_input(master, "\033[<65;1;1M");
    wait = 1;
    CHECK(!call_MouReadEventQue(&event, &wait, handle));
    CHECK(event.fs == MOUSE_BN1_DOWN && event.row == 5 && event.col == 10 && event.time);
    CHECK(!call_MouGetPtrPos(&position, handle) && position.row == 5 && position.col == 10);
    CHECK(!call_MouReadEventQue(&event, &wait, handle));
    CHECK(event.fs == MOUSE_MOTION_WITH_BN1_DOWN && event.row == 5 && event.col == 11);
    CHECK(!call_MouReadEventQue(&event, &wait, handle) && !event.fs && event.time);
    CHECK(!call_MouReadEventQue(&event, &wait, handle));
    CHECK(event.fs == MOUSE_BN2_DOWN && !event.row && !event.col);
    CHECK(!call_MouReadEventQue(&event, &wait, handle) && !event.fs && event.time);
    KBDKEYINFO key;
    CHECK(!call_KbdCharIn(&key, 0, 0) && key.chChar == 0xe0 && key.chScan == 0x50);

    /* The mask leaves the drag out; the terminal then reports buttons only. */
    mask = MOUSE_BN1_DOWN;
    CHECK(!call_MouSetEventMask(&mask, handle));
    CHECK(terminal_output(master, written, sizeof written));
    CHECK(strstr(written, "\033[?1003l") && strstr(written, "\033[?1002h"));
    mask = 0x0080;
    CHECK(call_MouSetEventMask(&mask, handle) == ERROR_MOUSE_INV_PARMS);
    terminal_input(master, "\033[<0;3;4M\033[<32;4;4M\033[<0;4;4m");
    CHECK(!call_MouReadEventQue(&event, &wait, handle));
    CHECK(event.fs == MOUSE_BN1_DOWN && event.row == 3 && event.col == 2);
    CHECK(!call_MouReadEventQue(&event, &wait, handle) && !event.fs && event.col == 3);
    CHECK(!call_MouSetScaleFact(&scale, handle) && !call_MouRemovePtr(&area, handle));
    terminal_input(master, "\033[<0;1;1M");
    wait = 0;
    struct pollfd pending = {STDIN_FILENO, POLLIN, 0};
    CHECK(poll(&pending, 1, 1000) == 1);
    CHECK(!call_MouFlushQue(handle));
    CHECK(!call_MouReadEventQue(&event, &wait, handle) && !event.fs && !event.time);
    CHECK(!call_MouClose(handle));
    CHECK(terminal_output(master, written, sizeof written) && strstr(written, "\033[?1002l"));
    CHECK(call_MouClose(handle) == ERROR_MOUSE_INV_HANDLE);

    fflush(stdout);
    CHECK(dup2(saved_input, STDIN_FILENO) >= 0 && dup2(saved_output, STDOUT_FILENO) >= 0);
    close(saved_input);
    close(saved_output);
    close(nothing);
    close(master);
}

/* Discard what the session draws, so its terminal never fills up. */
static void *drain_terminal(void *argument)
{
    int master = *(int *)argument;
    char bytes[4096];
    while (read(master, bytes, sizeof bytes) > 0)
    {
    }
    return NULL;
}

static void resize_terminal(int master, unsigned short columns, unsigned short rows)
{
    struct winsize size = {rows, columns, 0, 0};
    CHECK(!ioctl(master, TIOCSWINSZ, &size));
    /* The pseudo-terminal is not this process's controlling terminal, so the
       kernel sends no SIGWINCH for it. */
    CHECK(!raise(SIGWINCH));
}

/* The screen follows the terminal window: a program that asks for the mode
   gets the window's current size and keeps what it had drawn, and a mode the
   program set itself stays. Runs in a child process, whose curses terminal
   does not disturb the redirected-output checks. */
static void window_size(void *module)
{
    fflush(NULL);
    pid_t child = fork();
    CHECK(child >= 0);
    if (child)
    {
        int status = 0;
        CHECK(waitpid(child, &status, 0) == child);
        CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0);
        return;
    }
    LOAD(module, VioGetMode);
    LOAD(module, VioSetMode);
    LOAD(module, VioWrtTty);
    LOAD(module, VioReadCharStr);
    LOAD(module, VioWrtNCell);
    LOAD(module, KbdCharIn);

    int master = posix_openpt(O_RDWR | O_NOCTTY);
    CHECK(master >= 0 && !grantpt(master) && !unlockpt(master));
    int terminal = open(ptsname(master), O_RDWR | O_NOCTTY);
    CHECK(terminal >= 0);
    struct winsize size = {24, 80, 0, 0};
    CHECK(!ioctl(master, TIOCSWINSZ, &size));
    pthread_t drain;
    CHECK(!pthread_create(&drain, NULL, drain_terminal, &master));
    CHECK(!setenv("TERM", "xterm", 1));
    CHECK(dup2(terminal, STDIN_FILENO) >= 0 && dup2(terminal, STDOUT_FILENO) >= 0);
    close(terminal);

    VIOMODEINFO mode = {sizeof(VIOMODEINFO)};
    CHECK(!call_VioGetMode(&mode, 0) && mode.col == 80 && mode.row == 24);
    CHECK(!call_VioWrtTty("hello", 5, 0));

    /* A larger window: the next mode query reports it, with the text kept. */
    resize_terminal(master, 100, 30);
    KBDKEYINFO key;
    CHECK(!call_KbdCharIn(&key, 1, 0) && !key.fbStatus);
    CHECK(!call_VioGetMode(&mode, 0) && mode.col == 100 && mode.row == 30);
    char text[5];
    USHORT length = sizeof text;
    CHECK(!call_VioReadCharStr(text, &length, 0, 0, 0) && !memcmp(text, "hello", 5));
    BYTE cell[2] = {'x', 7};
    CHECK(!call_VioWrtNCell(cell, 1, 29, 99, 0));

    /* A smaller window: until the program asks, its screen keeps its size and
       is drawn clipped; then it shrinks, keeping the cells that still fit. */
    resize_terminal(master, 60, 20);
    CHECK(!call_VioWrtNCell(cell, 1, 29, 99, 0));
    CHECK(!call_VioGetMode(&mode, 0) && mode.col == 60 && mode.row == 20);
    CHECK(call_VioWrtNCell(cell, 1, 29, 0, 0) == ERROR_VIO_ROW);
    length = sizeof text;
    CHECK(!call_VioReadCharStr(text, &length, 0, 0, 0) && !memcmp(text, "hello", 5));

    /* A mode the program sets stays when the window changes, and cannot
       exceed the window. */
    mode.col = 40;
    mode.row = 10;
    CHECK(!call_VioSetMode(&mode, 0));
    resize_terminal(master, 90, 28);
    CHECK(!call_VioGetMode(&mode, 0) && mode.col == 40 && mode.row == 10);
    mode.col = 91;
    CHECK(call_VioSetMode(&mode, 0) == ERROR_VIO_MODE);
    mode.col = 90;
    mode.row = 28;
    CHECK(!call_VioSetMode(&mode, 0));
    resize_terminal(master, 70, 22);
    CHECK(!call_VioGetMode(&mode, 0) && mode.col == 70 && mode.row == 22);
    fflush(NULL);
    _exit(0);
}

static void video(void *module)
{
    LOAD(module, VioGetMode);
    LOAD(module, VioSetMode);
    LOAD(module, VioGetConfig);
    LOAD(module, VioGetAnsi);
    LOAD(module, VioSetCp);
    LOAD(module, VioGetCp);
    LOAD(module, VioWrtTty);
    LOAD(module, VioReadCellStr);
    LOAD(module, VioScrollUp);
    LOAD(module, VioGetCurPos);
    LOAD(module, VioGetCurType);
    LOAD(module, VioSetCurType);
    LOAD(module, VioReadCharStr);
    LOAD(module, VioScrollDn);
    CHECK(sizeof(VIOCONFIGINFO) == 32);

    struct
    {
        USHORT before;
        unsigned char bytes[34];
        USHORT after;
    } output;

    memset(&output, 0xcc, sizeof(output));
    VIOMODEINFO *mode = (VIOMODEINFO *)output.bytes;
    mode->cb = 12;
    CHECK(!call_VioGetMode(mode, 0));
    CHECK(output.before == 0xcccc && output.after == 0xcccc);
    for (unsigned i = 12; i < 34; i++)
        CHECK(output.bytes[i] == 0xcc);
    VIOCONFIGINFO config;
    memset(&config, 0xcc, sizeof(config));
    config.cb = 10;
    CHECK(!call_VioGetConfig(0, &config, 0));
    CHECK(config.adapter == 3 && config.display == 4 && config.cbMemory == 262144);
    for (unsigned i = 10; i < sizeof(config); i++)
        CHECK(((unsigned char *)&config)[i] == 0xcc);
    USHORT cp, ansi;
    CHECK(!call_VioGetAnsi(&ansi, 0) && ansi == 0);
    CHECK(!call_VioSetCp(0, 850, 0));
    CHECK(!call_VioGetCp(0, &cp, 0) && cp == 850);
    CHECK(call_VioSetCp(0, 999, 0) == ERROR_VIO_BAD_CP);
    mode->col = 8;
    mode->row = 2;
    CHECK(!call_VioSetMode(mode, 0));
    CHECK(!call_VioWrtTty("AB\bC\r\nD\tE", 9, 0));
    USHORT row, column;
    CHECK(!call_VioGetCurPos(&row, &column, 0) && row == 1 && column == 1);
    unsigned char cells[32];
    USHORT length = sizeof(cells);
    CHECK(!call_VioReadCellStr((PCH)cells, &length, 0, 0, 0));
    CHECK(length == 32 && cells[0] == 'D' && cells[16] == 'E');
    UCHAR blank[2] = {' ', 7};
    CHECK(!call_VioScrollUp(0, 0, 1, 7, 1, blank, 0));
    length = sizeof(cells);
    CHECK(!call_VioReadCellStr((PCH)cells, &length, 0, 0, 0));
    CHECK(cells[0] == 'E' && cells[16] == ' ');
    CHECK(!call_VioScrollUp(0, 0, 0, 0, 0, blank, 0));
    length = 2;
    CHECK(!call_VioReadCellStr((PCH)cells, &length, 0, 0, 0) && cells[0] == ' ');
    VIOCURSORINFO cursor = {1, 2, 3, 0xffff}, actual;
    CHECK(!call_VioSetCurType(&cursor, 0));
    CHECK(!call_VioGetCurType(&actual, 0) && !memcmp(&actual, &cursor, sizeof(cursor)));
    CHECK(!call_VioSetMode(mode, 0));
    CHECK(!call_VioWrtTty("12345678ABCDEFG", 15, 0));
    CHECK(!call_VioScrollDn(0, 2, 1, 4, 1, blank, 0));
    CHAR text[20];
    memset(text, 0xcc, sizeof(text));
    length = sizeof(text);
    CHECK(!call_VioReadCharStr(text, &length, 0, 0, 0) && length == 16);
    CHECK(!memcmp(text, "12   678AB345FG ", 16));
    CHECK((unsigned char)text[16] == 0xcc);
    CHECK(!call_VioScrollDn(1, 7, 1, 7, 0, blank, 0));
    CHECK(call_VioReadCharStr(text, &length, 2, 0, 0) == ERROR_VIO_ROW);
    LOAD(module, VioWrtNAttr);
    LOAD(module, VioSetAnsi);
    LOAD(module, VioSetState);
    CHECK(!call_VioSetMode(mode, 0));
    CHECK(!call_VioWrtTty("XYZ", 3, 0));
    BYTE attribute = 0x1e;
    CHECK(!call_VioWrtNAttr(&attribute, 2, 0, 1, 0));
    length = 8;
    CHECK(!call_VioReadCellStr((PCH)cells, &length, 0, 0, 0));
    CHECK(cells[0] == 'X' && cells[1] == 0x07 && cells[2] == 'Y' && cells[3] == 0x1e);
    CHECK(cells[4] == 'Z' && cells[5] == 0x1e && cells[7] == 0x07);
    CHECK(call_VioWrtNAttr(&attribute, 1, 0xffff, 0, 0) == ERROR_VIO_ROW);
    CHECK(call_VioWrtNAttr(&attribute, 1, 0, 0, 1) == ERROR_VIO_INVALID_HANDLE);
    CHECK(!call_VioSetAnsi(0, 0) && !call_VioSetAnsi(1, 0));
    CHECK(call_VioSetAnsi(2, 0) == ERROR_VIO_INVALID_PARMS);
    CHECK(!call_VioGetAnsi(&ansi, 0) && ansi == 0);
    VIOINTENSITY intensity = {sizeof(VIOINTENSITY), VIO_STATE_INTENSITY, 1};
    CHECK(sizeof(VIOINTENSITY) == 6 && !call_VioSetState(&intensity, 0));
    intensity.fs = 2;
    CHECK(call_VioSetState(&intensity, 0) == ERROR_VIO_INVALID_PARMS);
    intensity.cb = 4;
    CHECK(call_VioSetState(&intensity, 0) == ERROR_VIO_INVALID_LENGTH);
    intensity.type = VIO_STATE_PALETTE;
    CHECK(call_VioSetState(&intensity, 0) == ERROR_VIO_INVALID_PARMS);
    CHECK(call_VioSetState(&intensity, 1) == ERROR_VIO_INVALID_HANDLE);
}

static void nls(void *module)
{
    LOAD(module, Dos16GetCollate);
    LOAD(module, Dos16CaseMap);
    LOAD(module, Dos16GetCtryInfo);
    LOAD(module, DosQueryCollate);
    COUNTRYCODE16 country = {1, 437};
    unsigned char weights[258];
    memset(weights, 0xcc, sizeof(weights));
    USHORT length;
    CHECK(call_Dos16GetCollate(16, &country, (PCHAR)weights + 1, &length) ==
          ERROR_NLS_TABLE_TRUNCATED);
    CHECK(length == 256 && weights[0] == 0xcc && weights[17] == 0xcc);
    CHECK(!call_Dos16GetCollate(256, &country, (PCHAR)weights + 1, &length));
    CHECK(weights[0] == 0xcc && weights[257] == 0xcc);
    CHECK(weights['a' + 1] == weights['A' + 1]);
    CHECK(weights[0x82 + 1] == 'E' && weights[0x81 + 1] == 'U');
    COUNTRYCODE country32 = {1, 437};

    struct
    {
        ULONG before, length, after;
    } actual32 = {0xa55aa55a, 0, 0x5aa55aa5};

    unsigned char copy[258];
    memset(copy, 0xcc, sizeof(copy));
    CHECK(!call_DosQueryCollate(256, &country32, (PCHAR)copy + 1, &actual32.length));
    CHECK(actual32.before == 0xa55aa55a && actual32.after == 0x5aa55aa5 && actual32.length == 256);
    CHECK(!memcmp(copy, weights, sizeof(copy)));
    unsigned char string[] = {'a', 0x81, 0x82, 0xa4};
    CHECK(!call_Dos16CaseMap(sizeof(string), &country, (PCHAR)string));
    CHECK(string[0] == 'A' && string[1] == 0x9a && string[2] == 'E' && string[3] == 0xa5);
    country.codepage = 850;
    string[0] = 0x82;
    CHECK(!call_Dos16CaseMap(1, &country, (PCHAR)string) && string[0] == 0x90);
    country.country = 99;
    CHECK(call_Dos16GetCollate(256, &country, (PCHAR)weights, &length) == ERROR_NLS_NO_CTRY_CODE);
    country.country = 1;
    country.codepage = 999;
    CHECK(call_Dos16GetCollate(256, &country, (PCHAR)weights, &length) ==
          ERROR_CODE_PAGE_NOT_FOUND);
    country.codepage = 437;

    struct
    {
        unsigned char before;
        unsigned char bytes[38];
        unsigned char after;
    } output;

    memset(&output, 0xcc, sizeof(output));
    CHECK(!call_Dos16GetCtryInfo(6, &country, (PCOUNTRYINFO16)output.bytes, &length));
    CHECK(length == 38 && output.before == 0xcc && output.after == 0xcc);
    for (unsigned i = 6; i < 38; i++)
        CHECK(output.bytes[i] == 0xcc);
}

/* DOSCALLS implements the DBCS vector once; NLS exports it by forwarding. The
   request is a COUNTRYCODE of two ULONGs (two USHORTs for the 16-bit entry),
   0 selects the default, and the SBCS code pages return only zeros. */
static void dbcs(void *module)
{
    LOAD(module, DosQueryDBCSEnv);
    LOAD(module, Dos16GetDBCSEv);
    unsigned char vector[12];
    COUNTRYCODE request = {0, 0};
    memset(vector, 0xcc, sizeof(vector));
    CHECK(!call_DosQueryDBCSEnv(sizeof(vector), &request, (PCHAR)vector));
    for (unsigned i = 0; i < sizeof(vector); i++)
        CHECK(vector[i] == 0);
    request = (COUNTRYCODE){1, 0};
    CHECK(!call_DosQueryDBCSEnv(sizeof(vector), &request, (PCHAR)vector));
    request = (COUNTRYCODE){1, 850};
    CHECK(!call_DosQueryDBCSEnv(sizeof(vector), &request, (PCHAR)vector));
    request = (COUNTRYCODE){0, 437};
    memset(vector, 0xcc, sizeof(vector));
    CHECK(!call_DosQueryDBCSEnv(4, &request, (PCHAR)vector));
    CHECK(!vector[0] && !vector[3] && vector[4] == 0xcc);
    CHECK(!call_DosQueryDBCSEnv(0, &request, NULL));
    request = (COUNTRYCODE){99, 0};
    CHECK(call_DosQueryDBCSEnv(sizeof(vector), &request, (PCHAR)vector) == ERROR_NLS_NO_CTRY_CODE);
    request = (COUNTRYCODE){0, 999};
    CHECK(call_DosQueryDBCSEnv(sizeof(vector), &request, (PCHAR)vector) ==
          ERROR_CODE_PAGE_NOT_FOUND);
    CHECK(call_DosQueryDBCSEnv(sizeof(vector), NULL, (PCHAR)vector) == ERROR_INVALID_PARAMETER);
    CHECK(call_DosQueryDBCSEnv(sizeof(vector), &request, NULL) == ERROR_CODE_PAGE_NOT_FOUND);
    request = (COUNTRYCODE){0, 0};
    CHECK(call_DosQueryDBCSEnv(sizeof(vector), &request, NULL) == ERROR_INVALID_PARAMETER);

    COUNTRYCODE16 request16 = {1, 437};
    memset(vector, 0xcc, sizeof(vector));
    CHECK(!call_Dos16GetDBCSEv(4, &request16, (PCHAR)vector));
    CHECK(!vector[0] && !vector[3] && vector[4] == 0xcc);
    request16 = (COUNTRYCODE16){99, 0};
    CHECK(call_Dos16GetDBCSEv(4, &request16, (PCHAR)vector) == ERROR_NLS_NO_CTRY_CODE);
    request16 = (COUNTRYCODE16){0, 999};
    CHECK(call_Dos16GetDBCSEv(4, &request16, (PCHAR)vector) == ERROR_CODE_PAGE_NOT_FOUND);
    CHECK(call_Dos16GetDBCSEv(4, NULL, (PCHAR)vector) == ERROR_INVALID_PARAMETER);
}

int main(int argc, char **argv)
{
    CHECK(argc == 2);
    /* Referencing the process state links lib2ine at startup: its TLS must be
       in the static block before the DLLs that use it are opened. */
    GProcessState.process_codepage = 0;
    /* DOSCALLS implements the entries that KBDCALLS, MOUCALLS, VIOCALLS and NLS
       forward to it. */
    void *doscalls = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
    CHECK(doscalls);
    window_size(doscalls);
    keyboard(doscalls);
    mouse(doscalls);
    video(doscalls);
    nls(doscalls);
    dbcs(doscalls);
    dlclose(doscalls);
    return 0;
}
