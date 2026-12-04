#define _POSIX_C_SOURCE 200809L
#include "rawsource.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <libavformat/avformat.h>
#include <libavutil/dict.h>
#include <libavutil/error.h>

struct cym_raw {
    char *url;
    AVDictionary *opts;
    int64_t deadline_ns;        /* bounds the open; 0 for none */
    int closing;
    pthread_t thread;

    pthread_mutex_t mu;
    pthread_cond_t data, space;
    uint8_t *ring;
    size_t cap, head, len;      /* bytes buffered from ring[head], wrapping */
    int ended;
    char err[256];
};

static int64_t now_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000000000 + ts.tv_nsec;
}

static int interrupted(void *opaque)
{
    cym_raw *r = opaque;
    if (__atomic_load_n(&r->closing, __ATOMIC_ACQUIRE))
        return 1;
    int64_t d = __atomic_load_n(&r->deadline_ns, __ATOMIC_ACQUIRE);
    return d && now_ns() > d;
}

static void finish(cym_raw *r, const char *what, int code)
{
    pthread_mutex_lock(&r->mu);
    if (what) {
        char msg[AV_ERROR_MAX_STRING_SIZE] = "";
        if (code)
            av_strerror(code, msg, sizeof msg);
        snprintf(r->err, sizeof r->err, "%s%s%s", what, code ? ": " : "", msg);
    }
    r->ended = 1;
    pthread_cond_broadcast(&r->data);
    pthread_mutex_unlock(&r->mu);
}

static void *reader(void *arg)
{
    cym_raw *r = arg;
    AVIOContext *pb = NULL;
    AVIOInterruptCB cb = {interrupted, r};
    int n = avio_open2(&pb, r->url, AVIO_FLAG_READ, &cb, &r->opts);
    int timed_out = n == AVERROR_EXIT && interrupted(r);
    __atomic_store_n(&r->deadline_ns, 0, __ATOMIC_RELEASE);
    if (n < 0) {
        if (__atomic_load_n(&r->closing, __ATOMIC_ACQUIRE))
            finish(r, NULL, 0);
        else if (timed_out)
            finish(r, "open timed out", 0);
        else
            finish(r, r->url, n);
        return NULL;
    }
    const AVDictionaryEntry *e = av_dict_get(r->opts, "", NULL, AV_DICT_IGNORE_SUFFIX);
    if (e) {
        char what[160];
        snprintf(what, sizeof what, "unknown option %s", e->key);
        finish(r, what, 0);
        avio_closep(&pb);
        return NULL;
    }
    for (;;) {
        pthread_mutex_lock(&r->mu);
        while (r->len == r->cap && !r->closing)
            pthread_cond_wait(&r->space, &r->mu);
        size_t tail = (r->head + r->len) % r->cap;
        size_t room = r->cap - r->len;
        if (room > r->cap - tail)
            room = r->cap - tail;
        int closing = r->closing;
        pthread_mutex_unlock(&r->mu);
        if (closing)
            break;
        /* Readers never touch the free span, so it fills unlocked. */
        n = avio_read_partial(pb, r->ring + tail, room > INT32_MAX ? INT32_MAX : (int)room);
        if (n == 0 && !avio_feof(pb))
            continue;
        if (n <= 0) {
            if (__atomic_load_n(&r->closing, __ATOMIC_ACQUIRE))
                break;
            if (n == 0 || n == AVERROR_EOF)
                finish(r, NULL, 0);
            else
                finish(r, "read", n);
            break;
        }
        pthread_mutex_lock(&r->mu);
        r->len += (size_t)n;
        pthread_cond_signal(&r->data);
        pthread_mutex_unlock(&r->mu);
    }
    avio_closep(&pb);
    finish(r, NULL, 0);
    return NULL;
}

static pthread_once_t network_once = PTHREAD_ONCE_INIT;

static void network_init(void)
{
    avformat_network_init();
}

cym_raw *cym_raw_open(const char *url, const char *options, int timeout_ms, size_t cap, char *err,
                      size_t errlen)
{
    pthread_once(&network_once, network_init);
    cym_raw *r = calloc(1, sizeof *r);
    if (!r || !cap || !(r->ring = malloc(cap)) || !(r->url = strdup(url))) {
        snprintf(err, errlen, "out of memory");
        goto fail;
    }
    r->cap = cap;
    if (options && *options && av_dict_parse_string(&r->opts, options, "=", "\n", 0) < 0) {
        snprintf(err, errlen, "options are not key=value lines");
        goto fail;
    }
    if (timeout_ms >= 0)
        r->deadline_ns = now_ns() + (int64_t)timeout_ms * 1000000;
    pthread_mutex_init(&r->mu, NULL);
    pthread_cond_init(&r->data, NULL);
    pthread_cond_init(&r->space, NULL);
    if (pthread_create(&r->thread, NULL, reader, r) != 0) {
        snprintf(err, errlen, "no thread");
        pthread_cond_destroy(&r->space);
        pthread_cond_destroy(&r->data);
        pthread_mutex_destroy(&r->mu);
        goto fail;
    }
    return r;
fail:
    if (r) {
        av_dict_free(&r->opts);
        free(r->url);
        free(r->ring);
        free(r);
    }
    return NULL;
}

size_t cym_raw_read(cym_raw *r, uint8_t *out, size_t n)
{
    pthread_mutex_lock(&r->mu);
    while (!r->len && !r->ended && !r->closing)
        pthread_cond_wait(&r->data, &r->mu);
    if (r->closing)
        n = 0;
    else if (n > r->len)
        n = r->len;
    size_t first = r->cap - r->head < n ? r->cap - r->head : n;
    memcpy(out, r->ring + r->head, first);
    memcpy(out + first, r->ring, n - first);
    r->head = (r->head + n) % r->cap;
    r->len -= n;
    if (n)
        pthread_cond_signal(&r->space);
    pthread_mutex_unlock(&r->mu);
    return n;
}

int cym_raw_state(cym_raw *r, char *err, size_t errlen)
{
    pthread_mutex_lock(&r->mu);
    int ended = r->ended;
    snprintf(err, errlen, "%s", r->err);
    pthread_mutex_unlock(&r->mu);
    return ended;
}

void cym_raw_shutdown(cym_raw *r)
{
    pthread_mutex_lock(&r->mu);
    __atomic_store_n(&r->closing, 1, __ATOMIC_RELEASE);
    pthread_cond_broadcast(&r->data);
    pthread_cond_broadcast(&r->space);
    pthread_mutex_unlock(&r->mu);
}

void cym_raw_free(cym_raw *r)
{
    if (!r)
        return;
    cym_raw_shutdown(r);
    pthread_join(r->thread, NULL);
    pthread_cond_destroy(&r->space);
    pthread_cond_destroy(&r->data);
    pthread_mutex_destroy(&r->mu);
    av_dict_free(&r->opts);
    free(r->url);
    free(r->ring);
    free(r);
}
