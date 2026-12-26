/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "pc_kanji.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "stb_truetype.h"

#include "hires_override.h"
#include "kanji_font.inc"
#include "kanji_font_cn.inc"
#include "pc_config.h"
#include "sh_log.h"

/* Atlas geometry. Cells are 12x16 pixels = 3 VRAM halfwords wide at 4bpp.
 * A cell never straddles a 64-halfword texture page: each page column holds
 * 21 cells (63 halfwords, 1 wasted).
 *   strip 0: y=16,  page columns 0..3 (x 0..255)  = 84 cells; (256,16) = CLUT
 *   strip 1: y=480, page columns 0..4 (x 0..319)  = 105 cells
 * Both strips sit in the framebuffer margins: display buffers are (0,32) and
 * (0,256), each 320x224 (448 interlaced from y=32), so rows 16..31 and
 * 480..495 are never displayed, never framebuffer-stored, and were used for
 * exactly this purpose by the retail JP game. */
#define CELL_W           12
#define CELL_H           16
#define CELL_W_HW        3
#define CELLS_PER_PAGE   21
#define STRIP0_PAGES     4
#define STRIP1_PAGES     5
#define TOTAL_PAGES      (STRIP0_PAGES + STRIP1_PAGES)
#define STRIP0_CELLS     (STRIP0_PAGES * CELLS_PER_PAGE)
#define CELL_COUNT       (STRIP0_CELLS + STRIP1_PAGES * CELLS_PER_PAGE)
#define STRIP0_Y         16
#define STRIP1_Y         480
#define CLUT_X           256
#define CLUT_Y           16
/* getClut(256,16) */
#define KANJI_CLUT_ID    ((CLUT_Y << 6) | (CLUT_X >> 4))

/* HD RGBA atlas: 4x supersampled (48x64 per cell, 1024x64 per texture page).
 * Matches the 256x16 native 4bpp tpage slice 1:1 when registered via
 * HiresOverride_RegisterRGBAKeyed. */
#define HD_SCALE         4
#define HD_CELL_W        (CELL_W * HD_SCALE) /* 48 */
#define HD_CELL_H        (CELL_H * HD_SCALE) /* 64 */
#define HD_PAGE_W        (256 * HD_SCALE)    /* 1024 */
#define HD_PAGE_H        (CELL_H * HD_SCALE) /* 64 */

/* Dynamic UTF-8 codepoint slots: lead 0xF0..0xF9, trail 0x40..0xFC (skip 0x7F).
 * 10 * 188 = 1880 unique codepoints — plenty for all UI / PC Options / menus. */
#define UTF8_LEAD_FIRST  0xF0
#define UTF8_LEAD_LAST   0xF9
#define UTF8_TRAIL_SPAN  188
#define UTF8_SLOT_MAX    ((UTF8_LEAD_LAST - UTF8_LEAD_FIRST + 1) * UTF8_TRAIL_SPAN)

#define HD_FONT_PATH     "gamedata/font/cjk.ttf"
#define PIX_FONT_PATH    "gamedata/font/cjk_pixel12.ttf"

extern void GR_CopyVRAM(unsigned short* src, int x, int y, int w, int h, int dst_x, int dst_y);

static unsigned short s_CellSjis[CELL_COUNT];
static int            s_CellCount = 0;
static int            s_ClutUploaded = 0;
static int            s_UseChinese = 0;

/* Persistent UTF-8 codepoint dictionary (never cleared on map load). */
static unsigned int   s_Utf8Codepoints[UTF8_SLOT_MAX];
static int            s_Utf8Count = 0;

/* Optional TrueType font state: HD (cjk.ttf) and Pixel 12px (cjk_pixel12.ttf). */
typedef struct
{
    int            probed;
    int            ready;
    unsigned char* data;
    stbtt_fontinfo info;
    int            ascent;
    int            descent;
    int            lineGap;
} s_KanjiTtf;

static s_KanjiTtf s_HdFont;
static s_KanjiTtf s_PixFont;

/* HD RGBA page buffers & dirty state. */
static unsigned char*     s_HdPages[TOTAL_PAGES];
static unsigned char      s_HdPageDirty[TOTAL_PAGES];
static unsigned char      s_HdPageRegistered[TOTAL_PAGES];
static unsigned long long s_HdPageHash[TOTAL_PAGES];
static int                s_HdModeActive = 0;
static int                s_LastWantedHd = -1;

