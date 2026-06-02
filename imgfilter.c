/*
 * imgfilter.c — PPM (P6 binary) image filter tool
 * Corg-Labs
 *
 * Filters:
 *   --grayscale   luminance grayscale
 *   --invert      invert colours
 *   --blur        3×3 box blur
 *   --sharpen     unsharp-mask sharpen
 *   --edge        Sobel edge detection
 *   --sepia       sepia tone
 *   --brightness N  adjust brightness -100..100
 *
 * Usage:
 *   ./imgfilter in.ppm out.ppm --blur
 *   ./imgfilter in.ppm out.ppm --brightness 30
 *
 * Compile:
 *   gcc imgfilter.c -o imgfilter -lm
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <ctype.h>

/* ── pixel / image types ────────────────────────────────────────────────── */
typedef struct { unsigned char r, g, b; } Pixel;

typedef struct {
    int     width;
    int     height;
    int     maxval;
    Pixel  *data;           /* row-major, data[y*width + x] */
} Image;

/* ── clamp helper ───────────────────────────────────────────────────────── */
static inline unsigned char clamp_u8(int v) {
    if (v < 0)   return 0;
    if (v > 255) return 255;
    return (unsigned char)v;
}

/* ── progress bar (writes to stderr) ───────────────────────────────────── */
static void progress(int done, int total, const char *label) {
    if (total <= 0) return;
    int pct   = (int)(100.0 * done / total);
    int bar   = pct / 4;          /* 25-char wide bar */
    fprintf(stderr, "\r%s [", label);
    for (int i = 0; i < 25; i++) fputc(i < bar ? '#' : '.', stderr);
    fprintf(stderr, "] %3d%%", pct);
    if (done >= total) fputc('\n', stderr);
    fflush(stderr);
}

/* ── PPM reader ─────────────────────────────────────────────────────────── */
static int skip_whitespace_and_comments(FILE *fp) {
    int c;
    for (;;) {
        c = fgetc(fp);
        if (c == EOF) return 0;
        if (c == '#') {
            /* skip to end of line */
            while ((c = fgetc(fp)) != EOF && c != '\n') {}
        } else if (!isspace((unsigned char)c)) {
            ungetc(c, fp);
            return 1;
        }
    }
}

static Image *read_ppm(const char *path) {
    FILE *fp = fopen(path, "rb");
    if (!fp) { fprintf(stderr, "imgfilter: cannot open '%s'\n", path); return NULL; }

    /* magic */
    char magic[3] = {0};
    if (!skip_whitespace_and_comments(fp)) goto bad;
    if (fread(magic, 1, 2, fp) != 2 || strncmp(magic, "P6", 2) != 0) {
        fprintf(stderr, "imgfilter: '%s' is not a P6 PPM file\n", path);
        goto bad;
    }

    Image *img = calloc(1, sizeof *img);
    if (!img) goto bad;

    if (!skip_whitespace_and_comments(fp))        goto bad_img;
    if (fscanf(fp, "%d", &img->width)  != 1)      goto bad_img;
    if (!skip_whitespace_and_comments(fp))        goto bad_img;
    if (fscanf(fp, "%d", &img->height) != 1)      goto bad_img;
    if (!skip_whitespace_and_comments(fp))        goto bad_img;
    if (fscanf(fp, "%d", &img->maxval) != 1)      goto bad_img;

    if (img->width  <= 0 || img->width  > 32767 ||
        img->height <= 0 || img->height > 32767 ||
        img->maxval <= 0 || img->maxval > 255) {
        fprintf(stderr, "imgfilter: invalid PPM dimensions or maxval\n");
        goto bad_img;
    }

    /* single whitespace byte after maxval */
    fgetc(fp);

    size_t npix = (size_t)img->width * img->height;
    img->data   = malloc(npix * sizeof(Pixel));
    if (!img->data) goto bad_img;

    if (fread(img->data, 3, npix, fp) != npix) {
        fprintf(stderr, "imgfilter: truncated pixel data in '%s'\n", path);
        goto bad_img;
    }

    fclose(fp);
    return img;

bad_img:
    free(img->data);
    free(img);
bad:
    fclose(fp);
    return NULL;
}

/* ── PPM writer ─────────────────────────────────────────────────────────── */
static int write_ppm(const char *path, const Image *img) {
    FILE *fp = fopen(path, "wb");
    if (!fp) { fprintf(stderr, "imgfilter: cannot write '%s'\n", path); return 0; }
    fprintf(fp, "P6\n%d %d\n%d\n", img->width, img->height, img->maxval);
    size_t npix = (size_t)img->width * img->height;
    if (fwrite(img->data, 3, npix, fp) != npix) {
        fprintf(stderr, "imgfilter: write error\n");
        fclose(fp); return 0;
    }
    fclose(fp);
    return 1;
}

