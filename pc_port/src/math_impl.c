/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * math_impl.c - Implementations of PSX math functions for PC port
 *
 * On PSX these were hand-optimized MIPS assembly. On PC we implement them
 * using standard C math, matching the Q19.12 fixed-point conventions:
 *   - Angles: Q19.12 where 4096 = full rotation (360 degrees)
 *   - Values: Q19.12 where 4096 = 1.0
 */
#include <math.h>
#include "game.h"
#include "bodyprog/math/math.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

/*
 * Math_Sin / Math_Cos - the game's sine table: (angle & 4095) indexes a table
 * of s16 values, cosine reading it a quarter turn on.
 *
 * Every entry of the retail table is sin rounded to nearest, which was read
 * from the running game and compared entry by entry (all 5120 match). The
 * truncating sin() these used before was one low in half of them, and that
 * was enough to change the game's arithmetic: Harry's per-frame speed
 * (re-derived through SquareRoot0 from sin/cos) dropped a table step on some
 * headings, so he ran ~0.5% slow there and the attract demos drifted off the
 * recorded path.
 */
static s16 s_SinTable[4096 + 1024];
static int s_SinTableReady;

static void Math_SinTableBuild(void)
{
    int i;

    for (i = 0; i < 4096 + 1024; i++)
    {
        s_SinTable[i] = (s16)floor(sin(((double)i / 4096.0) * 2.0 * M_PI) * 4096.0 + 0.5);
    }
    s_SinTableReady = 1;
}

q19_12 Math_Sin(q19_12 angle)
{
    if (!s_SinTableReady)
    {
        Math_SinTableBuild();
    }
    return s_SinTable[angle & 0xFFF];
}

q19_12 Math_Cos(q19_12 angle)
{
    if (!s_SinTableReady)
    {
        Math_SinTableBuild();
    }
    return s_SinTable[(angle & 0xFFF) + 1024];
}

/*
 * SquareRoot12 - Integer square root with Q19.12 output
 *
 * Takes a Q19.12 value and returns its square root in Q19.12.
 */
/* The Psy-Q routine, as the retail code runs it: the GTE's leading-zero count
 * picks a 64..255 index into the same 192-entry table SquareRoot0 uses
 * (PsyCross SQRT, identical to the retail table), and a shift of
 * (19 - evenZeros) / 2 rescales it. A floating sqrt() differed by a few units,
 * which the Air Screamer's flight math (13 calls) turned into a different
 * path through the air. Callers pass squared lengths, never negatives. */
s32 SquareRoot12(s32 val)
{
    extern short SQRT[];
    u32 a = (u32)val;
    s32 zeros;
    s32 idx;
    s32 shift;
    s32 tab;

    if (a == 0)
    {
        return 0;
    }
    zeros = __builtin_clz(a) & ~1;
    idx   = (zeros >= 24) ? (s32)(a << (zeros - 24)) : (s32)(a >> (24 - zeros));
    tab   = SQRT[idx - 64];
    shift = (19 - zeros) >> 1;
    return (shift >= 0) ? (tab << shift) : (s32)((u32)tab >> -shift);
}

/* SquareRoot0 is provided by PsyCross (libgte) */

/*
 * Rotation matrices, as the retail code builds them.
 *
 * These were floating-point stand-ins (truncated double sin/cos products).
 * The retail routines build each element from the sine table with exact
 * 32x32->64 products shifted right 12, and use product-to-sum identities
 * (halved, rounding toward zero) for the mixed terms, so the two differed by a
 * unit here and there. That was enough to move Harry's weapon a sub-unit in a
 * swing and turn an attract-demo hit into a miss. Each builder below follows
 * the decoded retail routine: which helper it calls, the argument order it
 * passes (and whether negated), and which result goes to which element.
 * Math_RotMatrixZ rotates the matrix it is given (rows 0 and 1), as retail
 * does; it does not build a fresh one.
 */
static s32 RotMul12(s32 a, s32 b)
{
    return (s32)(((s64)a * b) >> 12);
}

static s32 RotHalf(s32 v)
{
    return v / 2; /* rounds toward zero, as `(v + (v >> 31 & 1)) >> 1` */
}

/* Shared helper A (retail 0x80096AA4): t0..t4. */
static void RotHelperA(s32 z, s32 x, s32 y, s32 t[5])
{
    s32 sx = Math_Sin(x);
    s32 a  = RotMul12(Math_Sin(z + y), sx + 4096);
    s32 b  = RotMul12(Math_Cos(z + y), sx + 4096);
    s32 c  = RotMul12(-Math_Cos(z - y), sx - 4096);
    s32 d  = RotMul12(Math_Sin(z - y), sx - 4096);

    t[0] = sx;
    t[1] = RotHalf(a + d);
    t[2] = RotHalf(c + b);
    t[3] = RotHalf(c - b);
    t[4] = RotHalf(a - d);
}

