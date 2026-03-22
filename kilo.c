// include {{{
#define _DEFAULT_SOURCE
#define _BSD_SOURCE
#define _GNU_SOURCE

#include <ctype.h>
#include <errno.h>
#include <termios.h>
#include <unistd.h>
#include <inttypes.h>
#include <string.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdbool.h>
#include <sys/ioctl.h>
#include <sys/types.h>
#include <time.h> 
#include <stdarg.h>
#include <fcntl.h>

// }}}

// docs {{{

/* por padrao, o terminal inicia no modo canonico.
 * precisamos colocar no modo raw. para isso, fazemos:
 * (1) capturamos o estado atual do terminal (orig_termios) usando tcgetattr;
 * (2) desabilita flags:
     * ECHO (repetir output)
     * ICANON (leitura de linha);
     *
 * (3) atribui configuracao nova com tcsetattr;
 * (4) 
 *
 * */

// }}}

// define macros {{{

#define KILO_VERSION "0.0.1"
#define KILO_TAB_STOP 4
#define KILO_QUIT_TIMES 2

#define CONTROL_KEY(k) ((k) & 0x1f)

enum editorKey
{
    BACKSPACE = 127,
    ARROW_LEFT = 1000,
    ARROW_RIGHT,
    ARROW_UP,
    ARROW_DOWN,
    DEL_KEY,
    HOME_KEY,
    END_KEY,
    PAGE_UP,
    PAGE_DOWN
};

// }}}

// data {{{

typedef struct erow
{
    char *chars;
    char *render;
    int32_t size;
    int32_t rsize;
} erow;

struct editorConfig
{
    char status_msg[80];
    time_t status_msg_time;
    struct termios orig_termios;
    erow *row;
    const char *filename;
    int32_t cx, cy;
    int32_t rx;
    int32_t rowoff;
    int32_t coloff;
    int32_t screenrows;
    int32_t screencols;
    int32_t numrows;
    int8_t dirty;
};

struct editorConfig E;

// }}}

// prototypes {{{

void editorSetStatusMessage(const char *fmt, ...);
void editorRefreshScreen(void);
char *editorPrompt(char *prompt);

// }}}

// terminal {{{

void die(const char *s)
{
    write(STDOUT_FILENO, "\x1b[2J", 4);
    write(STDOUT_FILENO, "\x1b[H", 3);

    perror(s);
    exit(1);
}

void disableRawMode(void)
{
    if(tcsetattr(STDIN_FILENO, TCSAFLUSH, &E.orig_termios) == -1)
        die("tcsetattr");
}

void enableRawMode(void)
{
    if(tcgetattr(STDIN_FILENO, &E.orig_termios) == -1)
        die("tcgetattr");
    atexit(disableRawMode);

    struct termios raw = E.orig_termios;

    // enable flags

    raw.c_cflag |=  (CS8);

    // disabled flags

    raw.c_iflag &= ~(IXON|ICRNL|BRKINT|INPCK|ISTRIP);
    raw.c_oflag &= ~(OPOST);
    raw.c_lflag &= ~(ECHO|ICANON|ISIG|IEXTEN);

    // timeout

    raw.c_cc[VMIN] = 0;
    raw.c_cc[VTIME] = 10;

    if (tcsetattr(STDIN_FILENO, TCSAFLUSH, &raw) == -1)
        die("tcsetattr");
}

int32_t editorReadKey(void)
{
    int8_t nread;
    char c;
    while ((nread = read(STDIN_FILENO, &c, 1)) != 1)
    {
        if (nread == -1 && errno != EAGAIN)
            die("read");
    }

    if (c == '\x1b')
    {
        char seq[3];

        if (read(STDIN_FILENO, &seq[0], 1) != 1)
            return '\x1b';
        if (read(STDIN_FILENO, &seq[1], 1) != 1)
            return '\x1b';

        if (seq[0] == '[')
        {
            if (seq[1]>='0' && seq[1]<='9')
            {
                if (read(STDIN_FILENO, &seq[2], 1)!=1)
                    return '\x1b';
                if (seq[2]=='~')
                    switch (seq[1])
                    {
                        case '1': return HOME_KEY;
                        case '3': return DEL_KEY;
                        case '4': return END_KEY;
                        case '5': return PAGE_UP;
                        case '6': return PAGE_DOWN;
                        case '7': return HOME_KEY;
                        case '8': return END_KEY;
                    }
            } else {
                switch (seq[1])
                {
                    case 'A': return ARROW_UP;
                    case 'B': return ARROW_DOWN;
                    case 'C': return ARROW_RIGHT;
                    case 'D': return ARROW_LEFT;
                    case 'H': return HOME_KEY;
                    case 'F': return END_KEY;
                }
            }
        } else if (seq[0]=='O') {
            switch (seq[1])
            {
                case 'H': return HOME_KEY;
                case 'F': return END_KEY;
            }
        }

        return '\x1b';
    } else {
        return c;
    }
}

