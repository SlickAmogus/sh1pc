/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PC_KANJI_H
#define PC_KANJI_H

/* NTSC-J kanji rendering. The retail JP game rasterizes SJIS glyphs from the
 * PSX BIOS kanji ROM into VRAM per message line; the PC port replaces the ROM
 * with an embedded Shinonome JIS X 0208 bitmap font (public domain) and
 * rasterizes glyphs on demand into 12x16 4bpp atlas cells living in the
 * framebuffer margin strips (rows 16..31 and 480..495, x < 320 halfwords) —
 * the same VRAM band retail used, outside both display rects and the PC
 * framebuffer store/restore paths.
 *
 * Extended Chinese mode adds:
 *  - Dynamic UTF-8 codepoint slots (lead bytes 0xF0..0xF9) so UI/PC Options
 *    strings are never restricted to the 2006 fan translation's ku 16..47 set.
 *  - Dual-tier optional CJK TrueType font rendering:
 *      * HD tier (>12px, hd_font=1): gamedata/font/cjk.ttf (user-supplied CJK
 *        TTF) rasterized into 4x supersampled (48x64/cell) pinned HiresOverride
 *        RGBA textures.
 *      * Pixel tier (<=12px, hd_font=0): optional gamedata/font/cjk_pixel12.ttf
 *        (falling back to gamedata/font/cjk.ttf if absent) rasterized 1:1 into
 *        12x16 4bpp cells with no stretching. */

/* True for an SJIS lead byte (0x81-0x9F / 0xE0-0xEF) or an interned UTF-8
 * hanzi slot lead byte (0xF0-0xF9). */
int Pc_KanjiIsLead(unsigned char c);

/* Atlas cell for an SJIS or interned UTF-8 code, rasterizing it on first use.
 * Fills the DR_TPAGE page value, the within-page pixel u/v of the 12x16
 * cell, and the packed CLUT id. Returns 0 when the font has no such glyph
 * (caller advances without drawing). */
int Pc_KanjiCell(unsigned short sjis, unsigned int* outPage, int* outU, int* outV,
                 unsigned short* outClut);

/* Upload any dirty HD atlas pages before drawing an ordering table. Cheap
 * no-op when clean or in pixel mode. */
void Pc_KanjiFlush(void);

/* True when the HD RGBA kanji/hanzi atlas is currently active (used by
 * Font_IsTextGlyphPrim to allow smooth filtering on HD CJK TTF glyphs). */
int Pc_KanjiHiresActive(void);

/* True when at least one external CJK TTF (gamedata/font/cjk.ttf or
 * gamedata/font/cjk_pixel12.ttf) is available to rasterize interned UTF-8
 * slots. Callers fall back to built-in tables / English when this returns 0
 * so users without external CJK fonts never see blank menu labels. */
int Pc_KanjiHasUtf8Font(void);

/* Assign (or retrieve) a persistent 2-byte internal code (lead 0xF0..0xF9)
 * for a Unicode codepoint. Survives Pc_KanjiAtlasReset. Returns 0 if full. */
unsigned short Pc_KanjiInternCodepoint(unsigned int cp);

/* Convert a UTF-8 string into the port's internal drawing string: non-ASCII
 * codepoints become persistent 0xF0xx pairs, ASCII spaces become '_', and
 * control bytes (0x01..0x07) pass through untouched. Returns outBuf. */
const char* Pc_KanjiEncodeUtf8(const char* utf8, char* outBuf, int outCap);

/* Drop every cached cell and re-upload the atlas CLUT. Call at map load —
 * cheap, and guards against anything having scribbled the margin strips. */
void Pc_KanjiAtlasReset(void);

/* Draw the Chinese fan translation's glyphs instead of the Japanese ones.
 * That patch keeps the JIS kuten codes and only redefines what is drawn at
 * them (ku 16..47, see kanji_font_cn.inc), so this swaps one contiguous run of
 * the glyph blob and leaves kana and punctuation alone. Cached cells are
 * dropped so they re-rasterize from the newly selected font. */
void Pc_KanjiSetChinese(int useChinese);
int  Pc_KanjiChineseActive(void);

/* The packed CLUT word every kanji/hanzi cell is drawn with. */
int Pc_KanjiClutId(void);

#endif /* PC_KANJI_H */
