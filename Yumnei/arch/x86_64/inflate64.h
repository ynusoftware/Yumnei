/* Minimal gzip/DEFLATE decompressor (puff-style canonical Huffman
   decoding) for .ypkg installation. Pure buffer-to-buffer code with an
   optional progress callback over input bytes consumed; also used by
   host tests. Included once by kernel64.c via ypkg64.h. */
#ifndef YUMNEI_INFLATE64_H
#define YUMNEI_INFLATE64_H
#include <stddef.h>
#include <stdint.h>
#include <string.h>

typedef void (*yn_inflate_progress_fn)(unsigned input_done, unsigned input_total);

struct inflate_bits {
    const uint8_t *in;
    unsigned in_len;
    unsigned pos;
    uint32_t bitbuf;
    unsigned bitcnt;
};
static int inflate_need(struct inflate_bits *st, unsigned need)
{
    uint32_t val = 0;
    while (st->bitcnt < need) {
        if (st->pos >= st->in_len) return -1;
        st->bitbuf |= (uint32_t)st->in[st->pos++] << st->bitcnt;
        st->bitcnt += 8;
    }
    val = st->bitbuf & ((1u << need) - 1u);
    st->bitbuf >>= need;
    st->bitcnt -= need;
    return (int)val;
}
struct inflate_huff {
    uint16_t counts[16];
    uint16_t symbols[320];
};
static int inflate_build(struct inflate_huff *h, const uint8_t *lengths, unsigned n)
{
    memset(h->counts, 0, sizeof(h->counts));
    for (unsigned i = 0; i < n; i++) {
        if (lengths[i] > 15) return -1;
        h->counts[lengths[i]]++;
    }
    if (h->counts[0] == n) return -1;
    /* check for over-subscription */
    int left = 1;
    for (unsigned len = 1; len <= 15; len++) {
        left <<= 1;
        left -= h->counts[len];
        if (left < 0) return -1;
    }
    uint16_t offs[16] = {0};
    for (unsigned len = 1; len < 15; len++)
        offs[len + 1] = (uint16_t)(offs[len] + h->counts[len]);
    for (unsigned i = 0; i < n; i++)
        if (lengths[i]) h->symbols[offs[lengths[i]]++] = (uint16_t)i;
    return 0;
}
static int inflate_decode(struct inflate_bits *st, const struct inflate_huff *h)
{
    int code = 0, first = 0, index = 0;
    for (unsigned len = 1; len <= 15; len++) {
        int bit = inflate_need(st, 1);
        if (bit < 0) return -1;
        code |= bit;
        int count = h->counts[len];
        if (code - first < count) return h->symbols[index + (code - first)];
        index += count;
        first = (first + count) << 1;
        code <<= 1;
    }
    return -1;
}
static const uint16_t inflate_len_base[29] = {
    3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,
    35,43,51,59,67,83,99,115,131,163,195,227,258};
static const uint8_t inflate_len_extra[29] = {
    0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,
    3,3,3,3,4,4,4,4,5,5,5,5,0};
static const uint16_t inflate_dist_base[30] = {
    1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,
    257,385,513,769,1025,1537,2049,3073,4097,6145,8193,12289,16385,24577};
static const uint8_t inflate_dist_extra[30] = {
    0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,
    7,7,8,8,9,9,10,10,11,11,12,12,13,13};