int Pc_KanjiClutId(void)
{
    return KANJI_CLUT_ID;
}

int Pc_KanjiHiresActive(void)
{
    return s_HdModeActive;
}

static int LoadTtf(s_KanjiTtf* f, const char* path, const char* label)
{
    FILE*          fp;
    long           sz;
    unsigned char* buf;

    if (f->probed)
        return f->ready;
    f->probed = 1;

    fp = fopen(path, "rb");
    if (fp == NULL)
    {
        SH_LOG("[KANJI] optional %s font not present: %s", label, path);
        return 0;
    }
    fseek(fp, 0, SEEK_END);
    sz = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    if (sz <= 0 || sz > (64L << 20))
    {
        fclose(fp);
        SH_WARN("[KANJI] %s font size invalid (%ld): %s", label, sz, path);
        return 0;
    }
    buf = (unsigned char*)malloc((size_t)sz);
    if (buf == NULL || fread(buf, 1, (size_t)sz, fp) != (size_t)sz)
    {
        fclose(fp);
        free(buf);
        return 0;
    }
    fclose(fp);

    if (!stbtt_InitFont(&f->info, buf, stbtt_GetFontOffsetForIndex(buf, 0)))
    {
        free(buf);
        SH_WARN("[KANJI] %s font failed stbtt_InitFont: %s", label, path);
        return 0;
    }
    stbtt_GetFontVMetrics(&f->info, &f->ascent, &f->descent, &f->lineGap);
    f->data  = buf;
    f->ready = 1;
    SH_LOG("[KANJI] loaded %s font: %s (%ld bytes)", label, path, sz);
    return 1;
}

int Pc_KanjiHasUtf8Font(void)
{
    if (LoadTtf(&s_HdFont, HD_FONT_PATH, "HD CJK"))
        return 1;
    return LoadTtf(&s_PixFont, PIX_FONT_PATH, "Pixel 12px CJK");
}

static int WantHdMode(void)
{
    if (!s_UseChinese)
        return 0;
    if (!g_PcConfig.hdFont)
        return 0;
    return LoadTtf(&s_HdFont, HD_FONT_PATH, "HD CJK");
}

static void PageVramRect(int pageIdx, int* outX, int* outY)
{
    if (pageIdx < STRIP0_PAGES)
    {
        *outX = pageIdx * 64;
        *outY = STRIP0_Y;
    }
    else
    {
        *outX = (pageIdx - STRIP0_PAGES) * 64;
        *outY = STRIP1_Y;
    }
}

static void DropHdOverrides(void)
{
    int p;

    for (p = 0; p < TOTAL_PAGES; p++)
    {
        if (s_HdPageRegistered[p])
        {
            int vx, vy;
            PageVramRect(p, &vx, &vy);
            HiresOverride_DropVramRect(vx, vy, 64, CELL_H, CLUT_X, CLUT_Y, 4);
            s_HdPageRegistered[p] = 0;
        }
        s_HdPageDirty[p] = 0;
        if (s_HdPages[p] != NULL)
            memset(s_HdPages[p], 0, (size_t)HD_PAGE_W * HD_PAGE_H * 4);
    }
    s_HdModeActive = 0;
}

static void SyncFontMode(void)
{
    int want = WantHdMode();

    if (want != s_LastWantedHd)
    {
        s_LastWantedHd = want;
        s_CellCount    = 0;
        if (want)
        {
            int p;
            for (p = 0; p < TOTAL_PAGES; p++)
            {
                if (s_HdPages[p] != NULL)
                    memset(s_HdPages[p], 0, (size_t)HD_PAGE_W * HD_PAGE_H * 4);
                s_HdPageDirty[p] = 0;
            }
            s_HdModeActive = 1;
        }
        else
        {
            DropHdOverrides();
        }
    }
}

int Pc_KanjiIsLead(unsigned char c)
{
    return (c >= 0x81 && c <= 0x9F) || (c >= 0xE0 && c <= 0xEF) ||
           (c >= UTF8_LEAD_FIRST && c <= UTF8_LEAD_LAST);
}

static int IsUtf8Slot(unsigned short code)
{
    unsigned int lead = code >> 8;
    return lead >= UTF8_LEAD_FIRST && lead <= UTF8_LEAD_LAST;
}

