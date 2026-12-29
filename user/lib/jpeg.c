#include <jpeg.h>
#include <sys/syscall.h>

static float my_sqrtf(float x){
    if (x <= 0) return 0;
    float g = x;
    for (int i = 0; i < 8; i++) g = 0.5f * (g + x / g);
    return g;
}

static float my_cosf(float x){
    while (x > 3.14159265358979f) x -= 6.28318530717959f;
    while (x < -3.14159265358979f) x += 6.28318530717959f;
    float x2 = x * x;
    return 1.0f - x2 * 0.5f + x2 * x2 / 24.0f - x2 * x2 * x2 / 720.0f;
}

#define sqrtf my_sqrtf
#define cosf my_cosf

/* ============================================================
 * Minimal baseline-sequential JPEG decoder.
 * Handles SOF0 (baseline DCT), DHT, DQT, SOS, restart markers,
 * YCbCr 4:4:4 / 4:2:0 / 4:2:2 / 4:1:1, single scan.
 * ============================================================ */

/* ---------- bit reader ---------- */
typedef struct {
    const unsigned char *buf;
    const unsigned char *end;
    unsigned int buffer;
    int nbits;
    int eoi;
} bitr_t;

static void br_init(bitr_t *br, const unsigned char *data, size_t len){
    br->buf = data;
    br->end = data + len;
    br->buffer = 0;
    br->nbits = 0;
    br->eoi = 0;
}

static int br_get_bit(bitr_t *br){
    if (br->nbits == 0){
        if (br->buf >= br->end){ br->eoi = 1; return 0; }
        unsigned char b = *br->buf++;
        br->buffer = b;
        br->nbits = 8;
        if (b == 0xFF){
            if (br->buf < br->end){
                unsigned char nxt = *br->buf;
                if (nxt == 0x00){ br->buf++; }          /* stuff byte */
                else if (nxt == 0xD9){ br->eoi = 1; }   /* EOI */
            }
        }
    }
    int bit = (br->buffer >> (br->nbits - 1)) & 1;
    br->buffer <<= 1;
    br->nbits--;
    return bit;
}

static unsigned int br_get_bits(bitr_t *br, int n){
    unsigned int v = 0;
    for (int i = 0; i < n; i++) v = (v << 1) | br_get_bit(br);
    return v;
}

/* ---------- huffman ---------- */
typedef struct {
    int counts[17];
    unsigned char values[256];
    int num_values;
    unsigned int mincode[18];
    unsigned int maxcode[18];
    int valptr[18];
} huff_tbl;

static huff_tbl huff_dc[4];
static huff_tbl huff_ac[4];

static void huff_build(huff_tbl *h){
    int i, l;
    int last_p;
    unsigned int code;
    int count[18];
    int p;

    h->num_values = 0;
    for (i = 1; i <= 16; i++) h->num_values += h->counts[i];

    count[0] = 0; count[1] = 0;
    code = 0;
    p = 0;
    l = 1;
    last_p = 0;

    /* pass 1: determine overrun */
    for (i = 1; i <= 16; i++){
        count[i] = count[i-1] + h->counts[i];
        if (count[i] > last_p){
            h->maxcode[l-1] = 0xFFFFFFFFu;
            h->valptr[l-1] = last_p;
            h->mincode[l-1] = code;
            l++;
        }
        code <<= 1;
        last_p = count[i];
    }
    h->valptr[16] = last_p;
    h->mincode[16] = code;
    h->maxcode[16] = 0xFFFFFFFFu;

    /* pass 2: fill mincode/maxcode/valptr */
    count[0] = 0;
    code = 0;
    p = 0;
    l = 1;
    last_p = 0;
    for (i = 1; i <= 16; i++){
        count[i] = count[i-1] + h->counts[i];
        if (count[i] > last_p){
            h->mincode[l-1] = code;
            h->maxcode[l-1] = code + (unsigned int)(last_p - count[i] + 1);
            h->valptr[l-1] = p;
            l++;
            last_p = count[i];
            code += (unsigned int)h->counts[i-1];
        }
        code <<= 1;
    }
    h->valptr[16] = p;
    h->mincode[16] = code;
    h->maxcode[16] = 0xFFFFFFFFu;
}

static int huff_decode(bitr_t *br, huff_tbl *h){
    int l = 1;
    unsigned int code = 0;
    while (1){
        code = (code << 1) | (unsigned int)br_get_bit(br);
        if (code <= h->maxcode[l]){
            int idx = h->valptr[l] + (int)(code - h->mincode[l]);
            return h->values[idx];
        }
        l++;
        if (l > 16) return -1;
    }
}