int8_t getCursorPosition(int32_t *rows, int32_t *cols)
{
    char buf[32];
    uint32_t i = 0;

    if (write(STDOUT_FILENO, "\x1b[6n", 4)!=4)
        return -1;

    while (i < sizeof(buf)-1)
    {
        if (read(STDIN_FILENO, &buf[i], 1) != 1)
            break;
        if (buf[i] == 'R')
            break;
        i++;
    }
    buf[i] = '\0';

    if (buf[0]!='\x1b' || buf[1]!='[')
        return -1;
    if (sscanf((const char*)&buf[2], "%d;%d", rows, cols)!=2)
        return -1;

    return 0;
}

int8_t getWindowSize(int32_t *rows, int32_t *cols)
{
    struct winsize ws;

    if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws)==-1 || ws.ws_col==0)
    {
        if (write(STDOUT_FILENO, "\x1b[999C\x1b[999B", 12)!=12)
            return -1;

        return getCursorPosition(rows, cols);
    }
    else
    {
        *cols = ws.ws_col;
        *rows = ws.ws_row;
        return 0;
    }
}

// }}}

// row operations {{{

int32_t editorRowCxToRx(erow *row, int32_t cx)
{
    int32_t rx = 0;
    for (int32_t j = 0; j < cx; ++j)
    {
        if (row->chars[j] == '\t')
            rx += (KILO_TAB_STOP-1) - (rx % KILO_TAB_STOP);
        rx++;
    }
    return rx;
}

void editorUpdateRow(erow *row)
{
    int32_t tabs = 0;
    for (int32_t j = 0; j < row->size; ++j)
        if (row->chars[j] == '\t')
            tabs++;

    free(row->render);
    row->render = malloc(row->size + tabs*(KILO_TAB_STOP-1) + 1);

    int32_t idx = 0;
    for (int32_t j = 0; j < row->size; ++j)
    {
        if (row->chars[j] == '\t')
        {
            row->render[idx++] = ' ';
            while (idx % KILO_TAB_STOP != 0)
                row->render[idx++] = ' ';
        } else
            row->render[idx++] = row->chars[j];
    }

    row->render[idx] = '\0';
    row->rsize = idx;
}

void editorInsertRow(int32_t at, char *s, size_t len)
{
    if (at < 0 || at > E.numrows)
        return;

    E.row = realloc(E.row, sizeof(erow)*(E.numrows + 1));
    memmove(&E.row[at + 1], &E.row[at], sizeof(erow) * (E.numrows - at));

    E.row[at].size = len;
    E.row[at].chars = malloc(len + 1);
    memcpy(E.row[at].chars, s, len);
    E.row[at].chars[len] = '\0';

    E.row[at].rsize = 0;
    E.row[at].render = NULL;
    editorUpdateRow(&E.row[at]);

    E.numrows++;
    E.dirty++;
}

void editorFreeRow(erow *row)
{
    free(row->render);
    free(row->chars);
}

void editorDelRow(int32_t at)
{
    if (at < 0 || at >= E.numrows)
        return;
    editorFreeRow(&E.row[at]);
    memmove(&E.row[at], &E.row[at + 1], sizeof(erow) * (E.numrows - at -1));
    E.numrows--;
    E.dirty++;
}

void editorRowInsertChar(erow *row, int32_t at, int32_t c)
{
    if (at < 0 || at > row->size)
        at = row->size;

    row->chars = realloc(row->chars, row->size + 2);
    memmove(&row->chars[at + 1], &row->chars[at], row->size - at + 1);
    row->size++;
    row->chars[at] = c;
    editorUpdateRow(row);
    E.dirty++;
}

void editorRowAppendString(erow *row, char *s, size_t len)
{
    row->chars = realloc(row->chars, row->size + len + 1);
    memcpy(&row->chars[row->size], s, len);
    row->size += len;
    row->chars[row->size] = '\0';
    editorUpdateRow(row);
    E.dirty++;
}

void editorRowDelChar(erow *row, int at)
{
    if (at < 0 || at >= row->size)
        return;
    memmove(&row->chars[at], &row->chars[at + 1], row->size - at);
    row->size--;
    editorUpdateRow(row);
    E.dirty++;
}