static int DecodeUtf8Slot(unsigned short code)
{
    int lead  = (int)(code >> 8);
    int trail = (int)(code & 0xFF);

    if (lead < UTF8_LEAD_FIRST || lead > UTF8_LEAD_LAST ||
        trail < 0x40 || trail > 0xFC || trail == 0x7F)
    {
        return -1;
    }
    if (trail > 0x7F)
        trail--;
    return (lead - UTF8_LEAD_FIRST) * UTF8_TRAIL_SPAN + (trail - 0x40);
}

unsigned short Pc_KanjiInternCodepoint(unsigned int cp)
{
    int            i;
    unsigned int   lead, trail;

    if (cp < 0x80)
        return 0;

    for (i = 0; i < s_Utf8Count; i++)
    {
        if (s_Utf8Codepoints[i] == cp)
            break;
    }
    if (i == s_Utf8Count)
    {
        if (s_Utf8Count >= UTF8_SLOT_MAX)
        {
            static int s_warned = 0;
            if (!s_warned)
            {
                SH_WARN("[KANJI] UTF-8 slot table full (%d)", UTF8_SLOT_MAX);
                s_warned = 1;
            }
            return 0;
        }
        s_Utf8Codepoints[s_Utf8Count++] = cp;
    }

    lead  = (unsigned int)(UTF8_LEAD_FIRST + (i / UTF8_TRAIL_SPAN));
    trail = (unsigned int)(0x40 + (i % UTF8_TRAIL_SPAN));
    if (trail >= 0x7F)
        trail++;
    return (unsigned short)((lead << 8) | trail);
}

static unsigned int NextUtf8Codepoint(const unsigned char** pp)
{
    const unsigned char* p = *pp;
    unsigned int         c = p[0];

    if (c < 0x80)
    {
        *pp = p + 1;
        return c;
    }
    if ((c & 0xE0) == 0xC0 && (p[1] & 0xC0) == 0x80)
    {
        *pp = p + 2;
        return ((c & 0x1F) << 6) | (p[1] & 0x3F);
    }
    if ((c & 0xF0) == 0xE0 && (p[1] & 0xC0) == 0x80 && (p[2] & 0xC0) == 0x80)
    {
        *pp = p + 3;
        return ((c & 0x0F) << 12) | ((unsigned int)(p[1] & 0x3F) << 6) | (p[2] & 0x3F);
    }
    if ((c & 0xF8) == 0xF0 && (p[1] & 0xC0) == 0x80 &&
        (p[2] & 0xC0) == 0x80 && (p[3] & 0xC0) == 0x80)
    {
        *pp = p + 4;
        return ((c & 0x07) << 18) | ((unsigned int)(p[1] & 0x3F) << 12) |
               ((unsigned int)(p[2] & 0x3F) << 6) | (p[3] & 0x3F);
    }
    *pp = p + 1;
    return '?';
}

const char* Pc_KanjiEncodeUtf8(const char* utf8, char* outBuf, int outCap)
{
    const unsigned char* p = (const unsigned char*)utf8;
    int                  n = 0;

    if (utf8 == NULL || outBuf == NULL || outCap <= 0)
        return utf8;

    while (*p != '\0' && n < outCap - 1)
    {
        unsigned int cp = NextUtf8Codepoint(&p);

        if (cp < 0x80)
        {
            outBuf[n++] = (cp == ' ') ? '_' : (char)cp;
        }
        else
        {
            unsigned short code = Pc_KanjiInternCodepoint(cp);
            if (code == 0 || n + 2 >= outCap)
                break;
            outBuf[n++] = (char)(code >> 8);
            outBuf[n++] = (char)(code & 0xFF);
        }
    }
    outBuf[n] = '\0';
    return outBuf;
}

static int SjisToKuTen(unsigned short sjis, int* ku, int* ten)
{
    int s1 = sjis >> 8;
    int s2 = sjis & 0xFF;
    int k, t;

    if (!((s1 >= 0x81 && s1 <= 0x9F) || (s1 >= 0xE0 && s1 <= 0xEF)) ||
        s2 < 0x40 || s2 > 0xFC || s2 == 0x7F)
        return 0;

    k = (s1 - ((s1 <= 0x9F) ? 0x81 : 0xC1)) * 2 + 1;
    if (s2 >= 0x9F)
    {
        k += 1;
        t  = s2 - 0x9F + 1;
    }
    else
    {
        t = s2 - 0x40 + 1 - ((s2 > 0x7F) ? 1 : 0);
    }

    *ku  = k;
    *ten = t;
    return k >= 1 && k <= 94 && t >= 1 && t <= 94;
}

