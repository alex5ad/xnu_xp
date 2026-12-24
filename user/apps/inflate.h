#pragma once
/* Minimal DEFLATE (RFC 1951) decoder used by pkg-extract for .tar.gz and
 * .deb/.rpm gzip payloads. Self-contained: byte source is a callback. */
#include <sys/syscall.h>

typedef int (*inflate_getc_fn)(void *ctx);
typedef void (*inflate_putc_fn)(void *ctx, unsigned char c);

typedef struct {
    inflate_getc_fn get;
    void *ctx;
    unsigned bitbuf;
    int bitcnt;
    unsigned char window[32768];
    unsigned wpos; /* next write index in window */
    int final_seen;
} inflate_state_t;

static void inflate_init(inflate_state_t *st, inflate_getc_fn get, void *ctx) {
    st->get = get;
    st->ctx = ctx;
    st->bitbuf = 0;
    st->bitcnt = 0;
    st->wpos = 0;
    st->final_seen = 0;
}

static int inflate_bits(inflate_state_t *st, int need) {
    while (st->bitcnt < need) {
        int c = st->get(st->ctx);
        if (c < 0) return -1;
        st->bitbuf |= (unsigned)c << st->bitcnt;
        st->bitcnt += 8;
    }
    int v = (int)(st->bitbuf & ((need == 32) ? 0xFFFFFFFFu : ((1u << need) - 1u)));
    st->bitbuf >>= need;
    st->bitcnt -= need;
    return v;
}

typedef struct {
    unsigned short counts[16];
    unsigned short symbols[288];
} huff_t;

static int huff_build(huff_t *h, const unsigned char *lengths, int n) {
    for (int i = 0; i < 16; i++) h->counts[i] = 0;
    for (int i = 0; i < n; i++) {
        if (lengths[i] > 15) return -1;
        h->counts[lengths[i]]++;
    }
    if (h->counts[0] == n) return -1;
    /* check for over-subscription, allow single-code incomplete sets */
    int left = 1;
    for (int len = 1; len < 16; len++) {
        left <<= 1;
        left -= h->counts[len];
        if (left < 0) return -1;
    }
    unsigned short offs[16];
    offs[1] = 0;
    for (int len = 1; len < 15; len++) offs[len + 1] = offs[len] + h->counts[len];
    for (int i = 0; i < n; i++)
        if (lengths[i]) h->symbols[offs[lengths[i]]++] = (unsigned short)i;
    return 0;
}

static int huff_decode(inflate_state_t *st, const huff_t *h) {
    int code = 0, first = 0, index = 0;
    for (int len = 1; len < 16; len++) {
        int b = inflate_bits(st, 1);
        if (b < 0) return -1;
        code |= b;
        int count = h->counts[len];
        if (code - first < count) return h->symbols[index + (code - first)];
        index += count;
        first = (first + count) << 1;
        code <<= 1;
    }
    return -1;
}

static const short len_base[29] = {3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,
    35,43,51,59,67,83,99,115,131,163,195,227,258};
static const short len_extra[29] = {0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,
    3,3,3,3,4,4,4,4,5,5,5,5,0};
static const short dist_base[30] = {1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,
    193,257,385,513,769,1025,1537,2049,3073,4097,6145,8193,12289,16385,24577};
static const short dist_extra[30] = {0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,
    7,7,8,8,9,9,10,10,11,11,12,12,13,13};

static void inflate_window_put(inflate_state_t *st, inflate_putc_fn put, void *pctx,
                               unsigned char c) {
    st->window[st->wpos] = c;
    st->wpos = (st->wpos + 1) & 32767u;
    put(pctx, c);
}

/* Inflate a complete zlib/gzip-raw DEFLATE stream. Output via put().
 * Header handling (gzip wrapper) is the caller's job: positioned at the
 * first DEFLATE block. After the final block the bit stream is left
 * mid-byte; callers using a byte stream must discard to byte boundary:
 * inflate_align() below. */