// }}}

// editor operations {{{

void editorInsertChar(int32_t c)
{
    if (E.cy == E.numrows)
        editorInsertRow(E.numrows, "", 0);

    editorRowInsertChar(&E.row[E.cy], E.cx, c);
    E.cx++;
}

void editorInsertNewline(void)
{
    if (E.cx == 0)
        editorInsertRow(E.cy, "", 0);
    else
    {
        erow *row = &E.row[E.cy];
        editorInsertRow(E.cy + 1, &row->chars[E.cx], row->size - E.cx);
        row = &E.row[E.cy];
        row->size = E.cx;
        row->chars[row->size] = '\0';
        editorUpdateRow(row);
    }
    E.cy++;
    E.cx = 0;
}

void editorDelChar(void)
{
    if (E.cy == E.numrows)
        return;
    if (E.cx == 0 && E.cy == 0)
        return;

    erow *row = &E.row[E.cy];
    if (E.cx > 0)
    {
        editorRowDelChar(row, E.cx - 1);
        E.cx--;
    }
    else
    {
        E.cx = E.row[E.cy - 1].size;
        editorRowAppendString(&E.row[E.cy - 1], row->chars, row->size);
        editorDelRow(E.cy);
        E.cy--;
    }
}

// }}}

// file i/o {{{

char *editorRowsToString(int32_t *buflen)
{
    char *buf = NULL,
         *p = NULL;
    int32_t toLen = 0;

    for (int32_t j = 0; j < E.numrows; ++j)
        toLen += E.row[j].size + 1;

    *buflen = toLen;
    buf = malloc(toLen);
    p = buf;

    for (int32_t j = 0; j < E.numrows; ++j)
    {
        memcpy(p, E.row[j].chars, E.row[j].size);

        p += E.row[j].size;
        *p = '\n';
        p++;
    }

    return buf;
}

void editorOpen(const char *filename)
{
    free((void*)E.filename);
    E.filename = strdup(filename);

    FILE *fp = fopen(filename, "r");
    if (!fp)
        die ("fopen");

    char *line = NULL;
    size_t linecap = 0;
    ssize_t linelen;

    while ((linelen = getline(&line, &linecap, fp)) != -1)
    {
        while (linelen > 0 && (line[linelen-1]=='\n' ||
                               line[linelen-1]=='\r'))
            linelen--;
        editorInsertRow(E.numrows, line, linelen);
    }
    free(line);
    fclose(fp);
    E.dirty = 0;
}

void editorSave(void)
{
    if (E.filename == NULL)
    {
        E.filename = editorPrompt("Save as: %s (ESC to cancel)");
        if (E.filename == NULL)
        {
            editorSetStatusMessage("Save aborted");
            return;
        }
    }

    int32_t len = 0,
            fd = 0;
    char *buf = editorRowsToString(&len);

    fd = open(E.filename, O_RDWR | O_CREAT, 0644);
    if (fd != -1)
    {
        if (ftruncate(fd, len) != -1)
        {
            if (write(fd, buf, len) == len)
            {
                close(fd);
                free(buf);
                E.dirty = 0;
                editorSetStatusMessage("%d bytes written to disk", len);
                return;
            }
        }
        close(fd);
    }
    free(buf);
    editorSetStatusMessage("Can't save! I/O error: %s", strerror(errno));
}

// }}}

// append buffer {{{

struct abuf {
    char *b;
    int32_t len;
};

#define ABUF_INIT {NULL, 0}

void abAppend(struct abuf *ab, const char *s, int32_t len)
{
    char *new = (char*)realloc(ab->b, ab->len + len);
    if (new == NULL)
        return;

    memcpy(&new[ab->len], s, len);
    ab->b = new;
    ab->len += len;
}

void abFree(struct abuf *ab)
{
    free(ab->b);
}

// }}}

// output {{{

void editorScroll(void)
{
    E.rx = E.cx;
    if (E.cy < E.numrows)
        E.rx = editorRowCxToRx(&E.row[E.cy], E.cx);

    if (E.cy < E.rowoff)
        E.rowoff = E.cy;
    if (E.cy >= E.rowoff + E.screenrows)
        E.rowoff = E.cy - E.screenrows + 1;
    if (E.rx < E.coloff)
        E.coloff = E.rx;
    if (E.rx >= E.coloff + E.screencols)
        E.coloff = E.rx - E.screencols + 1;
}