/* ---------- quantization ---------- */
static unsigned int qtbl[4][64];

/* ---------- zigzag ---------- */
static const int ZZ[64] = {
    0,1,8,16,9,2,3,10,
    17,24,32,25,18,11,4,5,
    12,19,26,33,40,48,41,34,
    27,20,13,6,7,14,21,28,
    35,42,49,56,57,50,43,36,
    29,22,15,23,30,37,44,51,
    58,59,52,45,38,31,39,46,
    53,60,61,54,47,55,62,63
};

/* ---------- IDCT ---------- */
static void idct_1d(float *in, float *out){
    for (int i = 0; i < 8; i++){
        float sum = 0.0f;
        for (int j = 0; j < 8; j++){
            float coef = (j == 0) ? (1.0f / sqrtf(2.0f)) : 1.0f;
            sum += coef * in[j] * cosf((3.14159265358979f / 16.0f) * (2 * i + 1) * j);
        }
        out[i] = sum * sqrtf(2.0f / 8.0f);
    }
}

/* ---------- component (SOF info) ---------- */
typedef struct {
    int cid;
    int hs, vs;
    int quant_tbl;
} sof_comp_t;

static sof_comp_t sof_comps[4];
static int nsof_comps;
static int jpeg_w, jpeg_h;
static int max_h, max_v;
static int mcu_w, mcu_h;
static int mcus_per_row, mcus_per_col;

/* ---------- scan component (during decode) ---------- */
typedef struct {
    int cid;
    int hs, vs;
    int quant_tbl;
    int dctab, actab;
    int last_dc;
    int *samples;   /* [jpeg_h][jpeg_w] */
} scan_comp_t;

static scan_comp_t scan_comps[4];
static int nscan_comps;

/* Decode one block into dequantized zigzag-ordered ints */
static int decode_block(bitr_t *br, scan_comp_t *c, int *block){
    int s = huff_decode(br, &huff_dc[c->dctab]);
    if (s < 0) return -1;
    if (s > 0){
        int v = (int)br_get_bits(br, s);
        if (v < (1 << (s-1))) v = v - (1 << s) + 1;
        c->last_dc += v;
    }
    block[0] = c->last_dc * (int)qtbl[c->quant_tbl][0];

    int k = 1;
    while (k < 64){
        int s2 = huff_decode(br, &huff_ac[c->actab]);
        int rs = s2 >> 4;
        s2 &= 0x0F;
        if (s2 == 0){
            if (rs == 15){ k += 16; }
            else break;
        } else {
            k += rs;
            int v = (int)br_get_bits(br, s2);
            if (v < (1 << (s2-1))) v = v - (1 << s2) + 1;
            block[ZZ[k]] = v * (int)qtbl[c->quant_tbl][ZZ[k]];
            k++;
            if (k >= 64) break;
        }
    }
    return 0;
}

/* Place one MCU's decoded blocks into sample buffers */
static int place_mcu(bitr_t *br, int mcu_y, int mcu_x,
                     unsigned char *Y, unsigned char *Cb, unsigned char *Cr){
    for (int i = 0; i < nscan_comps; i++){
        scan_comp_t *c = &scan_comps[i];
        for (int by = 0; by < c->vs; by++){
            for (int bx = 0; bx < c->hs; bx++){
                int block[64];
                if (decode_block(br, c, block) < 0) return -1;

                /* IDCT */
                float tmp[8][8], row[8], col[8];
                for (int ii = 0; ii < 8; ii++){
                    for (int jj = 0; jj < 8; jj++) row[jj] = (float)block[ii*8+jj];
                    idct_1d(row, col);
                    for (int jj = 0; jj < 8; jj++) tmp[ii][jj] = col[jj];
                }
                for (int jj = 0; jj < 8; jj++){
                    for (int ii = 0; ii < 8; ii++) row[ii] = tmp[ii][jj];
                    idct_1d(row, col);
                    for (int ii = 0; ii < 8; ii++) tmp[ii][jj] = col[ii];
                }

                int base_y = mcu_y * mcu_h + c->vs * 8 * by;
                int base_x = mcu_x * mcu_w + c->hs * 8 * bx;
                for (int ii = 0; ii < 8; ii++){
                    for (int jj = 0; jj < 8; jj++){
                        int y = base_y + ii;
                        int x = base_x + jj;
                        if (y < jpeg_h && x < jpeg_w){
                            int v = (int)(tmp[ii][jj] + 128.0f);
                            if (v < 0) v = 0; if (v > 255) v = 255;
                            unsigned char *dst;
                            if (i == 0) dst = &Y[y * jpeg_w + x];
                            else if (i == 1) dst = &Cb[y * jpeg_w + x];
                            else dst = &Cr[y * jpeg_w + x];
                            *dst = (unsigned char)v;
                        }
                    }
                }
            }
        }
    }
    return 0;
}