static const unsigned char* GlyphBits(unsigned short sjis)
{
    int          ku, ten;
    unsigned int g;

    if (!SjisToKuTen(sjis, &ku, &ten))
        return 0;

    g = KANJI_FONT_IDX[(ku - 1) * 94 + (ten - 1)];
    if (g == 0xFFFF)
        return 0;

    /* The Chinese translation keeps the kuten codes and redefines the glyphs at
     * ku 16..47, so only that run of the blob differs; everything else (kana,
     * punctuation, the kanji outside the run) stays Japanese either way. */
    if (s_UseChinese && g >= KANJI_CN_FIRST && g < KANJI_CN_FIRST + KANJI_CN_COUNT)
        return &KANJI_FONT_BITS_CN[(g - KANJI_CN_FIRST) * 32];

    return &KANJI_FONT_BITS[g * 32];
}

void Pc_KanjiSetChinese(int useChinese)
{
    useChinese = (useChinese != 0);
    if (useChinese == s_UseChinese)
        return;

    s_UseChinese   = useChinese;
    s_LastWantedHd = -1;
    s_CellCount    = 0;
    if (!useChinese)
        DropHdOverrides();
}

int Pc_KanjiChineseActive(void)
{
    return s_UseChinese;
}

static void CellCoords(int cell, int* pageIdx, int* inPage, int* vramX, int* vramY,
                       unsigned int* page, int* u, int* v)
{
    int pageCol, stripY;

    if (cell < STRIP0_CELLS)
    {
        stripY   = STRIP0_Y;
        pageCol  = cell / CELLS_PER_PAGE;
        *inPage  = cell % CELLS_PER_PAGE;
        *pageIdx = pageCol;
        *page    = (unsigned int)pageCol; /* y<256: bit4 clear, 4bpp */
    }
    else
    {
        stripY   = STRIP1_Y;
        pageCol  = (cell - STRIP0_CELLS) / CELLS_PER_PAGE;
        *inPage  = (cell - STRIP0_CELLS) % CELLS_PER_PAGE;
        *pageIdx = STRIP0_PAGES + pageCol;
        *page    = 0x10u | (unsigned int)pageCol; /* y>=256 bank */
    }

    *vramX = pageCol * 64 + (*inPage) * CELL_W_HW;
    *vramY = stripY;
    *u     = (*inPage) * CELL_W_HW * 4; /* 4bpp pixels within the page */
    *v     = stripY & 0xFF;             /* 16, or 480-256=224 */
}

static void UploadClut(void)
{
    unsigned short clut[16];
    int            i;

    clut[0] = 0x0000; /* index 0 = transparent */
    for (i = 1; i < 16; i++)
        clut[i] = 0x7FFF; /* opaque white; prims tint via RGB modulation */

    GR_CopyVRAM(clut, 0, 0, 16, 1, CLUT_X, CLUT_Y);
    s_ClutUploaded = 1;
}

/* Ensure page RGBA buffer exists. */
static unsigned char* EnsureHdPage(int pageIdx)
{
    if (s_HdPages[pageIdx] == NULL)
    {
        s_HdPages[pageIdx] = (unsigned char*)calloc((size_t)HD_PAGE_W * HD_PAGE_H, 4);
    }
    return s_HdPages[pageIdx];
}

static void MarkHdPageDirty(int pageIdx)
{
    s_HdPageDirty[pageIdx] = 1;
    s_HdPageHash[pageIdx]++;
    if (s_HdPageHash[pageIdx] == 0)
        s_HdPageHash[pageIdx] = 1;
}

/* Clear a 48x64 cell inside its HD RGBA page. */
static void ClearHdCell(unsigned char* pageRgba, int inPage)
{
    int x0 = inPage * HD_CELL_W;
    int y;

    for (y = 0; y < HD_CELL_H; y++)
        memset(pageRgba + ((size_t)y * HD_PAGE_W + x0) * 4, 0, (size_t)HD_CELL_W * 4);
}

/* Write a coverage mask (HD_CELL_W x HD_CELL_H) as white ink with a subtle
 * 1px-equivalent drop shadow (alpha-blended so text remains legible on bright
 * scenes while RGB modulation still tints the foreground cleanly). */