/* ── allocate blank image same size ─────────────────────────────────────── */
static Image *alloc_image(int w, int h, int maxval) {
    Image *img = calloc(1, sizeof *img);
    if (!img) return NULL;
    img->width  = w;
    img->height = h;
    img->maxval = maxval;
    img->data   = calloc((size_t)w * h, sizeof(Pixel));
    if (!img->data) { free(img); return NULL; }
    return img;
}

static void free_image(Image *img) {
    if (img) { free(img->data); free(img); }
}

static inline Pixel get_pixel_clamped(const Image *img, int x, int y) {
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    if (x >= img->width)  x = img->width  - 1;
    if (y >= img->height) y = img->height - 1;
    return img->data[y * img->width + x];
}

/* ════════════════════════════════════════════════════════════════════════
   FILTERS
   ════════════════════════════════════════════════════════════════════════ */

/* ── grayscale ──────────────────────────────────────────────────────────── */
static void filter_grayscale(Image *img) {
    int n = img->width * img->height;
    for (int i = 0; i < n; i++) {
        progress(i, n, "grayscale");
        unsigned char g = clamp_u8((int)(
            0.2126 * img->data[i].r +
            0.7152 * img->data[i].g +
            0.0722 * img->data[i].b));
        img->data[i].r = img->data[i].g = img->data[i].b = g;
    }
    progress(n, n, "grayscale");
}

/* ── invert ─────────────────────────────────────────────────────────────── */
static void filter_invert(Image *img) {
    int n = img->width * img->height;
    for (int i = 0; i < n; i++) {
        progress(i, n, "invert  ");
        img->data[i].r = 255 - img->data[i].r;
        img->data[i].g = 255 - img->data[i].g;
        img->data[i].b = 255 - img->data[i].b;
    }
    progress(n, n, "invert  ");
}

/* ── box blur 3×3 ───────────────────────────────────────────────────────── */
static void filter_blur(Image *img) {
    Image *out = alloc_image(img->width, img->height, img->maxval);
    if (!out) { fprintf(stderr, "imgfilter: out of memory\n"); return; }
    int w = img->width, h = img->height;
    int total = w * h;
    for (int y = 0; y < h; y++) {
        progress(y * w, total, "blur    ");
        for (int x = 0; x < w; x++) {
            int sr = 0, sg = 0, sb = 0;
            for (int dy = -1; dy <= 1; dy++) {
                for (int dx = -1; dx <= 1; dx++) {
                    Pixel p = get_pixel_clamped(img, x+dx, y+dy);
                    sr += p.r; sg += p.g; sb += p.b;
                }
            }
            out->data[y*w+x].r = clamp_u8(sr / 9);
            out->data[y*w+x].g = clamp_u8(sg / 9);
            out->data[y*w+x].b = clamp_u8(sb / 9);
        }
    }
    progress(total, total, "blur    ");
    memcpy(img->data, out->data, (size_t)total * sizeof(Pixel));
    free_image(out);
}

/* ── sharpen (unsharp-mask style 3×3 kernel) ────────────────────────────── */
static void filter_sharpen(Image *img) {
    /* kernel:  0 -1  0 / -1  5 -1 / 0 -1  0 */
    static const int K[3][3] = {{ 0,-1, 0},{-1, 5,-1},{ 0,-1, 0}};
    Image *out = alloc_image(img->width, img->height, img->maxval);
    if (!out) { fprintf(stderr, "imgfilter: out of memory\n"); return; }
    int w = img->width, h = img->height;
    int total = w * h;
    for (int y = 0; y < h; y++) {
        progress(y * w, total, "sharpen ");
        for (int x = 0; x < w; x++) {
            int sr = 0, sg = 0, sb = 0;
            for (int dy = -1; dy <= 1; dy++) {
                for (int dx = -1; dx <= 1; dx++) {
                    Pixel p = get_pixel_clamped(img, x+dx, y+dy);
                    int k = K[dy+1][dx+1];
                    sr += k * p.r;
                    sg += k * p.g;
                    sb += k * p.b;
                }
            }
            out->data[y*w+x].r = clamp_u8(sr);
            out->data[y*w+x].g = clamp_u8(sg);
            out->data[y*w+x].b = clamp_u8(sb);
        }
    }
    progress(total, total, "sharpen ");
    memcpy(img->data, out->data, (size_t)total * sizeof(Pixel));
    free_image(out);
}