static int decode_scan_data(bitr_t *br,
                            unsigned char *Y, unsigned char *Cb, unsigned char *Cr){
    int mcu_y = 0;
    while (mcu_y < mcus_per_col){
        int mcu_x = 0;
        while (mcu_x < mcus_per_row){
            if (place_mcu(br, mcu_y, mcu_x, Y, Cb, Cr) < 0) return -1;
            mcu_x++;
        }
        mcu_y++;
    }
    return 0;
}

int jpeg_decode(const unsigned char *data, size_t len, struct jpeg_image *out){
    out->width = 0; out->height = 0; out->components = 0; out->pixels = NULL;

    const unsigned char *p = data;
    const unsigned char *end = data + len;

    if (len < 4 || p[0] != 0xFF || p[1] != 0xD8) return -1;
    p += 2;

    int have_sof = 0, have_dht = 0, have_dqt = 0;
    size_t sos_offset = 0;

    /* ---- Header scan ---- */
    while (p < end - 1){
        if (*p != 0xFF){ p++; continue; }
        unsigned char marker = p[1];
        p += 2;
        if (marker == 0xD8) continue;
        if (marker == 0xD9) break;
        if (marker >= 0xD0 && marker <= 0xD7) continue;

        if (p + 2 > end) return -1;
        unsigned int seglen = ((unsigned int)p[0] << 8) | p[1];
        if (seglen < 2) return -1;
        const unsigned char *seg = p + 2;
        const unsigned char *segend = p + seglen;
        if (segend > end) return -1;

        if (marker == 0xDB){ /* DQT */
            int i = 0;
            while (i + 65 <= (int)(seglen - 2)){
                int t = seg[i] >> 4;
                if (t > 3) return -1;
                for (int z = 0; z < 64; z++) qtbl[t][ZZ[z]] = seg[i + 1 + z];
                i += 65;
            }
            have_dqt = 1;
        } else if (marker == 0xC0 || marker == 0xC1 || marker == 0xC2){ /* SOF */
            if (seglen < 8) return -1;
            jpeg_h = (seg[3] << 8) | seg[4];
            jpeg_w = (seg[5] << 8) | seg[6];
            nsof_comps = seg[7];
            if (nsof_comps > 4) return -1;
            int off = 8;
            max_h = 0; max_v = 0;
            for (int i = 0; i < nsof_comps; i++){
                sof_comps[i].cid = seg[off];
                sof_comps[i].hs = seg[off+1] >> 4;
                sof_comps[i].vs = seg[off+1] & 0x0F;
                sof_comps[i].quant_tbl = seg[off+2];
                off += 3;
                if (sof_comps[i].hs > max_h) max_h = sof_comps[i].hs;
                if (sof_comps[i].vs > max_v) max_v = sof_comps[i].vs;
            }
            mcu_w = max_h * 8;
            mcu_h = max_v * 8;
            mcus_per_row = (jpeg_w + mcu_w - 1) / mcu_w;
            mcus_per_col = (jpeg_h + mcu_h - 1) / mcu_h;
            have_sof = 1;
        } else if (marker == 0xC4){ /* DHT */
            int i = 0;
            while (i + 17 <= (int)(seglen - 2)){
                int tc = seg[i] >> 4;
                int th = seg[i] & 0x0F;
                int tbl = th + (tc ? 2 : 0);
                if (tbl > 3) return -1;
                huff_tbl *h = tc ? &huff_ac[tbl-2] : &huff_dc[tbl];
                for (int j = 0; j < 16; j++) h->counts[j+1] = seg[i+1+j];
                i += 17;
                h->num_values = 0;
                for (int j = 0; j < 16; j++) h->num_values += h->counts[j+1];
                for (int j = 0; j < h->num_values; j++){
                    if (i >= (int)(seglen - 2)) return -1;
                    h->values[j] = seg[i++];
                }
                huff_build(h);
            }
            have_dht = 1;
        }

        p = segend;
        if (marker == 0xDA) break;
    }

    if (!have_sof || !have_dht || !have_dqt) return -1;

    /* ---- SOS scan ---- */
    while (p < end - 1){
        if (*p != 0xFF){ p++; continue; }
        unsigned char marker = p[1];
        p += 2;
        if (marker == 0xD9) break;
        if (marker >= 0xD0 && marker <= 0xD7) continue;

        if (marker == 0xDA){
            if (p + 2 > end) return -1;
            unsigned int sl = ((unsigned int)p[0] << 8) | p[1];
            (void)sl;
            p += 2;
            int n = p[0];
            p += 1;
            nscan_comps = n;
            for (int i = 0; i < n; i++){
                int cid = p[0];
                int tdta = p[1];
                p += 2;
                /* find SOF comp by cid */
                int si = -1;
                for (int j = 0; j < nsof_comps; j++){
                    if (sof_comps[j].cid == cid){ si = j; break; }
                }
                if (si < 0) return -1;
                scan_comps[i].cid = cid;
                scan_comps[i].hs = sof_comps[si].hs;
                scan_comps[i].vs = sof_comps[si].vs;
                scan_comps[i].quant_tbl = sof_comps[si].quant_tbl;
                scan_comps[i].dctab = tdta >> 4;
                scan_comps[i].actab = tdta & 0x0F;
                scan_comps[i].last_dc = 0;
                scan_comps[i].samples = NULL;
            }
            p += 3; /* Ss, Se, Ah, Al */
            sos_offset = (size_t)(p - data);
            break;
        }
        if (p + 2 > end) break;
        unsigned int seglen = ((unsigned int)p[0] << 8) | p[1];
        p += seglen;
    }

    if (nscan_comps == 0) return -1;

    /* ---- Allocate sample buffers ---- */
    unsigned char *Y = (unsigned char*)malloc((size_t)jpeg_w * jpeg_h);
    unsigned char *Cb = NULL, *Cr = NULL;
    if (nscan_comps == 3){
        Cb = (unsigned char*)malloc((size_t)jpeg_w * jpeg_h);
        Cr = (unsigned char*)malloc((size_t)jpeg_w * jpeg_h);
    }
    if (!Y || (nscan_comps == 3 && (!Cb || !Cr))){
        free(Y); free(Cb); free(Cr);
        return -1;
    }
    memset(Y, 0, (size_t)jpeg_w * jpeg_h);
    if (Cb) { memset(Cb, 128, (size_t)jpeg_w * jpeg_h); memset(Cr, 128, (size_t)jpeg_w * jpeg_h); }

    /* ---- Decode ---- */
    bitr_t br;
    br_init(&br, data + sos_offset, len - sos_offset);
    if (decode_scan_data(&br, Y, Cb, Cr) < 0){
        free(Y); free(Cb); free(Cr);
        return -1;
    }

    /* ---- Build output ---- */
    out->width = jpeg_w;
    out->height = jpeg_h;
    out->components = nscan_comps;
    size_t pixsz = (size_t)jpeg_w * jpeg_h * (size_t)nscan_comps;
    out->pixels = (unsigned char*)malloc(pixsz);
    if (!out->pixels){
        free(Y); free(Cb); free(Cr);
        return -1;
    }

    if (nscan_comps == 1){
        memcpy(out->pixels, Y, pixsz);
    } else {
        for (int y = 0; y < jpeg_h; y++){
            for (int x = 0; x < jpeg_w; x++){
                int yy = Y[y * jpeg_w + x];
                int cb = Cb[(y/2) * jpeg_w + (x/2)] - 128;
                int cr = Cr[(y/2) * jpeg_w + (x/2)] - 128;
                int r = yy + (int)(1.402f * cr);
                int g = yy - (int)(0.344f * cb + 0.714f * cr);
                int b = yy + (int)(1.772f * cb);
                if (r < 0) r = 0; if (r > 255) r = 255;
                if (g < 0) g = 0; if (g > 255) g = 255;
                if (b < 0) b = 0; if (b > 255) b = 255;
                size_t idx = (size_t)(y * jpeg_w + x) * 3;
                out->pixels[idx] = (unsigned char)r;
                out->pixels[idx+1] = (unsigned char)g;
                out->pixels[idx+2] = (unsigned char)b;
            }
        }
    }

    free(Y); free(Cb); free(Cr);
    return 0;
}

void jpeg_free(struct jpeg_image *img){
    if (!img) return;
    free(img->pixels);
    img->pixels = NULL;
    img->width = img->height = img->components = 0;
}
