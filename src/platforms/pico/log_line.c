//
// A log line sent in pieces (see log_line.h)
//
#include <string.h>
#include "pico/stdio.h"
#include "pico/stdio/driver.h"
#include "log_line.h"

static const char *s_line;
static volatile int s_pos, s_len;

// first in the SDK's list of stdio drivers: called before the UART or USB one gets the same characters
static void log_line_out(const char *buf, int len);

static stdio_driver_t s_driver = {.out_chars = log_line_out};

static void log_line_out(const char *buf, int len) {
    (void) len;
    const int pos = s_pos, n = s_len - pos;
    if (n <= 0 || (buf >= s_line && buf < s_line + s_len)) return;      // nothing pending, or its own next piece
    s_pos = s_len;
    // something else is being printed: the rest of the line before it
    for (stdio_driver_t *d = s_driver.next; d; d = d->next) if (d->out_chars) d->out_chars(s_line + pos, n);
}

void log_line_init(void) { stdio_set_driver_enabled(&s_driver, true); }

void log_line_start(const char *line) {
    s_len = s_pos = 0;
    s_line = line;
    s_len = (int) strlen(line);
}

bool log_line_pending(void) { return s_pos < s_len; }

void log_line_step(int n) {
    const int pos = s_pos;
    if (n > s_len - pos) n = s_len - pos;
    if (n <= 0) return;
    s_pos = pos + n;
    stdio_put_string(s_line + pos, n, false, false);
}