/* Shared helper B (retail 0x80096BA0): t0..t3. */
static void RotHelperB(s32 z, s32 x, s32 y, s32 t[4])
{
    s32 cx = Math_Cos(x);

    t[0] = RotMul12(Math_Cos(y), cx);
    t[1] = RotMul12(-Math_Sin(y), cx);
    t[2] = RotMul12(-Math_Sin(z), cx);
    t[3] = RotMul12(Math_Cos(z), cx);
}

/* GTE helper (retail 0x80096D2C): t0..t8. GPL (sf=1) gives
 * base + ((v * IR0) >> 12), GPF (sf=1) gives (v * IR0) >> 12; no value here
 * comes near IR saturation. */
static void RotHelperGte(s32 z, s32 x, s32 y, s32 t[9])
{
    s32 sx  = Math_Sin(x);
    s32 cx  = Math_Cos(x);
    s32 a0  = RotMul12(Math_Sin(z + y), sx + 4096);
    s32 sm  = Math_Sin(z - y);
    s32 cm  = Math_Cos(z - y);
    s32 cp  = Math_Cos(z + y);
    s32 ir1 = -sm + RotMul12(sm, sx);
    s32 ir2 = cm + RotMul12(-cm, sx);
    s32 ir3 = cp + RotMul12(cp, sx);

    t[0] = RotHalf(a0 + ir1);
    t[3] = RotHalf(a0 - ir1);
    t[1] = RotHalf(ir2 + ir3);
    t[2] = RotHalf(ir2 - ir3);
    t[4] = RotMul12(cx, Math_Cos(y));
    t[5] = RotMul12(-Math_Sin(y), cx);
    t[6] = RotMul12(-Math_Sin(z), cx);
    t[7] = RotMul12(Math_Cos(z), cx);
    t[8] = sx;
}

/* The same three helpers without the table and the shifts: what each element
 * would be if the angle's sine and cosine were not rounded to 1/4096. PGXP
 * keeps this beside the matrix (PGXP_MatrixRegister) and projects with it, so
 * a camera or model turning by one angle step no longer shifts far geometry by
 * the rounding of nine separate elements. The matrix the game reads is
 * untouched. */
extern int  g_PsxUsePgxp;
extern void PGXP_MatrixRegister(const MATRIX* m, const double exact[9]);
extern int  PGXP_MatrixLookup(const MATRIX* m, double exact[9]);

static double RotRad(s32 angle)
{
    return (double)angle * (2.0 * M_PI / 4096.0);
}

static void RotExactA(s32 z, s32 x, s32 y, double t[5])
{
    double sx = sin(RotRad(x));
    double a  = sin(RotRad(z + y)) * (sx + 1.0);
    double b  = cos(RotRad(z + y)) * (sx + 1.0);
    double c  = -cos(RotRad(z - y)) * (sx - 1.0);
    double d  = sin(RotRad(z - y)) * (sx - 1.0);

    t[0] = sx;
    t[1] = (a + d) * 0.5;
    t[2] = (c + b) * 0.5;
    t[3] = (c - b) * 0.5;
    t[4] = (a - d) * 0.5;
}

static void RotExactB(s32 z, s32 x, s32 y, double t[4])
{
    double cx = cos(RotRad(x));

    t[0] = cos(RotRad(y)) * cx;
    t[1] = -sin(RotRad(y)) * cx;
    t[2] = -sin(RotRad(z)) * cx;
    t[3] = cos(RotRad(z)) * cx;
}

static void RotExactGte(s32 z, s32 x, s32 y, double t[9])
{
    double sx  = sin(RotRad(x));
    double cx  = cos(RotRad(x));
    double a0  = sin(RotRad(z + y)) * (sx + 1.0);
    double sm  = sin(RotRad(z - y));
    double cm  = cos(RotRad(z - y));
    double cp  = cos(RotRad(z + y));
    double ir1 = -sm + sm * sx;
    double ir2 = cm - cm * sx;
    double ir3 = cp + cp * sx;

    t[0] = (a0 + ir1) * 0.5;
    t[3] = (a0 - ir1) * 0.5;
    t[1] = (ir2 + ir3) * 0.5;
    t[2] = (ir2 - ir3) * 0.5;
    t[4] = cx * cos(RotRad(y));
    t[5] = -sin(RotRad(y)) * cx;
    t[6] = -sin(RotRad(z)) * cx;
    t[7] = cos(RotRad(z)) * cx;
    t[8] = sx;
}

/* Element [r][c] of the exact copy, so each builder below lists the same
 * elements in the same order as the integer assignments above it. */
#define EX(r, c) ex[(r) * 3 + (c)]