void editorDrawWelcome(struct abuf *ab)
{
    char welcomeMsg[80] = {0};
    int32_t welcomeMsgLen = 0,
            middleScreen = 0,
            padding = 0;

    welcomeMsgLen = snprintf(welcomeMsg, sizeof(welcomeMsg), "Dumb VI Clone -- %s", KILO_VERSION);
    if (welcomeMsgLen > E.screencols)
        welcomeMsgLen = E.screencols;

    padding = (E.screencols - welcomeMsgLen)/2;

    if (E.screenrows)
        middleScreen = E.screenrows/3;

    for (int32_t y=0; y<E.screenrows-1; y++)
    {
        abAppend(ab, "~", 1);

        if (y == middleScreen)
        {
            if (padding)
                abAppend(ab, "~", 1);
            for (; padding; padding--)
                abAppend(ab, " ", 1);
            abAppend(ab, welcomeMsg, welcomeMsgLen);
        }

        abAppend(ab, "\x1b[K\r\n", 5);  // Clean until $
    }
}

void editorDrawRows(struct abuf *ab)
{
    int32_t fileRowInScreen = 0,
            len = 0;

    // Clean until $
    for (int32_t y = 0; y < E.screenrows; ++y, abAppend(ab, "\x1b[K\r\n", 5))
    {
        fileRowInScreen = y + E.rowoff;
        if (fileRowInScreen >= E.numrows)
        {
            abAppend(ab, "~", 1);
            continue;
        }
        len = E.row[fileRowInScreen].rsize - E.coloff;
        if (len < 0)
            len = 0;
        if (len > E.screencols)
            len = E.screencols;
        abAppend(ab, &E.row[fileRowInScreen].render[E.coloff], len);
    }
}

void editorDrawStatusBar(struct abuf *ab)
{
    int32_t len = 0,
            rlen = 0;
    char status[80] = {0},
         rstatus[80] = {0};

    abAppend(ab, "\x1b[7m", 4); // Set inverted color

    len = snprintf(status, sizeof(status), "%.20s - %d lines %s", E.filename ? E.filename : "[No Name]", E.numrows, E.dirty ? "(modified)" : "");

    rlen = snprintf(rstatus, sizeof(rstatus), "%d/%d", E.cy + 1, E.numrows);

    if (len > E.screencols)
        len = E.screencols;

    abAppend(ab, status, len);

    while (len < E.screencols)
    {
        if (E.screencols - len == rlen)
        {
            abAppend(ab, rstatus, rlen);
            break;
        } else {
            abAppend(ab, " ", 1);
            len++;
        }
    }

    abAppend(ab, "\x1b[m", 3);  // Set default color
    abAppend(ab, "\r\n", 2);    // 
}

void editorDrawMessageBar(struct abuf *ab)
{
    int32_t msgLen = strlen(E.status_msg);
    if (msgLen > E.screencols)
        msgLen = E.screencols;

    abAppend(ab, "\x1b[K", 3);              // Clear last line

    if (msgLen && time(NULL) - E.status_msg_time < 5)
        abAppend(ab, E.status_msg, msgLen); // Set status msg (5s)
}

void editorRefreshScreen(void)
{
    editorScroll();

    struct abuf ab = ABUF_INIT;

    abAppend(&ab, "\x1b[?25l", 6);  // Hide cursor
    abAppend(&ab, "\x1b[H", 3);     // Move cursor to 1x1

    if (E.numrows > 0)              // Content not empty
        editorDrawRows(&ab);
    else
        editorDrawWelcome(&ab);

    editorDrawStatusBar(&ab);
    editorDrawMessageBar(&ab);

    char buf[32];
    snprintf(buf, sizeof(buf), "\x1b[%d;%dH", (E.cy - E.rowoff) + 1,
                                              (E.rx - E.coloff) + 1);
    abAppend(&ab, buf, strlen(buf));// Set cursor (x,y)

    abAppend(&ab, "\x1b[?25h", 6);  // Show cursor

    write(STDOUT_FILENO, ab.b, ab.len);
    abFree(&ab);
}

void editorSetStatusMessage(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(E.status_msg, sizeof(E.status_msg), fmt, ap);
    va_end(ap);
    E.status_msg_time = time(NULL);
}

// }}}

// input {{{

