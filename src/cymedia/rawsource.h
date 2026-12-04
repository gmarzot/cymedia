/* cymedia raw source: reads an input's bytes with libavformat's avio on its own thread, unparsed,
   into a bounded buffer. */
#ifndef CYMEDIA_RAWSOURCE_H
#define CYMEDIA_RAWSOURCE_H

#include <stddef.h>
#include <stdint.h>

typedef struct cym_raw cym_raw;

/* Starts a thread that opens url and reads it into a buffer of cap bytes; a full buffer holds the
   reader. options are libavformat "key=value" pairs separated by '\n'; timeout_ms bounds the open
   (negative: no bound). NULL on failure, with err set; open errors surface in cym_raw_state. */
cym_raw *cym_raw_open(const char *url, const char *options, int timeout_ms, size_t cap, char *err,
                      size_t errlen);

/* Moves up to n buffered bytes to out, waiting for the first. 0 once the input has ended or failed
   and the buffer is drained, or after cym_raw_shutdown. */
size_t cym_raw_read(cym_raw *r, uint8_t *out, size_t n);

/* 1 once the input has ended or failed; err gets the failure, "" for a clean end. */
int cym_raw_state(cym_raw *r, char *err, size_t errlen);

/* Interrupts the open, the read and any cym_raw_read; the buffer is no longer read. */
void cym_raw_shutdown(cym_raw *r);

/* Shuts down, joins the thread and frees. No cym_raw_read may be running. */
void cym_raw_free(cym_raw *r);

#endif