static void BlitHdCoverage(unsigned char* pageRgba, int inPage, const unsigned char* cov)
{
    const int x0 = inPage * HD_CELL_W;
    const int sx = 3;
    const int sy = 3;
    int       x, y;

    ClearHdCell(pageRgba, inPage);
    for (y = 0; y < HD_CELL_H; y++)
    {
        for (x = 0; x < HD_CELL_W; x++)
        {
            unsigned char  fg  = cov[y * HD_CELL_W + x];
            unsigned char  sh  = (x >= sx && y >= sy) ? cov[(y - sy) * HD_CELL_W + (x - sx)] : 0;
            unsigned char* dst = pageRgba + ((size_t)y * HD_PAGE_W + (x0 + x)) * 4;

            if (fg == 0 && sh == 0)
                continue;

            /* Composite white foreground (alpha = fg) over black shadow (alpha = sh * 0.72). */
            {
                int shA   = (sh * 184) / 255;
                int fgA   = fg;
                int outA  = fgA + (shA * (255 - fgA)) / 255;
                int white = (outA > 0) ? (fgA * 255) / outA : 0;

                dst[0] = (unsigned char)white;
                dst[1] = (unsigned char)white;
                dst[2] = (unsigned char)white;
                dst[3] = (unsigned char)outA;
            }
        }
    }
}

/* Rasterize a Unicode codepoint using a user-supplied CJK TrueType font into a
 * 48x64 cell inside the HD RGBA page. Leaves small horizontal margin so
 * adjacent gutterless cells never bleed under linear filtering. */
static int RasterizeHdCodepoint(unsigned int cp, int pageIdx, int inPage)
{
    unsigned char* pageRgba = EnsureHdPage(pageIdx);
    unsigned char  cov[HD_CELL_W * HD_CELL_H];
    int            glyph;
    float          scale;
    int            x0, y0, x1, y1, gw, gh;
    int            drawX, drawY;
    unsigned char* raw;
    int            x, y;

    if (pageRgba == NULL || !s_HdFont.ready)
        return 0;

    glyph = stbtt_FindGlyphIndex(&s_HdFont.info, (int)cp);
    if (glyph == 0)
        return 0;

    /* Target cap/em height ~50px inside 48x64 cell to match Tinos Latin glyphs. */
    scale = stbtt_ScaleForPixelHeight(&s_HdFont.info, 50.0f);
    stbtt_GetGlyphBitmapBox(&s_HdFont.info, glyph, scale, scale, &x0, &y0, &x1, &y1);
    gw = x1 - x0;
    gh = y1 - y0;
    if (gw > HD_CELL_W - 2)
    {
        float k = (float)(HD_CELL_W - 2) / (float)gw;
        scale *= k;
        stbtt_GetGlyphBitmapBox(&s_HdFont.info, glyph, scale, scale, &x0, &y0, &x1, &y1);
        gw = x1 - x0;
        gh = y1 - y0;
    }
    if (gh > HD_CELL_H - 4)
    {
        float k = (float)(HD_CELL_H - 4) / (float)gh;
        scale *= k;
        stbtt_GetGlyphBitmapBox(&s_HdFont.info, glyph, scale, scale, &x0, &y0, &x1, &y1);
        gw = x1 - x0;
        gh = y1 - y0;
    }

    memset(cov, 0, sizeof(cov));
    if (gw > 0 && gh > 0)
    {
        raw = (unsigned char*)calloc((size_t)gw, (size_t)gh);
        if (raw == NULL)
            return 0;
        stbtt_MakeGlyphBitmap(&s_HdFont.info, raw, gw, gh, gw, scale, scale, glyph);

        /* Center horizontally inside the 48px cell; align baseline cleanly at row 50. */
        drawX = (HD_CELL_W - gw) / 2;
        if (drawX < 1)
            drawX = 1;
        drawY = 50 + y0;
        if (drawY < 2)
            drawY = 2;
        if (drawY + gh > HD_CELL_H - 3)
            drawY = HD_CELL_H - 3 - gh;
        if (drawY < 0)
            drawY = 0;

        for (y = 0; y < gh && drawY + y < HD_CELL_H; y++)
        {
            for (x = 0; x < gw && drawX + x < HD_CELL_W; x++)
                cov[(drawY + y) * HD_CELL_W + (drawX + x)] = raw[y * gw + x];
        }
        free(raw);
    }

    BlitHdCoverage(pageRgba, inPage, cov);
    MarkHdPageDirty(pageIdx);
    return 1;
}