/* ── Sobel edge detection ───────────────────────────────────────────────── */
static void filter_edge(Image *img) {
    static const int Gx[3][3] = {{-1,0,1},{-2,0,2},{-1,0,1}};
    static const int Gy[3][3] = {{-1,-2,-1},{0,0,0},{1,2,1}};
    Image *out = alloc_image(img->width, img->height, img->maxval);
    if (!out) { fprintf(stderr, "imgfilter: out of memory\n"); return; }
    int w = img->width, h = img->height;
    int total = w * h;
    for (int y = 0; y < h; y++) {
        progress(y * w, total, "edge    ");
        for (int x = 0; x < w; x++) {
            int gxr=0,gyr=0, gxg=0,gyg=0, gxb=0,gyb=0;
            for (int dy = -1; dy <= 1; dy++) {
                for (int dx = -1; dx <= 1; dx++) {
                    Pixel p = get_pixel_clamped(img, x+dx, y+dy);
                    int kx = Gx[dy+1][dx+1];
                    int ky = Gy[dy+1][dx+1];
                    gxr += kx*p.r; gyr += ky*p.r;
                    gxg += kx*p.g; gyg += ky*p.g;
                    gxb += kx*p.b; gyb += ky*p.b;
                }
            }
            out->data[y*w+x].r = clamp_u8((int)sqrt((double)(gxr*gxr+gyr*gyr)));
            out->data[y*w+x].g = clamp_u8((int)sqrt((double)(gxg*gxg+gyg*gyg)));
            out->data[y*w+x].b = clamp_u8((int)sqrt((double)(gxb*gxb+gyb*gyb)));
        }
    }
    progress(total, total, "edge    ");
    memcpy(img->data, out->data, (size_t)total * sizeof(Pixel));
    free_image(out);
}

/* ── sepia ──────────────────────────────────────────────────────────────── */
static void filter_sepia(Image *img) {
    int n = img->width * img->height;
    for (int i = 0; i < n; i++) {
        progress(i, n, "sepia   ");
        int r = img->data[i].r, g = img->data[i].g, b = img->data[i].b;
        img->data[i].r = clamp_u8((int)(r*0.393 + g*0.769 + b*0.189));
        img->data[i].g = clamp_u8((int)(r*0.349 + g*0.686 + b*0.168));
        img->data[i].b = clamp_u8((int)(r*0.272 + g*0.534 + b*0.131));
    }
    progress(n, n, "sepia   ");
}

/* ── brightness ─────────────────────────────────────────────────────────── */
static void filter_brightness(Image *img, int delta) {
    int n = img->width * img->height;
    for (int i = 0; i < n; i++) {
        progress(i, n, "bright  ");
        img->data[i].r = clamp_u8(img->data[i].r + delta);
        img->data[i].g = clamp_u8(img->data[i].g + delta);
        img->data[i].b = clamp_u8(img->data[i].b + delta);
    }
    progress(n, n, "bright  ");
}

/* ── main ───────────────────────────────────────────────────────────────── */
int main(int argc, char *argv[]) {
    if (argc < 4) {
        fprintf(stderr,
            "Usage: %s in.ppm out.ppm <filter> [arg]\n"
            "Filters:\n"
            "  --grayscale\n"
            "  --invert\n"
            "  --blur\n"
            "  --sharpen\n"
            "  --edge\n"
            "  --sepia\n"
            "  --brightness N  (N in -100..100)\n", argv[0]);
        return 1;
    }

    const char *in_path  = argv[1];
    const char *out_path = argv[2];
    const char *filter   = argv[3];

    Image *img = read_ppm(in_path);
    if (!img) return 1;

    fprintf(stderr, "Loaded: %s  (%dx%d, maxval=%d)\n",
            in_path, img->width, img->height, img->maxval);

    if (strcmp(filter, "--grayscale") == 0) {
        filter_grayscale(img);
    } else if (strcmp(filter, "--invert") == 0) {
        filter_invert(img);
    } else if (strcmp(filter, "--blur") == 0) {
        filter_blur(img);
    } else if (strcmp(filter, "--sharpen") == 0) {
        filter_sharpen(img);
    } else if (strcmp(filter, "--edge") == 0) {
        filter_edge(img);
    } else if (strcmp(filter, "--sepia") == 0) {
        filter_sepia(img);
    } else if (strcmp(filter, "--brightness") == 0) {
        if (argc < 5) {
            fprintf(stderr, "imgfilter: --brightness requires a numeric argument\n");
            free_image(img); return 1;
        }
        int delta = atoi(argv[4]);
        if (delta < -100 || delta > 100) {
            fprintf(stderr, "imgfilter: brightness N must be in -100..100\n");
            free_image(img); return 1;
        }
        filter_brightness(img, delta * 255 / 100);
    } else {
        fprintf(stderr, "imgfilter: unknown filter '%s'\n", filter);
        free_image(img); return 1;
    }

    if (!write_ppm(out_path, img)) {
        free_image(img); return 1;
    }

    fprintf(stderr, "Saved:  %s\n", out_path);
    free_image(img);
    return 0;
}