static int inflate_stream(inflate_state_t *st, inflate_putc_fn put, void *pctx) {
    st->final_seen = 0;
    while (!st->final_seen) {
        int final = inflate_bits(st, 1);
        int type = inflate_bits(st, 2);
        if (final < 0 || type < 0) return -1;
        st->final_seen = final;
        if (type == 0) {
            /* stored: align to byte, then LEN/NLEN + raw */
            st->bitcnt = 0;
            st->bitbuf = 0;
            int len = inflate_bits(st, 16);
            int nlen = inflate_bits(st, 16);
            if (len < 0 || nlen < 0 || ((len ^ 0xFFFF) & 0xFFFF) != (nlen & 0xFFFF)) return -1;
            for (int i = 0; i < len; i++) {
                int c = inflate_bits(st, 8);
                if (c < 0) return -1;
                inflate_window_put(st, put, pctx, (unsigned char)c);
            }
        } else if (type == 1 || type == 2) {
            huff_t lit, dist;
            if (type == 1) {
                unsigned char ll[288], dd[32];
                for (int i = 0; i < 288; i++) ll[i] = (i < 144) ? 8 : (i < 256) ? 9 : (i < 280) ? 7 : 8;
                for (int i = 0; i < 32; i++) dd[i] = 5;
                if (huff_build(&lit, ll, 288) || huff_build(&dist, dd, 32)) return -1;
            } else {
                unsigned char lengths[320];
                static const unsigned char order[19] = {16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15};
                int hlit = inflate_bits(st, 5);
                int hdist = inflate_bits(st, 5);
                int hclen = inflate_bits(st, 4);
                if (hlit < 0 || hdist < 0 || hclen < 0) return -1;
                hlit += 257; hdist += 1; hclen += 4;
                unsigned char code_len[19];
                for (int i = 0; i < 19; i++) code_len[i] = 0;
                for (int i = 0; i < hclen; i++) {
                    int v = inflate_bits(st, 3);
                    if (v < 0) return -1;
                    code_len[order[i]] = (unsigned char)v;
                }
                huff_t ch;
                if (huff_build(&ch, code_len, 19)) return -1;
                int total = hlit + hdist;
                int idx = 0;
                while (idx < total) {
                    int sym = huff_decode(st, &ch);
                    if (sym < 0) return -1;
                    if (sym < 16) {
                        lengths[idx++] = (unsigned char)sym;
                    } else if (sym == 16) {
                        if (idx == 0) return -1;
                        int rep = inflate_bits(st, 2);
                        if (rep < 0) return -1;
                        unsigned char prev = lengths[idx - 1];
                        for (int i = 0; i < rep + 3; i++) {
                            if (idx >= total) return -1;
                            lengths[idx++] = prev;
                        }
                    } else if (sym == 17) {
                        int rep = inflate_bits(st, 3);
                        if (rep < 0) return -1;
                        for (int i = 0; i < rep + 3; i++) {
                            if (idx >= total) return -1;
                            lengths[idx++] = 0;
                        }
                    } else {
                        int rep = inflate_bits(st, 7);
                        if (rep < 0) return -1;
                        for (int i = 0; i < rep + 11; i++) {
                            if (idx >= total) return -1;
                            lengths[idx++] = 0;
                        }
                    }
                }
                if (huff_build(&lit, lengths, hlit)) return -1;
                if (huff_build(&dist, lengths + hlit, hdist)) return -1;
            }
            /* block loop with window recording */
            for (;;) {
                int sym = huff_decode(st, &lit);
                if (sym < 0) return -1;
                if (sym < 256) {
                    inflate_window_put(st, put, pctx, (unsigned char)sym);
                } else if (sym == 256) {
                    break;
                } else {
                    sym -= 257;
                    if (sym >= 29) return -1;
                    int length = len_base[sym];
                    if (len_extra[sym]) {
                        int e = inflate_bits(st, len_extra[sym]);
                        if (e < 0) return -1;
                        length += e;
                    }
                    int dsym = huff_decode(st, &dist);
                    if (dsym < 0 || dsym >= 30) return -1;
                    int distance = dist_base[dsym];
                    if (dist_extra[dsym]) {
                        int e = inflate_bits(st, dist_extra[dsym]);
                        if (e < 0) return -1;
                        distance += e;
                    }
                    for (int i = 0; i < length; i++) {
                        unsigned idx2 = (st->wpos - (unsigned)distance) & 32767u;
                        inflate_window_put(st, put, pctx, st->window[idx2]);
                    }
                }
            }
        } else {
            return -1; /* reserved type */
        }
    }
    return 0;
}