/* Render a legacy 16x16 1bpp bitmap (zh.pack ku 16..41) into a 48x64 HD cell
 * WITHOUT the destructive 16->12 OR column fold that ruins 1px strokes. */
static void RasterizeHdBitmap(const unsigned char* bits, int pageIdx, int inPage)
{
    unsigned char* pageRgba = EnsureHdPage(pageIdx);
    unsigned char  cov[HD_CELL_W * HD_CELL_H];
    int            x, y;

    if (pageRgba == NULL)
        return;

    memset(cov, 0, sizeof(cov));
    /* Crisp bilinear-free box map: 16x16 -> 42x50 centered inside 48x64 (3px margins). */
    for (y = 0; y < 50; y++)
    {
        int          sr  = (y * 16) / 50;
        unsigned int row = ((unsigned int)bits[sr * 2] << 8) | bits[sr * 2 + 1];

        for (x = 0; x < 42; x++)
        {
            int sc = (x * 16) / 42;
            if ((row >> (15 - sc)) & 1)
                cov[(y + 5) * HD_CELL_W + (x + 2)] = 255;
        }
    }

    BlitHdCoverage(pageRgba, inPage, cov);
    MarkHdPageDirty(pageIdx);
}

/* Rasterize a Unicode codepoint directly at 12px (1-bit, zero stretching) into
 * a 12x16 4bpp VRAM cell. Prefers optional cjk_pixel12.ttf and falls back to
 * cjk.ttf so single-font installations remain readable when hd_font=0. */
static int RasterizePixelCodepoint(unsigned int cp, int vramX, int vramY)
{
    unsigned short buf[CELL_W_HW * CELL_H];
    s_KanjiTtf*    face = NULL;
    int            glyph;
    float          scale;
    int            x0, y0, x1, y1, gw, gh;
    int            drawX, drawY;
    unsigned char* raw;
    int            x, y;

    if (LoadTtf(&s_PixFont, PIX_FONT_PATH, "Pixel 12px CJK"))
        face = &s_PixFont;
    else if (LoadTtf(&s_HdFont, HD_FONT_PATH, "HD CJK"))
        face = &s_HdFont;
    else
        return 0;

    glyph = stbtt_FindGlyphIndex(&face->info, (int)cp);
    if (glyph == 0)
        return 0;

    memset(buf, 0, sizeof(buf));
    scale = stbtt_ScaleForPixelHeight(&face->info, 12.0f);
    stbtt_GetGlyphBitmapBox(&face->info, glyph, scale, scale, &x0, &y0, &x1, &y1);
    gw = x1 - x0;
    gh = y1 - y0;
    if (gw > 0 && gh > 0)
    {
        raw = (unsigned char*)calloc((size_t)gw, (size_t)gh);
        if (raw == NULL)
            return 0;
        stbtt_MakeGlyphBitmap(&face->info, raw, gw, gh, gw, scale, scale, glyph);

        drawX = (CELL_W - gw) / 2;
        if (drawX < 0)
            drawX = 0;
        drawY = 12 + y0;
        if (drawY < 1)
            drawY = 1;
        if (drawY + gh > CELL_H)
            drawY = CELL_H - gh;
        if (drawY < 0)
            drawY = 0;

        for (y = 0; y < gh && drawY + y < CELL_H; y++)
        {
            for (x = 0; x < gw && drawX + x < CELL_W; x++)
            {
                if (raw[y * gw + x] >= 96)
                    buf[(drawY + y) * CELL_W_HW + ((drawX + x) >> 2)] |=
                        (unsigned short)(1u << (((drawX + x) & 3) * 4));
            }
        }
        free(raw);
    }

    GR_CopyVRAM(buf, 0, 0, CELL_W_HW, CELL_H, vramX, vramY);
    return 1;
}

/* Rasterize the 16x16 1bpp glyph into a 12x16 4bpp cell. The 16->12 fold ORs
 * neighbouring source columns (every third output column merges two) so
 * 1px-wide kanji strokes survive — dropping columns instead erases them.
 * Matches the narrow look of the retail JP renderer (12px advance). */