static int inflate_block(struct inflate_bits *st, struct inflate_huff *lit,
                         struct inflate_huff *dist, uint8_t *out,
                         unsigned cap, unsigned *out_len,
                         yn_inflate_progress_fn progress, unsigned in_total,
                         unsigned *next_report)
{
    for (;;) {
        int sym = inflate_decode(st, lit);
        if (sym < 0) return -1;
        if (sym < 256) {
            if (*out_len >= cap) return -1;
            out[(*out_len)++] = (uint8_t)sym;
        } else if (sym == 256) {
            return 0;
        } else {
            sym -= 257;
            if (sym >= 29) return -1;
            unsigned length = inflate_len_base[sym];
            int extra = inflate_need(st, inflate_len_extra[sym]);
            if (extra < 0) return -1;
            length += (unsigned)extra;
            int dsym = inflate_decode(st, dist);
            if (dsym < 0 || dsym >= 30) return -1;
            unsigned distv = inflate_dist_base[dsym];
            int dextra = inflate_need(st, inflate_dist_extra[dsym]);
            if (dextra < 0) return -1;
            distv += (unsigned)dextra;
            if (distv > *out_len) return -1;
            if (*out_len + length > cap) return -1;
            for (unsigned i = 0; i < length; i++) {
                out[*out_len] = out[*out_len - distv];
                (*out_len)++;
            }
        }
        if (progress && *out_len >= *next_report) {
            progress(st->pos, in_total);
            *next_report += 65536u;
        }
    }
}
/* Decompress a gzip member. Returns 0 ok, -1 corrupt/overflow. */
static int yn_gunzip(const uint8_t *in, unsigned in_len, uint8_t *out,
                     unsigned cap, unsigned *out_len,
                     yn_inflate_progress_fn progress)
{
    if (in_len < 18) return -1;
    if (in[0] != 0x1f || in[1] != 0x8b || in[2] != 8) return -1;
    uint8_t flg = in[3];
    if (flg & 0xe0u) return -1;
    unsigned pos = 10;
    if (flg & 0x04u) { /* FEXTRA */
        if (pos + 2 > in_len) return -1;
        unsigned xlen = (unsigned)in[pos] | ((unsigned)in[pos + 1] << 8);
        pos += 2 + xlen;
    }
    if (flg & 0x08u) { while (pos < in_len && in[pos]) pos++; pos++; } /* FNAME */
    if (flg & 0x10u) { while (pos < in_len && in[pos]) pos++; pos++; } /* FCOMMENT */
    if (flg & 0x02u) pos += 2; /* FHCRC */
    if (pos >= in_len) return -1;
    unsigned deflate_total = in_len - pos - 8u;
    uint32_t isize = (uint32_t)in[in_len - 4] | ((uint32_t)in[in_len - 3] << 8) |
                     ((uint32_t)in[in_len - 2] << 16) | ((uint32_t)in[in_len - 1] << 24);
    struct inflate_bits st;
    st.in = in + pos;
    st.in_len = deflate_total;
    st.pos = 0;
    st.bitbuf = 0;
    st.bitcnt = 0;
    *out_len = 0;
    unsigned next_report = 65536u;
    int final = 0;
    while (!final) {
        int bfinal = inflate_need(&st, 1);
        int btype = inflate_need(&st, 2);
        if (bfinal < 0 || btype < 0) return -1;
        final = bfinal;
        if (btype == 0) {
            st.bitbuf = 0;
            st.bitcnt = 0;
            if (st.pos + 4 > st.in_len) return -1;
            unsigned len = (unsigned)st.in[st.pos] | ((unsigned)st.in[st.pos + 1] << 8);
            unsigned nlen = (unsigned)st.in[st.pos + 2] | ((unsigned)st.in[st.pos + 3] << 8);
            st.pos += 4;
            if (len != (~nlen & 0xffffu)) return -1;
            if (st.pos + len > st.in_len || *out_len + len > cap) return -1;
            memcpy(out + *out_len, st.in + st.pos, len);
            st.pos += len;
            *out_len += len;
        } else if (btype == 1 || btype == 2) {
            struct inflate_huff lit, dist;
            uint8_t lengths[320];
            if (btype == 1) {
                for (unsigned i = 0; i < 288; i++)
                    lengths[i] = (uint8_t)(i < 144 ? 8 : i < 256 ? 9 : i < 280 ? 7 : 8);
                for (unsigned i = 0; i < 30; i++) lengths[288 + i] = 5;
                if (inflate_build(&lit, lengths, 288) != 0) return -1;
                if (inflate_build(&dist, lengths + 288, 30) != 0) return -1;
            } else {
                int hlit = inflate_need(&st, 5);
                int hdist = inflate_need(&st, 5);
                int hclen = inflate_need(&st, 4);
                if (hlit < 0 || hdist < 0 || hclen < 0) return -1;
                unsigned nlit = (unsigned)hlit + 257u;
                unsigned ndist = (unsigned)hdist + 1u;
                unsigned ncode = (unsigned)hclen + 4u;
                if (nlit > 288 || ndist > 30) return -1;
                static const uint8_t order[19] = {
                    16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15};
                uint8_t codelen[19] = {0};
                for (unsigned i = 0; i < ncode; i++) {
                    int v = inflate_need(&st, 3);
                    if (v < 0) return -1;
                    codelen[order[i]] = (uint8_t)v;
                }
                struct inflate_huff codehuff;
                if (inflate_build(&codehuff, codelen, 19) != 0) return -1;
                unsigned total = nlit + ndist;
                unsigned at = 0;
                while (at < total) {
                    int sym = inflate_decode(&st, &codehuff);
                    if (sym < 0) return -1;
                    if (sym < 16) {
                        lengths[at++] = (uint8_t)sym;
                    } else if (sym == 16) {
                        if (!at) return -1;
                        int rep = inflate_need(&st, 2);
                        if (rep < 0) return -1;
                        rep += 3;
                        uint8_t prev = lengths[at - 1];
                        while (rep-- && at < total) lengths[at++] = prev;
                    } else if (sym == 17) {
                        int rep = inflate_need(&st, 3);
                        if (rep < 0) return -1;
                        rep += 3;
                        while (rep-- && at < total) lengths[at++] = 0;
                    } else if (sym == 18) {
                        int rep = inflate_need(&st, 7);
                        if (rep < 0) return -1;
                        rep += 11;
                        while (rep-- && at < total) lengths[at++] = 0;
                    } else return -1;
                }
                if (inflate_build(&lit, lengths, nlit) != 0) return -1;
                if (inflate_build(&dist, lengths + nlit, ndist) != 0) return -1;
            }
            if (inflate_block(&st, &lit, &dist, out, cap, out_len,
                              progress, in_len, &next_report) != 0)
                return -1;
        } else {
            return -1;
        }
        if (progress) progress(st.pos + pos > in_len ? in_len : st.pos + pos, in_len);
    }
    if (progress) progress(in_len, in_len);
    if (isize != (*out_len & 0xffffffffu)) return -1;
    return 0;
}
#endif
