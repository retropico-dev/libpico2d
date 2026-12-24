//
// A log line sent in pieces, a piece at a time, so a slow UART never stops the program: anything else printed
// meanwhile first completes it, and lines never mix.
//
#ifndef P2D_LOG_LINE_H
#define P2D_LOG_LINE_H

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

// before stdio_init_all()
void log_line_init(void);

// send this line (with its line end). It must stay unchanged until log_line_pending() is false.
void log_line_start(const char *line);

bool log_line_pending(void);

// send the next n characters
void log_line_step(int n);

#ifdef __cplusplus
}
#endif

#endif //P2D_LOG_LINE_H