char *editorPrompt(char *prompt)
{
    size_t bufsize = 128;
    char *buf = malloc(bufsize);

    size_t buflen = 0;
    buf[0] = '\0';

    while (1) {
        editorSetStatusMessage(prompt, buf);
        editorRefreshScreen();

        int32_t c = editorReadKey();
        if (c == DEL_KEY || c == CONTROL_KEY('h') || c == BACKSPACE)
        {
            if (buflen != 0)
                buf[--buflen] = '\0';
        }
        else if (c == '\x1b')
        { editorSetStatusMessage("");
            free(buf);
            return buf;
        }
        else if (c == '\r')
        {
            if (buflen != 0)
            {
                editorSetStatusMessage("");
                return buf;
            }
        } else if (!iscntrl(c) && c < 128)
        {
            if (buflen == bufsize-1)
            {
                bufsize *= 2;
                buf = realloc(buf, bufsize);
            }
            buf[buflen++] = c;
            buf[buflen] = '\0';
        }
    }
}

void editorMoveCursor(int32_t key)
{
    erow *row = (E.cy >= E.numrows) ? NULL : &E.row[E.cy];

    switch (key)
    {
        case ARROW_LEFT:
            if (E.cx!=0)
                E.cx--;
            else if (E.cy > 0)
            {
                E.cy--;
                E.cx = E.row[E.cy].size;
            }
            break;
        case ARROW_RIGHT:
            if (row && E.cx < row->size)
                E.cx++;
            else if (row && E.cx == row->size)
            {
                E.cy++;
                E.cx = 0;
            }
            break;
        case ARROW_UP:
            if (E.cy!=0)
                E.cy--;
            break;
        case ARROW_DOWN:
            if (E.cy<E.numrows)
                E.cy++;
            break;
    }

    row = (E.cy >= E.numrows) ? NULL : &E.row[E.cy];
    int32_t rowlen = row ? row->size : 0;
    if (E.cx > rowlen)
        E.cx = rowlen;
}

void editorProcessKeypress(void)
{
    static int32_t quit_times = KILO_QUIT_TIMES;

    int32_t c = editorReadKey();

    switch(c)
    {
        case '\r':
            editorInsertNewline();
            break;

        case CONTROL_KEY('w'):
            if (E.dirty && quit_times > 0)
            {
                editorSetStatusMessage("WARNING!! File has unsaved changes."
                "Press Ctrl-Q %d more times to quit.", quit_times);
                quit_times++;
            }
            write(STDOUT_FILENO, "\x1b[2J", 4);
            write(STDOUT_FILENO, "\x1b[H", 3);
            exit(0);
            break;

        case CONTROL_KEY('s'):
            editorSave();
            break;

        case PAGE_UP:
        case PAGE_DOWN:
            {
                if (c == PAGE_UP)
                    E.cy = E.rowoff;
                else if (c == PAGE_DOWN)
                {
                    E.cy = E.rowoff + E.screenrows - 1;
                    if (E.cy > E.numrows)
                        E.cy = E.numrows;
                }
                int32_t times = E.screenrows;
                while (times--)
                    editorMoveCursor(c == PAGE_UP ? ARROW_UP : ARROW_DOWN);
            }
            break;

        case HOME_KEY:
            E.cx = 0;
            break;
        case END_KEY:
            if (E.cy < E.numrows)
                E.cx = E.row[E.cy].size;
            break;

        case BACKSPACE:
        case CONTROL_KEY('h'):
        case DEL_KEY:
            if (c == DEL_KEY) editorMoveCursor(ARROW_RIGHT);
            editorDelChar();
            break;

        case ARROW_UP:
        case ARROW_DOWN:
        case ARROW_LEFT:
        case ARROW_RIGHT:
            editorMoveCursor(c);
            break;

        case CONTROL_KEY('l'):
        case '\x1b':
            break;

        default:
            editorInsertChar(c);
            break;
    }
    quit_times = KILO_QUIT_TIMES;
}

// }}}

// init {{{

void initEditor(void)
{
    E.cx = 0;
    E.cy = 0;
    E.rx = 0;
    E.rowoff = 0;
    E.coloff = 0;
    E.numrows = 0;
    E.row = NULL;
    E.dirty = 0;
    E.filename = NULL;
    E.status_msg[0] = '\0';
    E.status_msg_time = 0;

    if (getWindowSize(&E.screenrows, &E.screencols)==-1)
        die("getWindowSize");

    E.screenrows -= 2; // Remove text from last line
}

int main(int argc, char *argv[])
{
    enableRawMode();
    initEditor();

    if (argc == 2)
        editorOpen(argv[1]);

    editorSetStatusMessage("HELP: Ctlr-S = save | Ctrl-Q = quit");

    while (1)
    {
        editorRefreshScreen();
        editorProcessKeypress();
    }
    return 0;
}

// }}}

// questions {{{

/* (1) em editorRefreshScreen, apos escrever os tildes como reposicionar o cursor em qualquer local?
 *
 * */

/// }}}