void Math_RotMatrixZxy(SVECTOR* rot, MATRIX* mat)
{
    s32 a[5], b[4];

    RotHelperA(rot->vz, rot->vx, rot->vy, a);
    mat->m[2][1] = (s16)a[0];
    mat->m[0][2] = (s16)a[1];
    mat->m[0][0] = (s16)a[2];
    mat->m[1][2] = (s16)a[3];
    mat->m[1][0] = (s16)a[4];
    RotHelperB(rot->vz, rot->vx, rot->vy, b);
    mat->m[2][2] = (s16)b[0];
    mat->m[2][0] = (s16)b[1];
    mat->m[0][1] = (s16)b[2];
    mat->m[1][1] = (s16)b[3];

    if (g_PsxUsePgxp)
    {
        double ea[5], eb[4], ex[9];

        RotExactA(rot->vz, rot->vx, rot->vy, ea);
        EX(2, 1) = ea[0];
        EX(0, 2) = ea[1];
        EX(0, 0) = ea[2];
        EX(1, 2) = ea[3];
        EX(1, 0) = ea[4];
        RotExactB(rot->vz, rot->vx, rot->vy, eb);
        EX(2, 2) = eb[0];
        EX(2, 0) = eb[1];
        EX(0, 1) = eb[2];
        EX(1, 1) = eb[3];
        PGXP_MatrixRegister(mat, ex);
    }
}

void Math_RotMatrixZxyNeg(SVECTOR* rot, MATRIX* mat)
{
    s32 a[5], b[4];

    RotHelperA(-rot->vz, -rot->vx, -rot->vy, a);
    mat->m[1][2] = (s16)a[0];
    mat->m[2][0] = (s16)a[1];
    mat->m[0][0] = (s16)a[2];
    mat->m[2][1] = (s16)a[3];
    mat->m[0][1] = (s16)a[4];
    RotHelperB(-rot->vz, -rot->vx, -rot->vy, b);
    mat->m[2][2] = (s16)b[0];
    mat->m[0][2] = (s16)b[1];
    mat->m[1][0] = (s16)b[2];
    mat->m[1][1] = (s16)b[3];

    if (g_PsxUsePgxp)
    {
        double ea[5], eb[4], ex[9];

        RotExactA(-rot->vz, -rot->vx, -rot->vy, ea);
        EX(1, 2) = ea[0];
        EX(2, 0) = ea[1];
        EX(0, 0) = ea[2];
        EX(2, 1) = ea[3];
        EX(0, 1) = ea[4];
        RotExactB(-rot->vz, -rot->vx, -rot->vy, eb);
        EX(2, 2) = eb[0];
        EX(0, 2) = eb[1];
        EX(1, 0) = eb[2];
        EX(1, 1) = eb[3];
        PGXP_MatrixRegister(mat, ex);
    }
}

void Math_RotMatrixZxyNegGte(SVECTOR* rot, MATRIX* mat)
{
    s32 t[9];

    RotHelperGte(-rot->vz, -rot->vx, -rot->vy, t);
    mat->m[2][0] = (s16)t[0];
    mat->m[0][0] = (s16)t[1];
    mat->m[2][1] = (s16)t[2];
    mat->m[0][1] = (s16)t[3];
    mat->m[2][2] = (s16)t[4];
    mat->m[0][2] = (s16)t[5];
    mat->m[1][0] = (s16)t[6];
    mat->m[1][1] = (s16)t[7];
    mat->m[1][2] = (s16)t[8];

    if (g_PsxUsePgxp)
    {
        double et[9], ex[9];

        RotExactGte(-rot->vz, -rot->vx, -rot->vy, et);
        EX(2, 0) = et[0];
        EX(0, 0) = et[1];
        EX(2, 1) = et[2];
        EX(0, 1) = et[3];
        EX(2, 2) = et[4];
        EX(0, 2) = et[5];
        EX(1, 0) = et[6];
        EX(1, 1) = et[7];
        EX(1, 2) = et[8];
        PGXP_MatrixRegister(mat, ex);
    }
}

void Math_RotMatrixXyz(SVECTOR* rot, MATRIX* mat)
{
    s32 a[5], b[4];

    RotHelperA(rot->vx, rot->vy, rot->vz, a);
    mat->m[0][2] = (s16)a[0];
    mat->m[1][0] = (s16)a[1];
    mat->m[1][1] = (s16)a[2];
    mat->m[2][0] = (s16)a[3];
    mat->m[2][1] = (s16)a[4];
    RotHelperB(rot->vx, rot->vy, rot->vz, b);
    mat->m[0][0] = (s16)b[0];
    mat->m[0][1] = (s16)b[1];
    mat->m[1][2] = (s16)b[2];
    mat->m[2][2] = (s16)b[3];

    if (g_PsxUsePgxp)
    {
        double ea[5], eb[4], ex[9];

        RotExactA(rot->vx, rot->vy, rot->vz, ea);
        EX(0, 2) = ea[0];
        EX(1, 0) = ea[1];
        EX(1, 1) = ea[2];
        EX(2, 0) = ea[3];
        EX(2, 1) = ea[4];
        RotExactB(rot->vx, rot->vy, rot->vz, eb);
        EX(0, 0) = eb[0];
        EX(0, 1) = eb[1];
        EX(1, 2) = eb[2];
        EX(2, 2) = eb[3];
        PGXP_MatrixRegister(mat, ex);
    }
}