static void RasterizeCell(const unsigned char* bits, int vramX, int vramY)
{
    unsigned short buf[CELL_W_HW * CELL_H];
    int            row, j;

    memset(buf, 0, sizeof(buf));

    for (row = 0; row < CELL_H; row++)
    {
        unsigned int src = ((unsigned int)bits[row * 2] << 8) | bits[row * 2 + 1];

        for (j = 0; j < CELL_W; j++)
        {
            int b0 = (j * 16) / CELL_W;
            int b1 = ((j + 1) * 16) / CELL_W;
            int on = 0;
            int s;

            for (s = b0; s < b1; s++)
                on |= (src >> (15 - s)) & 1;

            if (on)
                buf[row * CELL_W_HW + (j >> 2)] |= (unsigned short)(1u << ((j & 3) * 4));
        }
    }

    GR_CopyVRAM(buf, 0, 0, CELL_W_HW, CELL_H, vramX, vramY);
}

int Pc_KanjiCell(unsigned short sjis, unsigned int* outPage, int* outU, int* outV,
                 unsigned short* outClut)
{
    int cell, pageIdx, inPage, vramX, vramY;
    int i;

    SyncFontMode();

    if (!s_ClutUploaded)
        UploadClut();

    for (i = 0; i < s_CellCount; i++)
    {
        if (s_CellSjis[i] == sjis)
        {
            CellCoords(i, &pageIdx, &inPage, &vramX, &vramY, outPage, outU, outV);
            *outClut = KANJI_CLUT_ID;
            return 1;
        }
    }

    if (s_CellCount >= CELL_COUNT)
    {
        /* Atlas full: drop everything. Worst-case a message re-rasterizes its
         * glyphs next frame; a single screen never needs all 189 cells. */
        s_CellCount = 0;
    }

    cell = s_CellCount;
    CellCoords(cell, &pageIdx, &inPage, &vramX, &vramY, outPage, outU, outV);

    if (IsUtf8Slot(sjis))
    {
        int slot = DecodeUtf8Slot(sjis);
        if (slot < 0 || slot >= s_Utf8Count)
            return 0;

        if (s_HdModeActive)
        {
            if (!RasterizeHdCodepoint(s_Utf8Codepoints[slot], pageIdx, inPage))
                return 0;
        }
        else
        {
            if (!RasterizePixelCodepoint(s_Utf8Codepoints[slot], vramX, vramY))
                return 0;
        }
    }
    else
    {
        const unsigned char* bits = GlyphBits(sjis);
        if (bits == 0)
            return 0;

        if (s_HdModeActive)
            RasterizeHdBitmap(bits, pageIdx, inPage);
        else
            RasterizeCell(bits, vramX, vramY);
    }

    s_CellSjis[cell] = sjis;
    s_CellCount++;
    *outClut = KANJI_CLUT_ID;
    return 1;
}

void Pc_KanjiFlush(void)
{
    int p;

    SyncFontMode();
    if (!s_HdModeActive)
        return;

    for (p = 0; p < TOTAL_PAGES; p++)
    {
        if (!s_HdPageDirty[p] || s_HdPages[p] == NULL)
            continue;

        {
            int  vx, vy;
            char label[32];

            PageVramRect(p, &vx, &vy);
            snprintf(label, sizeof(label), "kanji hd page %d", p);
            if (HiresOverride_RegisterRGBAKeyed(label, s_HdPages[p], HD_PAGE_W, HD_PAGE_H,
                                                vx, vy, 64, CELL_H, CLUT_X, CLUT_Y, 4,
                                                s_HdPageHash[p]) == 0)
            {
                if (!s_HdPageRegistered[p])
                {
                    HiresOverride_PinVramRect(vx, vy, 64, CELL_H, CLUT_X, CLUT_Y, 4, 1);
                    s_HdPageRegistered[p] = 1;
                }
            }
            s_HdPageDirty[p] = 0;
        }
    }
}

void Pc_KanjiAtlasReset(void)
{
    int p;

    s_CellCount = 0;
    for (p = 0; p < TOTAL_PAGES; p++)
    {
        if (s_HdPages[p] != NULL)
            memset(s_HdPages[p], 0, (size_t)HD_PAGE_W * HD_PAGE_H * 4);
        s_HdPageDirty[p] = 0;
    }
    UploadClut();
}