void Math_RotMatrixXyxGte(SVECTOR* rot, MATRIX* mat)
{
    s32 t[9];

    RotHelperGte(rot->vx, rot->vy, rot->vz, t);
    mat->m[1][0] = (s16)t[0];
    mat->m[1][1] = (s16)t[1];
    mat->m[2][0] = (s16)t[2];
    mat->m[2][1] = (s16)t[3];
    mat->m[0][0] = (s16)t[4];
    mat->m[0][1] = (s16)t[5];
    mat->m[1][2] = (s16)t[6];
    mat->m[2][2] = (s16)t[7];
    mat->m[0][2] = (s16)t[8];

    if (g_PsxUsePgxp)
    {
        double et[9], ex[9];

        RotExactGte(rot->vx, rot->vy, rot->vz, et);
        EX(1, 0) = et[0];
        EX(1, 1) = et[1];
        EX(2, 0) = et[2];
        EX(2, 1) = et[3];
        EX(0, 0) = et[4];
        EX(0, 1) = et[5];
        EX(1, 2) = et[6];
        EX(2, 2) = et[7];
        EX(0, 2) = et[8];
        PGXP_MatrixRegister(mat, ex);
    }
}

MATRIX* Math_RotMatrixZ(s32 angle, MATRIX* mat)
{
    s32 s = Math_Sin(angle);
    s32 c = Math_Cos(angle);
    s32 k;
    s32 r0[3], r1[3];
    double ex[9];
    int    haveExact = g_PsxUsePgxp && PGXP_MatrixLookup(mat, ex);

    for (k = 0; k < 3; k++)
    {
        r0[k] = mat->m[0][k];
        r1[k] = mat->m[1][k];
    }
    for (k = 0; k < 3; k++)
    {
        mat->m[0][k] = (s16)(RotMul12(c, r0[k]) - RotMul12(s, r1[k]));
        mat->m[1][k] = (s16)(RotMul12(s, r0[k]) + RotMul12(c, r1[k]));
    }

    if (haveExact)
    {
        double es = sin(RotRad(angle));
        double ec = cos(RotRad(angle));

        for (k = 0; k < 3; k++)
        {
            double e0 = EX(0, k);
            double e1 = EX(1, k);

            EX(0, k) = ec * e0 - es * e1;
            EX(1, k) = es * e0 + ec * e1;
        }
        PGXP_MatrixRegister(mat, ex);
    }
    return mat;
}

/*
 * Math_MatrixTransform - Transform a vector by a matrix
 * Multiplies mat * vec, result in Q19.12
 */
void Math_MatrixVectorMul(MATRIX* mat, VECTOR3* in, VECTOR3* out)
{
    s32 x = in->vx, y = in->vy, z = in->vz;

    out->vx = ((s32)mat->m[0][0] * x + (s32)mat->m[0][1] * y + (s32)mat->m[0][2] * z) >> 12;
    out->vy = ((s32)mat->m[1][0] * x + (s32)mat->m[1][1] * y + (s32)mat->m[1][2] * z) >> 12;
    out->vz = ((s32)mat->m[2][0] * x + (s32)mat->m[2][1] * y + (s32)mat->m[2][2] * z) >> 12;

    out->vx += mat->t[0];
    out->vy += mat->t[1];
    out->vz += mat->t[2];
}

/*
 * ReadGeomOffset / ReadGeomScreen - GTE geometry parameter access.
 * Must return the LIVE GTE control registers: the game varies H
 * (projection distance) with camera FOV and uses it to scale screen-space
 * effect sizes. The old hardcoded 256/0 defaults silently skewed every
 * caller (flare depth gate, effect quad sizing).
 * gte_ReadGeomScreen(out) is a macro in inline_no_dmpsx.h; the old void()
 * fallback that ignored its out pointer is gone on purpose so stragglers
 * fail at link time instead of reading stale memory.
 */
extern unsigned int CFC2(int reg); /* PsyCross GTE control reg read */

void ReadGeomOffset(s32* ofx, s32* ofy)
{
    if (ofx) *ofx = (s32)CFC2(24) >> 16;
    if (ofy) *ofy = (s32)CFC2(25) >> 16;
}

s32 ReadGeomScreen(void)
{
    return (s32)(s16)CFC2(26);
}
