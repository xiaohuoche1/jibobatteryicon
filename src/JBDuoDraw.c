/*
 * JBDuoDraw.c — 季伯状态栏 · iPhone Duo 三合一圆形图标绘制层（纯 C + CG + CT）
 *
 * 几何权威：Duo图标/duo_render.py（官方线稿拟合，1080x540 坐标系）
 * 布局权威：Duo图标/duo_enhance_preview.py（16 态预览，已逐像素核对）
 *
 * 坐标系：直接使用 1080x540 原始几何（零换算，便于与 Python 对照），
 *         可视方形窗为 x∈[270,810]（540x540）。JBDuoDraw 入口把 540 窗
 *         等比 fit 到目标 rect、翻转 y，再平移 -270 进入 1080 坐标。
 *
 * 与 JBWifiDraw/JBCellularDraw 同构：入口整体翻转 y（图形用 y 向下设计坐标），
 *         CoreText 文字在 duoText 内再做局部翻转（Translate+Scale(1,-1)），
 *         并显式设置 kCTForegroundColorAttributeName（仅靠 context fill 着色
 *         在真机不可靠，见 JBCellularDraw.c 注释）。
 *
 * 安全：所有尺寸/半径 finite 与正值校验，偏移/字号/格数统一 clamp，
 *       防真机 _CGHandleAssert -> SIGABRT。
 */
#include "JBDuoDraw.h"

#include <math.h>
#include <stdio.h>
#include <string.h>
#include <CoreFoundation/CoreFoundation.h>
#include <CoreText/CoreText.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

/* ---------------- 几何常量（1080x540，与 duo_render.py 同源，勿凭记忆改） ---------------- */
#define DUO_WIN_X0    270.0    /* 可视方形窗左边界（窗 270..810，边长 540） */
#define DUO_BOX       540.0    /* 可视方形窗边长（fit 盒） */

#define DUO_CX        540.56   /* 环心 */
#define DUO_CY        266.38
#define DUO_RING_R    212.0    /* 环中线半径 */
#define DUO_RING_W    31.5     /* 环线宽 */
#define DUO_A_L       148.0    /* 环起点角（左下，PIL/CG 角 0=右、90=下、180=左、270=上） */
#define DUO_A_END     392.0    /* 环终点角（=32+360，经顶部大弧，底部 32..148 为开口） */
#define DUO_GAP_L     232.0    /* 环顶数字缺口左沿 */
#define DUO_GAP_R     308.0    /* 环顶数字缺口右沿 */

#define DUO_DOT_R     22.5     /* 单卡信号点半径 */
#define DUO_TRACK_A   0.28     /* 1.0.43#38 未填充轨道/暗槽透明度（原 0.20 偏淡） */
static const double DUO_DOT_ANG[4] = { 121.0, 100.0, 80.0, 60.0 }; /* 单卡 4 点，从左到右 */
/* 双卡 8 点：竞品真机实测共圆、关于 90° 垂直轴对称，角度 44.1..135.9（左->右），
 * 间隔约 13.1°。左半 4 点(i0..3)=主卡，右半 4 点(i4..7)=副卡，各自从外侧向中间点亮。 */
#define DUO_DOT_R8    19.0
static const double DUO_DOT_ANG8[8] = { 135.9, 123.0, 110.3, 97.4, 82.6, 69.7, 56.8, 44.1 };

#define DUO_WX        540.02   /* WiFi 圆心 */
#define DUO_WY        343.43
#define DUO_W_W       27.0     /* WiFi 弧线宽 */
/* 环心内容统一垂直锚点：单独显示的 WiFi（包围盒中心≈272.5）与 5G/4G 文字都对齐
 * 到这里，保证 WiFi↔5G 切换时中心线一致、不上下跳。几何环心 DUO_CY=266.38，
 * 取 270 做轻微光学补偿（底部有信号点）。旧值 306 让 5G 偏下约 38 单位（≈7pt）。 */
#define DUO_CONTENT_CY 270.0
static const double DUO_W_R[3] = { 32.2, 80.5, 133.2 }; /* 内 -> 外（点亮顺序） */
#define DUO_W_A0      229.7
#define DUO_W_A1      310.7

/* 水滴四段三次贝塞尔（1080 坐标，与 duo_enhance_preview.py DROP_SEG 一致） */
/* M540 303
 * C552 303 569 310 569 320
 * C569 330 548 342 540 349
 * C532 342 511 330 511 320
 * C511 310 528 303 540 303 Z */

/* ---------------- 全局状态 / 默认偏好 ---------------- */
static JBDuoState g_duoState;

/* 1.0.46 飞行模式切换静默窗口截止时间（CFAbsoluteTime 秒，0=未设置）。
 * 仅主线程读写，无需锁。 */
static double g_duoAirQuietUntil = 0.0;

void JBDuoSetAirQuiet(double untilAbs) {
    if (untilAbs > g_duoAirQuietUntil) g_duoAirQuietUntil = untilAbs;
}
int JBDuoAirQuiet(void) {
    if (g_duoAirQuietUntil <= 0.0) return 0;
    double now = CFAbsoluteTimeGetCurrent();
    if (now < g_duoAirQuietUntil) return 1;
    g_duoAirQuietUntil = 0.0; /* 过期自动清零 */
    return 0;
}

void JBDuoStateUpdate(const JBDuoState *s) {
    if (s) g_duoState = *s;
}
JBDuoState JBDuoStateGet(void) {
    return g_duoState;
}

JBDuoPrefs JBDuoDefaultPrefs(void) {
    JBDuoPrefs p;
    memset(&p, 0, sizeof(p));
    p.scale = 1.0;
    p.offX = 0.0;
    p.offY = 0.0;
    p.centerX = 0.0;
    p.centerY = 0.0;
    p.numPos = JB_DUO_NUM_OFF;   /* 默认原装极简：无数字 */
    p.fontScale = 1.0;
    p.bolt = 0;                  /* 默认无闪电 */
    p.stateColor = 0;            /* 默认统一前景色，不做状态配色 */
    p.netType = 0;               /* 默认不显示制式 */
    p.expanded = 0;
    p.adaptive = 1;              /* 1.0.43#37 默认跟随系统前景色自适应黑白 */
    p.colorMode = 0;             /* 默认自适应（与 adaptive=1 一致） */
    p.airplane = 1;             /* 飞行模式默认显示飞机剪影 */
    p.style = JB_DUO_STYLE_CLASSIC;  /* 默认经典原装圆环 */
    p.gapSize = 1;              /* 环顶缺口默认档位（仅新风格/缺口档位使用） */
    p.chargeSweep = 1;          /* 1.0.50：充电时画环上扫光（录屏同款） */
    p.sweepPhase = 0.0;
    return p;
}

/* ---------------- 基础工具 ---------------- */
typedef struct { double r, g, b; } DuoCol;

static DuoCol duoCol(double r, double g, double b) {
    DuoCol c = { r, g, b };
    return c;
}
static DuoCol duoInk(int dark) {
    /* 浅底用近黑 (20,20,22)，深底用纯白 */
    return dark ? duoCol(1.0, 1.0, 1.0)
                : duoCol(20.0/255.0, 20.0/255.0, 22.0/255.0);
}
static double duoClampD(double v, double lo, double hi) {
    if (!isfinite(v)) v = lo;
    if (v < lo) v = lo;
    if (v > hi) v = hi;
    return v;
}
static int duoClampI(int v, int lo, int hi) {
    if (v < lo) v = lo;
    if (v > hi) v = hi;
    return v;
}

/* 状态配色：充电绿 > 低电红 > 省电黄 > 前景色（与 HyperDuo 优先级一致）。
 * stateColor=0 时一律返回前景色（默认原装黑白极简）。 */
static DuoCol duoActiveColor(const JBDuoState *st, const JBDuoPrefs *pf, DuoCol ink) {
    if (!pf->stateColor) return ink;
    if (st->charging)
        return duoCol(52.0/255.0, 199.0/255.0, 89.0/255.0);   /* 充电绿 */
    if (st->batteryPct <= 20)
        return duoCol(255.0/255.0, 59.0/255.0, 48.0/255.0);   /* 危险红 */
    if (st->lowPower)
        return duoCol(255.0/255.0, 204.0/255.0, 0.0/255.0);   /* 省电黄 */
    return ink;
}

/* 颜色模式：0=自适应（跟随 st->dark）、1=固定白、2=固定近黑。
 * 旧版 3=自定义 hex 已下线（偏好值 3 在读取侧归并到 0）。 */
static DuoCol duoInkFor(const JBDuoState *st, const JBDuoPrefs *pf) {
    switch (pf->colorMode) {
        case 1: return duoCol(1.0, 1.0, 1.0);
        case 2: return duoCol(20.0/255.0, 20.0/255.0, 22.0/255.0);
        case 0:
        default:
            /* 自适应：无条件跟随采集侧 st->dark（深底白 / 浅底黑）。旧 pf.adaptive
             * 字段仅保留兼容，不再参与判定，避免选了「自适应」却被盘上残留的
             * 旧 DuoAdaptiveColor=0 拉回固定黑。 */
            return duoInk(st->dark);
    }
}

/* ---------------- 图元 ---------------- */

/* 圆弧（采样折线 + 圆头，CG 抗锯齿；与 JBWifiDraw.wfArcPath 同法，真机平滑）。
 * 角度按 y 向下数学约定（cos/sin），调用时 CTM 已翻转 y。N 为折线采样段数。 */
static void duoArcN(CGContextRef c, double cx, double cy, double r,
                    double a0, double a1, double w, DuoCol col, double alpha,
                    int N) {
    if (!c || r <= 0.0 || w <= 0.0 || N <= 0) return;
    if (!isfinite(cx) || !isfinite(cy) || !isfinite(r) || !isfinite(w)) return;
    CGContextSaveGState(c);
    CGContextSetRGBStrokeColor(c, col.r, col.g, col.b, alpha);
    CGContextSetLineWidth(c, w);
    CGContextSetLineCap(c, kCGLineCapRound);
    CGContextBeginPath(c);
    for (int i = 0; i <= N; i++) {
        double t = (double)i / (double)N;
        double a = (a0 + (a1 - a0) * t) * (double)M_PI / 180.0;
        double x = cx + r * cos(a);
        double y = cy + r * sin(a);
        if (i == 0) CGContextMoveToPoint(c, x, y);
        else CGContextAddLineToPoint(c, x, y);
    }
    CGContextStrokePath(c);
    CGContextRestoreGState(c);
}

/* 标准平滑圆弧（120 段采样）。 */
static void duoArc(CGContextRef c, double cx, double cy, double r,
                   double a0, double a1, double w, DuoCol col, double alpha) {
    duoArcN(c, cx, cy, r, a0, a1, w, col, alpha, 120);
}

/* 实心圆点（信号点）。 */
static void duoDot(CGContextRef c, double x, double y, double r,
                   DuoCol col, double alpha) {
    if (!c || r <= 0.0) return;
    if (!isfinite(x) || !isfinite(y) || !isfinite(r)) return;
    CGContextSaveGState(c);
    CGContextSetRGBFillColor(c, col.r, col.g, col.b, alpha);
    CGContextFillEllipseInRect(c, CGRectMake(x - r, y - r, 2.0 * r, 2.0 * r));
    CGContextRestoreGState(c);
}

/* ---------------- 液态玻璃风格（1.0.47 同号追加） ---------------- */

static DuoCol duoBlendCol(DuoCol a, DuoCol b, double t) {
    if (!isfinite(t)) t = 0.0;
    if (t < 0.0) t = 0.0;
    if (t > 1.0) t = 1.0;
    return duoCol(a.r + (b.r - a.r) * t,
                  a.g + (b.g - a.g) * t,
                  a.b + (b.b - a.b) * t);
}

/* 沿角度区间 [a0,a1] 分段插值的渐变圆弧（圆头）。n 段、每段少量采样；
 * 段间角度轻微重叠 0.6° 防接缝，两端补同色圆点保证圆头完整。 */
static void duoGradientArc(CGContextRef c, double cx, double cy, double r,
                            double a0, double a1, double w,
                            DuoCol c0, DuoCol c1, int n, double alpha) {
    if (!c || r <= 0.0 || w <= 0.0 || a1 <= a0 || n <= 0 || alpha <= 0.0) return;
    if (!isfinite(cx) || !isfinite(cy) || !isfinite(r) || !isfinite(w)) return;
    if (n > 160) n = 160;
    if (n < 2) n = 2;
    for (int i = 0; i < n; i++) {
        double t0 = (double)i / (double)n;
        double t1 = (double)(i + 1) / (double)n;
        double aa0 = a0 + (a1 - a0) * t0;
        double aa1 = a0 + (a1 - a0) * t1 + 0.6;   /* 轻微重叠防缝 */
        DuoCol col = duoBlendCol(c0, c1, (t0 + t1) * 0.5);
        duoArcN(c, cx, cy, r, aa0, aa1, w, col, alpha, 6);
    }
    double rad0 = a0 * (double)M_PI / 180.0;
    double rad1 = a1 * (double)M_PI / 180.0;
    duoDot(c, cx + r * cos(rad0), cy + r * sin(rad0), w * 0.5, c0, alpha);
    duoDot(c, cx + r * cos(rad1), cy + r * sin(rad1), w * 0.5, c1, alpha);
}

/* 玻璃电量弧渐变端点：默认青绿（TEAL→CYAN，玻璃标志色）；开启状态配色后
 * 与 duoActiveColor 同判定切换 充电绿→青 / 低电红→橙 / 省电黄→青。 */
static void duoGlassGradient(const JBDuoState *st, const JBDuoPrefs *pf,
                             DuoCol *c0, DuoCol *c1) {
    DuoCol teal = duoCol(52.0/255.0, 211.0/255.0, 153.0/255.0);
    DuoCol cyan = duoCol(45.0/255.0, 226.0/255.0, 230.0/255.0);
    if (pf->stateColor) {
        if (st->charging) {
            *c0 = duoCol(52.0/255.0, 199.0/255.0, 89.0/255.0);
            *c1 = cyan;
            return;
        }
        if (st->batteryPct <= 20) {
            *c0 = duoCol(255.0/255.0, 59.0/255.0, 48.0/255.0);
            *c1 = duoCol(255.0/255.0, 149.0/255.0, 0.0);
            return;
        }
        if (st->lowPower) {
            *c0 = duoCol(255.0/255.0, 204.0/255.0, 0.0);
            *c1 = teal;
            return;
        }
    }
    *c0 = teal;
    *c1 = cyan;
}

/* 液态玻璃底衬：柔边投影 + 半透明玻璃圆盘 + 细描边 + 顶部弧形高光。
 * 白色系材质按【真实背景深浅 st->dark】调 alpha（不随用户固定图标色变化）；
 * 坐标为 1080 设计空间，与 duoArc 同一 CTM。CoreGraphics 无法做真实背景高斯
 * 模糊，这里以半透明 + 径向渐变柔影 + 高光模拟玻璃质感。 */
static void duoGlassBackdrop(CGContextRef c, int dark) {
    if (!c) return;
    const double R = 248.0;
    const double cx = DUO_CX;
    const double cy = DUO_CY;

    /* 1) 柔边外投影：环带径向渐变（内圈透明、外缘渐隐），中心略偏下。
     *    用三停点让阴影只落在圆盘外缘，不污染圆盘内部。 */
    double shA = dark ? 90.0/255.0 : 30.0/255.0;
    CGColorSpaceRef cs = CGColorSpaceCreateDeviceRGB();
    if (cs) {
        CGFloat locs[3] = { 0.0, 0.5, 1.0 };
        CGFloat comps[12] = {
            0.0, 0.0, 0.0, 0.0,
            0.0, 0.0, 0.0, shA,
            0.0, 0.0, 0.0, 0.0
        };
        CGGradientRef g = CGGradientCreateWithColorComponents(cs, comps, locs, 3);
        if (g) {
            CGContextSaveGState(c);
            CGContextDrawRadialGradient(c, g,
                CGPointMake(cx, cy + 12.0), R - 12.0,
                CGPointMake(cx, cy + 12.0), R + 12.0, 0);
            CGContextRestoreGState(c);
            CGGradientRelease(g);
        }
        CGColorSpaceRelease(cs);
    }

    /* 2) 玻璃圆盘填充（浅底更实、深底更透） */
    double fillA = dark ? 26.0/255.0 : 150.0/255.0;
    duoDot(c, cx, cy, R, duoCol(1.0, 1.0, 1.0), fillA);

    /* 3) 圆盘细描边 */
    double edgeA = dark ? 90.0/255.0 : 150.0/255.0;
    duoArc(c, cx, cy, R, 0.0, 360.0, 4.0, duoCol(1.0, 1.0, 1.0), edgeA);

    /* 4) 顶部弧形高光（205°..335° 跨正上方）：概念预览为线宽 8、alpha150 的
     *    高光先高斯模糊再叠清晰层；C 无模糊，用宽低 alpha 层 + 线宽 8 清晰层模拟。 */
    duoArc(c, cx, cy, R, 205.0, 335.0, 13.0, duoCol(1.0, 1.0, 1.0), 0.16);
    duoArc(c, cx, cy, R, 205.0, 335.0, 8.0, duoCol(1.0, 1.0, 1.0), 0.59);
}

/* 水滴路径（四段 cubic），调用方负责 fill。 */
static void duoDropPath(CGContextRef c) {
    CGMutablePathRef p = CGPathCreateMutable();
    CGPathMoveToPoint(p, NULL, 540.0, 303.0);
    CGPathAddCurveToPoint(p, NULL, 552.0, 303.0, 569.0, 310.0, 569.0, 320.0);
    CGPathAddCurveToPoint(p, NULL, 569.0, 330.0, 548.0, 342.0, 540.0, 349.0);
    CGPathAddCurveToPoint(p, NULL, 532.0, 342.0, 511.0, 330.0, 511.0, 320.0);
    CGPathAddCurveToPoint(p, NULL, 511.0, 310.0, 528.0, 303.0, 540.0, 303.0);
    CGPathCloseSubpath(p);
    CGContextAddPath(c, p);
    CGPathRelease(p);
}

static void duoDrop(CGContextRef c, DuoCol col, double alpha) {
    CGContextSaveGState(c);
    CGContextSetRGBFillColor(c, col.r, col.g, col.b, alpha);
    duoDropPath(c);
    CGContextFillPath(c);
    CGContextRestoreGState(c);
}

/* 充电闪电（7 点归一化多边形，与 JBWifiDraw.wfDecoBolt 同形）。 */
static void duoBolt(CGContextRef c, double cx, double cy, double w, double h,
                     DuoCol col, double alpha) {
    static const double q[7][2] = {
        {0.55, 0.00}, {0.10, 0.56}, {0.42, 0.56}, {0.30, 1.00},
        {0.92, 0.38}, {0.60, 0.38}, {0.74, 0.00}
    };
    if (!c || w <= 0.0 || h <= 0.0) return;
    CGMutablePathRef p = CGPathCreateMutable();
    for (int i = 0; i < 7; i++) {
        double x = cx + (q[i][0] - 0.5) * w;
        double y = cy + (q[i][1] - 0.5) * h;
        if (i == 0) CGPathMoveToPoint(p, NULL, x, y);
        else CGPathAddLineToPoint(p, NULL, x, y);
    }
    CGPathCloseSubpath(p);
    CGContextSaveGState(c);
    CGContextSetRGBFillColor(c, col.r, col.g, col.b, alpha);
    CGContextAddPath(c, p);
    CGContextFillPath(c);
    CGContextRestoreGState(c);
    CGPathRelease(p);
}

/* 飞行模式飞机剪影（移植竞品 DuoBarView.m:146-176 贝塞尔，436 设计空间、中心
 * (237,211)；局部 CTM 缩放到本层 1080 坐标并对齐中心内容区 y≈318）。
 * 调用时已在中心组 CTM（含 centerX/Y 偏移）内；竞品坐标已含 YA(v)=v-18 上移。 */
static void duoAirplane(CGContextRef c, DuoCol col, double alpha) {
    if (!c || alpha <= 0.0) return;
    const double k = DUO_RING_R / 163.0;   /* 436 空间 -> 1080 空间比例 */
    CGMutablePathRef p = CGPathCreateMutable();
    CGPathMoveToPoint(p, NULL, 237.0, 125.0);
    CGPathAddCurveToPoint(p, NULL, 230.0,125.0, 226.0,133.0, 225.0,145.0);
    CGPathAddLineToPoint(p, NULL, 221.0,187.0);
    CGPathAddLineToPoint(p, NULL, 165.0,221.0);
    CGPathAddCurveToPoint(p, NULL, 157.0,226.0, 154.0,233.0, 156.0,239.0);
    CGPathAddCurveToPoint(p, NULL, 158.0,245.0, 166.0,246.0, 174.0,243.0);
    CGPathAddLineToPoint(p, NULL, 221.0,226.0);
    CGPathAddLineToPoint(p, NULL, 220.0,260.0);
    CGPathAddLineToPoint(p, NULL, 196.0,279.0);
    CGPathAddCurveToPoint(p, NULL, 191.0,283.0, 190.0,289.0, 193.0,293.0);
    CGPathAddCurveToPoint(p, NULL, 196.0,297.0, 202.0,296.0, 207.0,294.0);
    CGPathAddLineToPoint(p, NULL, 237.0,282.0);
    CGPathAddLineToPoint(p, NULL, 267.0,294.0);
    CGPathAddCurveToPoint(p, NULL, 272.0,296.0, 278.0,297.0, 281.0,293.0);
    CGPathAddCurveToPoint(p, NULL, 284.0,289.0, 283.0,283.0, 278.0,279.0);
    CGPathAddLineToPoint(p, NULL, 254.0,260.0);
    CGPathAddLineToPoint(p, NULL, 253.0,226.0);
    CGPathAddLineToPoint(p, NULL, 300.0,243.0);
    CGPathAddCurveToPoint(p, NULL, 308.0,246.0, 316.0,245.0, 318.0,239.0);
    CGPathAddCurveToPoint(p, NULL, 320.0,233.0, 317.0,226.0, 309.0,221.0);
    CGPathAddLineToPoint(p, NULL, 253.0,187.0);
    CGPathAddLineToPoint(p, NULL, 249.0,145.0);
    CGPathAddCurveToPoint(p, NULL, 248.0,133.0, 244.0,125.0, 237.0,125.0);
    CGPathCloseSubpath(p);

    CGContextSaveGState(c);
    /* 竞品 (237,211) -> 本层中心内容区 (DUO_CX,318)，再按 k 缩放 */
    CGContextTranslateCTM(c, DUO_CX, 318.0);
    CGContextScaleCTM(c, k, k);
    CGContextTranslateCTM(c, -237.0, -211.0);
    CGContextSetRGBFillColor(c, col.r, col.g, col.b, alpha);
    CGContextAddPath(c, p);
    CGContextFillPath(c);
    CGContextRestoreGState(c);
    CGPathRelease(p);
}

/* WiFi 矢量绘制已参数化到 duoWifiW（支持细线线宽），统一入口为 duoModernWifi。 */

/* 1.0.47 第三方 WiFi 快照有效性检测：缩到 48×36 读 alpha 分布，判断它是否是
 * 「透明背景 + 笔画形状」的图标蒙版。无 alpha 通道、或几乎全不透明（第三方插件的
 * 不透明方形图标/黑底块、误捕到不透明容器）时返回 0，让绘制层回退内置矢量，避免
 * ClipToMask 把整个矩形染成实心黑块（真机 08:01 截图反馈）。检测上下文创建失败时
 * 保守返回 1，不误杀正常快照。 */
int JBDuoWifiSnapshotValid(CGImageRef img, double *opaqueRatio,
                           double *transparentRatio, int *alphaInfo) {
    if (opaqueRatio) *opaqueRatio = 0.0;
    if (transparentRatio) *transparentRatio = 0.0;
    if (alphaInfo) *alphaInfo = (int)kCGImageAlphaNone;
    if (!img) return 0;

    CGImageAlphaInfo ai = CGImageGetAlphaInfo(img);
    if (alphaInfo) *alphaInfo = (int)ai;
    /* 完全没有 alpha 通道：ClipToMask 会把整图当不透明蒙版 -> 实心矩形 */
    if (ai == kCGImageAlphaNone ||
        ai == kCGImageAlphaNoneSkipFirst ||
        ai == kCGImageAlphaNoneSkipLast) {
        return 0;
    }

    const size_t W = 48, H = 36;
    unsigned char px[W * H * 4];
    memset(px, 0, sizeof(px));
    CGColorSpaceRef cs = CGColorSpaceCreateDeviceRGB();
    CGContextRef cx = CGBitmapContextCreate(px, W, H, 8, W * 4, cs,
                                            kCGImageAlphaPremultipliedLast);
    CGColorSpaceRelease(cs);
    if (!cx) return 1; /* 检测失败不阻塞，保守放行 */
    CGContextDrawImage(cx, CGRectMake(0.0, 0.0, (CGFloat)W, (CGFloat)H), img);
    CGContextRelease(cx);

    long opaque = 0, transparent = 0;
    const long total = (long)W * (long)H;
    for (size_t i = 0; i < W * H; i++) {
        unsigned char a = px[i * 4 + 3];
        if (a >= 240) opaque++;
        else if (a <= 16) transparent++;
    }
    double op = (double)opaque / (double)total;
    double tr = (double)transparent / (double)total;
    if (opaqueRatio) *opaqueRatio = op;
    if (transparentRatio) *transparentRatio = tr;

    /* 正常 WiFi 图标：透明背景占多数（tr≥6%）、有笔画（op≥2%）、笔画覆盖率合理
     * （op≤60%；系统/第三方透明底 WiFi 图标通常 <45%）。实心黑块 op≈1/tr≈0、
     * 近实心方块（op>60%）被拒；全透明空白 op≈0 也回退矢量。 */
    return (tr >= 0.06 && op >= 0.02 && op <= 0.60) ? 1 : 0;
}

/* 1.0.46 第三方 WiFi 图标快照绘制：把系统 WiFi glyph 隐藏前捕获的 CGImage 当作
 * alpha 蒙版，用 Duo 当前主题色 ink（自适应黑白 / VPN 蓝 / 固定色）染色填充，
 * 形状完全跟随第三方图标插件（替换 image / layer.contents / drawRect / 子视图
 * 均生效）。锚点与 duoWifi 严格同源：视觉中心 y = DUO_WY + dy - 63.81*scale
 * （63.81 是内置三弧+水滴视觉中心相对弧圆心的偏移），按快照宽高比 fit 进
 * 200×150 设计盒再乘 scale，dx/dy 与 duoWifi 同语义（center 模式 dy=-96 上移）。
 * 外层 CTM 已 y 翻转，这里再做一次局部翻转 + ClipToMask，保证位图正向、不颠倒。
 * 1.0.47：返回 1=已用快照绘制；0=快照无效（无 alpha/实心块），调用方回退矢量。 */
static int duoWifiGlyph(CGContextRef c, CGImageRef img, DuoCol ink,
                        double scale, double dx, double dy) {
    if (!c || !img || scale <= 0.0) return 0;
    if (!JBDuoWifiSnapshotValid(img, NULL, NULL, NULL)) return 0;
    size_t iw = CGImageGetWidth(img);
    size_t ih = CGImageGetHeight(img);
    if (iw == 0 || ih == 0) return 0;

    const double baseW = 200.0;   /* 内置 WiFi 三弧+水滴的视觉包围盒（1080 空间） */
    const double baseH = 150.0;
    double aspect = (double)iw / (double)ih;
    if (!isfinite(aspect) || aspect <= 0.0) aspect = 1.33;
    double w = baseW * scale;
    double h = w / aspect;
    if (h > baseH * scale) { h = baseH * scale; w = h * aspect; }
    if (w < 1.0 || h < 1.0 || !isfinite(w) || !isfinite(h)) return 0;

    /* 锚点必须与 duoWifi 严格一致：矢量弧圆心在 (DUO_WX,DUO_WY)=(540,343.43)，
     * 三弧+水滴的视觉中心在 y≈279.6（相对圆心 -63.81，含线宽包围盒中心）。
     * 缩放 scale 时该偏移同步缩放、再叠加 dy；旧公式 cy=272+dy 不随 scale 缩放，
     * scale=0.6 时快照比矢量高约 33 单位，充电上下布局会与闪电重叠。 */
    double cx = DUO_WX + dx;
    double cy = DUO_WY + dy - 63.81 * scale;
    CGRect r = CGRectMake(cx - w * 0.5, cy - h * 0.5, w, h);
    if (!isfinite(r.origin.x) || !isfinite(r.origin.y)) return 0;

    CGContextSaveGState(c);
    /* 移到矩形左下角（y 向下坐标系里 r.origin.y+h 为底边），再局部 y 翻转，
     * 使 ClipToMask 的图像按标准 CG 坐标正向绘制。 */
    CGContextTranslateCTM(c, r.origin.x, r.origin.y + r.size.height);
    CGContextScaleCTM(c, 1.0, -1.0);
    CGRect lr = CGRectMake(0.0, 0.0, r.size.width, r.size.height);
    CGContextClipToMask(c, lr, img);
    CGContextSetRGBFillColor(c, ink.r, ink.g, ink.b, 1.0);
    CGContextFillRect(c, lr);
    CGContextRestoreGState(c);
    return 1;
}

/* WiFi 统一入口见 duoModernWifi（快照优先，否则 duoWifiW 矢量，支持细线/变色）。 */

/* 纯色文字（CoreText）。在已整体翻转 y 的设计坐标系里，于 (cx,cy) 中心绘制；
 * 内部再做一次局部 y 翻转让 CoreText 正向。必须显式设前景色属性。 */
static void duoTextA(CGContextRef c, const char *utf8,
                    double cx, double cy, double size, DuoCol col, double alpha) {
    if (!c || !utf8 || !*utf8 || size <= 0.0) return;
    if (!isfinite(cx) || !isfinite(cy) || !isfinite(size)) return;
    if (!isfinite(alpha)) alpha = 1.0;
    if (alpha < 0.0) alpha = 0.0;
    if (alpha > 1.0) alpha = 1.0;

    CFStringRef str = CFStringCreateWithCString(NULL, utf8, kCFStringEncodingUTF8);
    if (!str) return;
    /* 1.0.43#38：优先系统强调粗体（iOS 上即 SF Pro Bold，与竞品/系统数字一致），
     * 不可用时回退 Helvetica-Bold。纯 C CoreText，SB/Prefs 双进程安全。 */
    CTFontRef font = CTFontCreateUIFontForLanguage(kCTFontUIFontEmphasizedSystem,
                                                   size, NULL);
    if (!font) {
        CFStringRef fontName = CFStringCreateWithCString(NULL, "Helvetica-Bold",
                                                         kCFStringEncodingUTF8);
        font = fontName ? CTFontCreateWithName(fontName, size, NULL) : NULL;
        if (fontName) CFRelease(fontName);
    }
    if (!font) { CFRelease(str); return; }

    CGColorRef fg = CGColorCreateGenericRGB(col.r, col.g, col.b, alpha);
    CFTypeRef keys[2] = { kCTFontAttributeName, kCTForegroundColorAttributeName };
    CFTypeRef vals[2] = { font, fg };
    CFDictionaryRef attr = CFDictionaryCreate(NULL, keys, vals, 2,
                            &kCFTypeDictionaryKeyCallBacks,
                            &kCFTypeDictionaryValueCallBacks);
    if (fg) CFRelease(fg);

    CFAttributedStringRef as = CFAttributedStringCreate(NULL, str, attr);
    CTLineRef line = as ? CTLineCreateWithAttributedString(as) : NULL;
    if (line) {
        CGFloat ascent = 0.0, descent = 0.0;
        double width = CTLineGetTypographicBounds(line, &ascent, &descent, NULL);

        CGContextSaveGState(c);
        CGContextTranslateCTM(c, cx, cy);
        CGContextScaleCTM(c, 1.0, -1.0);
        CGFloat px = (CGFloat)(-width * 0.5);
        CGFloat py = (CGFloat)((descent - ascent) * 0.5); /* 视觉中心对齐 */
        CGContextSetTextPosition(c, px, py);
        CGContextSetTextDrawingMode(c, kCGTextFill);
        CTLineDraw(line, c);
        CGContextRestoreGState(c);
    }

    if (line) CFRelease(line);
    if (as) CFRelease(as);
    if (attr) CFRelease(attr);
    CFRelease(font);
    CFRelease(str);
}

/* 不透明文字（经典/玻璃路径沿用原 6 参签名，零改动）。 */
static void duoText(CGContextRef c, const char *utf8,
                    double cx, double cy, double size, DuoCol col) {
    duoTextA(c, utf8, cx, cy, size, col, 1.0);
}

/* ================= 1.0.47 同号追加：5 个新风格 + 细节增强（style>=2） ================= */

/* 环顶缺口档位：0 小(52°) / 1 默认(76°) / 2 大(100°)。仅 RING 模式使用。 */
static void duoGapAngles(int gapSize, double *gL, double *gR) {
    if (gapSize == 0) { *gL = 244.0; *gR = 296.0; }
    else if (gapSize == 2) { *gL = 220.0; *gR = 320.0; }
    else { *gL = DUO_GAP_L; *gR = DUO_GAP_R; }
}

/* 信号点按强度变色：1 格红 / 2 格黄 / ≥3 格绿（仅作用于点亮的点）。 */
static DuoCol duoSignalTint(int bars) {
    if (bars <= 1) return duoCol(255.0/255.0, 59.0/255.0, 48.0/255.0);
    if (bars == 2) return duoCol(255.0/255.0, 204.0/255.0, 0.0/255.0);
    return duoCol(52.0/255.0, 199.0/255.0, 89.0/255.0);
}

/* WiFi 按格数变色：1 格红 / 2 格黄 / 3 格系统蓝。 */
static DuoCol duoWifiTint(int bars) {
    if (bars <= 1) return duoCol(255.0/255.0, 59.0/255.0, 48.0/255.0);
    if (bars == 2) return duoCol(255.0/255.0, 204.0/255.0, 0.0/255.0);
    return duoCol(10.0/255.0, 132.0/255.0, 255.0/255.0);
}

/* 电量数字按电量变色：≤20 红 / ≤30 黄 / 其余前景色。 */
static DuoCol duoNumTint(int pct, DuoCol ink) {
    if (pct <= 20) return duoCol(255.0/255.0, 59.0/255.0, 48.0/255.0);
    if (pct <= 30) return duoCol(255.0/255.0, 204.0/255.0, 0.0/255.0);
    return ink;
}

/* 信号点形态：0 圆点 / 1 竖条（胶囊）/ 2 菱形 / 3 竖线（细胶囊）。
 * 胶囊用 FillEllipseInRect（宽<高时两端自然半圆），规避 CGPathAddRoundedRect
 * 半径超短边一半触发的 _CGHandleAssert。 */
static void duoSignalShape(CGContextRef c, double x, double y, int shape,
                           double r, DuoCol col, double alpha) {
    if (!c || r <= 0.0 || alpha <= 0.0) return;
    if (shape == 1 || shape == 3) {
        double w = (shape == 1) ? r * 0.95 : r * 0.55;
        double h = (shape == 1) ? r * 2.30 : r * 2.55;
        if (w <= 0.0 || h <= 0.0) return;
        CGContextSaveGState(c);
        CGContextSetRGBFillColor(c, col.r, col.g, col.b, alpha);
        CGContextFillEllipseInRect(c, CGRectMake(x - w * 0.5, y - h * 0.5, w, h));
        CGContextRestoreGState(c);
    } else if (shape == 2) {
        double d = r * 1.18;
        CGMutablePathRef p = CGPathCreateMutable();
        CGPathMoveToPoint(p, NULL, x, y - d);
        CGPathAddLineToPoint(p, NULL, x + d, y);
        CGPathAddLineToPoint(p, NULL, x, y + d);
        CGPathAddLineToPoint(p, NULL, x - d, y);
        CGPathCloseSubpath(p);
        CGContextSaveGState(c);
        CGContextSetRGBFillColor(c, col.r, col.g, col.b, alpha);
        CGContextAddPath(c, p);
        CGContextFillPath(c);
        CGContextRestoreGState(c);
        CGPathRelease(p);
    } else {
        duoDot(c, x, y, r, col, alpha);
    }
}

/* 充电闪电圆形徽章底：淡实心圆 + 细描边（r 由调用方按闪电尺寸给）。 */
static void duoBoltBadge(CGContextRef c, double cx, double cy, double r,
                         DuoCol col, double alpha) {
    if (!c || r <= 0.0 || alpha <= 0.0) return;
    duoDot(c, cx, cy, r, col, 0.16 * alpha);
    duoArc(c, cx, cy, r, 0.0, 360.0, r * 0.10, col, 0.55 * alpha);
}

/* 可指定线宽的内置矢量 WiFi（duoWifi 的参数化版本，供「WiFi 细线」使用）。 */
static void duoWifiW(CGContextRef c, int bars, DuoCol col,
                     double scale, double dx, double dy, double ww) {
    if (!c || scale <= 0.0 || ww <= 0.0) return;
    double ccx = DUO_WX + dx;
    double ccy = DUO_WY + dy;
    for (int k = 0; k < 3; k++) {
        double alpha = (k < bars) ? 1.0 : DUO_TRACK_A;
        duoArc(c, ccx, ccy, DUO_W_R[k] * scale,
               DUO_W_A0, DUO_W_A1, ww * scale, col, alpha);
    }
    CGContextSaveGState(c);
    CGContextTranslateCTM(c, DUO_WX + dx, DUO_WY + dy);
    CGContextScaleCTM(c, scale, scale);
    CGContextTranslateCTM(c, -DUO_WX, -DUO_WY);
    duoDrop(c, col, 1.0);
    CGContextRestoreGState(c);
}

/* 现代风格 WiFi 统一入口：第三方快照优先（染色），否则矢量；支持细线/变色。 */
static void duoModernWifi(CGContextRef c, CGImageRef glyph, int bars, DuoCol col,
                         double scale, double dx, double dy, double ww) {
    if (glyph && duoWifiGlyph(c, glyph, col, scale, dx, dy)) return;
    if (ww <= 0.0) ww = DUO_W_W;
    duoWifiW(c, bars, col, scale, dx, dy, ww);
}

/* 数字缓冲：可选百分号。 */
static void duoNumBuf(char *buf, size_t n, int pct, int addPct) {
    if (!buf || n == 0) return;
    if (addPct) snprintf(buf, n, "%d%%", pct);
    else snprintf(buf, n, "%d", pct);
}

/* 多色标渐变（糖果风格）：按绝对角 t∈[0,1] 在 stops 间插值。 */
typedef struct { double t; DuoCol c; } DuoStop;
static DuoCol duoStopsCol(const DuoStop *stops, int n, double t) {
    if (n <= 0 || !stops) return duoCol(0, 0, 0);
    if (t <= stops[0].t) return stops[0].c;
    if (t >= stops[n - 1].t) return stops[n - 1].c;
    for (int i = 0; i < n - 1; i++) {
        if (t >= stops[i].t && t <= stops[i + 1].t) {
            double span = stops[i + 1].t - stops[i].t;
            double u = (span > 1e-9) ? (t - stops[i].t) / span : 0.0;
            return duoBlendCol(stops[i].c, stops[i + 1].c, u);
        }
    }
    return stops[n - 1].c;
}

/* 沿弧 [a0,a1] 画多色标渐变弧；颜色按绝对角（相对 DUO_A_L..DUO_A_END）映射，
 * 保证 RING 缺口左右两段颜色跨缺口连续。 */
static void duoMultiArc(CGContextRef c, double cx, double cy, double r,
                        double a0, double a1, double w,
                        const DuoStop *stops, int n, double alpha) {
    if (!c || r <= 0.0 || w <= 0.0 || a1 <= a0 || n <= 0 || alpha <= 0.0) return;
    int N = 96;
    for (int i = 0; i < N; i++) {
        double t0 = (double)i / (double)N;
        double t1 = (double)(i + 1) / (double)N;
        double aa0 = a0 + (a1 - a0) * t0;
        double aa1 = a0 + (a1 - a0) * t1 + 0.6;
        double ta = (aa0 - DUO_A_L) / (DUO_A_END - DUO_A_L);
        double tb = (aa1 - DUO_A_L) / (DUO_A_END - DUO_A_L);
        DuoCol col = duoStopsCol(stops, n, (ta + tb) * 0.5);
        duoArcN(c, cx, cy, r, aa0, aa1, w, col, alpha, 6);
    }
    double rad0 = a0 * (double)M_PI / 180.0;
    double rad1 = a1 * (double)M_PI / 180.0;
    DuoCol c0 = duoStopsCol(stops, n, (a0 - DUO_A_L) / (DUO_A_END - DUO_A_L));
    DuoCol c1 = duoStopsCol(stops, n, (a1 - DUO_A_L) / (DUO_A_END - DUO_A_L));
    duoDot(c, cx + r * cos(rad0), cy + r * sin(rad0), w * 0.5, c0, alpha);
    duoDot(c, cx + r * cos(rad1), cy + r * sin(rad1), w * 0.5, c1, alpha);
}

/* 可见弧段（RING 缺口为两段，OFF/CENTER 为整弧一段），返回段数与总角度长度。 */
typedef struct { double a0, a1; } DuoSeg;
static int duoVisibleSegs(int ringMode, double gL, double gR,
                          DuoSeg segs[2], double *total) {
    if (ringMode) {
        segs[0].a0 = DUO_A_L; segs[0].a1 = gL;
        segs[1].a0 = gR;      segs[1].a1 = DUO_A_END;
        *total = (gL - DUO_A_L) + (DUO_A_END - gR);
        return 2;
    }
    segs[0].a0 = DUO_A_L; segs[0].a1 = DUO_A_END;
    *total = DUO_A_END - DUO_A_L;
    return 1;
}

/* 把沿可见弧的累计角度长度 len 映射回真实角度（跨缺口段时跳到下一段）。 */
static double duoSegAngle(const DuoSeg *segs, int n, double total, double len) {
    if (!segs || n <= 0) return DUO_A_L;
    if (len <= 0.0) return segs[0].a0;
    if (len >= total) return segs[n - 1].a1;
    double acc = 0.0;
    for (int i = 0; i < n; i++) {
        double L = segs[i].a1 - segs[i].a0;
        if (len <= acc + L) return segs[i].a0 + (len - acc);
        acc += L;
    }
    return segs[n - 1].a1;
}

/* 能量光效背景：径向辉光底 + 外环装饰细环 + 48 粒子刻度。 */
static void duoEnergyBackdrop(CGContextRef c, int dark) {
    if (!c) return;
    const double R = 250.0;
    CGColorSpaceRef cs = CGColorSpaceCreateDeviceRGB();
    if (cs) {
        CGFloat locs[2] = { 0.0, 1.0 };
        CGFloat comps[8];
        if (dark) {
            comps[0]=16.0/255.0; comps[1]=44.0/255.0; comps[2]=86.0/255.0; comps[3]=0.55;
            comps[4]=16.0/255.0; comps[5]=44.0/255.0; comps[6]=86.0/255.0; comps[7]=0.0;
        } else {
            comps[0]=205.0/255.0; comps[1]=228.0/255.0; comps[2]=255.0/255.0; comps[3]=0.50;
            comps[4]=205.0/255.0; comps[5]=228.0/255.0; comps[6]=255.0/255.0; comps[7]=0.0;
        }
        CGGradientRef g = CGGradientCreateWithColorComponents(cs, comps, locs, 2);
        if (g) {
            CGContextSaveGState(c);
            CGContextDrawRadialGradient(c, g,
                CGPointMake(DUO_CX, DUO_CY), 0.0,
                CGPointMake(DUO_CX, DUO_CY), R, 0);
            CGContextRestoreGState(c);
            CGGradientRelease(g);
        }
        CGColorSpaceRelease(cs);
    }
    DuoCol cyan = duoCol(45.0/255.0, 226.0/255.0, 230.0/255.0);
    duoArc(c, DUO_CX, DUO_CY, 244.0, 0.0, 360.0, 2.0, cyan, dark ? 0.28 : 0.18);
    for (int i = 0; i < 48; i++) {
        double a = (double)i * 7.5 * (double)M_PI / 180.0;
        int major = (i % 6 == 0);
        double rr = major ? 3.0 : 1.6;
        double aa = major ? (dark ? 0.35 : 0.22) : (dark ? 0.18 : 0.12);
        duoDot(c, DUO_CX + 244.0 * cos(a), DUO_CY + 244.0 * sin(a), rr, cyan, aa);
    }
}

/* 精密仪表盘装饰：60 刻度外环（主刻度每 5 个）+ r232/r176 细环。 */
/* ================= 1.0.50：充电环形扫光（charge sweep） ================= */
/* 沿电量环可见弧扫过的一段浅青高光：一段短弧 + 更亮的弧头亮斑，尾端拖尾淡出。
 * 纯 CoreGraphics，和 duoArc 共用 1080 设计坐标系与 CTM，不与任何 CALayer 依赖。
 * phase 0..1 映射到【可见弧总长】（RING 模式跨顶部缺口），保证扫光始终走在充了电
 * 的那段弧上，不会跑进底部开口或数字缺口里。 */
static void JBDuoChargeSweep(CGContextRef c, double cx, double cy, double r, double w,
                             int ringMode, double gL, double gR,
                             double aL, double aEnd, double phase, DuoCol col) {
    (void)aL; (void)aEnd;   /* 可见弧的几何已由 duoVisibleSegs 完整描述 */
    if (!c || !(r > 0.0) || !(w > 0.0) || !isfinite(phase)) return;
    DuoSeg segs[2];
    double total = 0.0;
    int nseg = duoVisibleSegs(ringMode, gL, gR, segs, &total);
    if (nseg <= 0 || !(total > 1.0)) return;

    /* 扫光弧长 = 可见弧的 18%，clamp 26..90 度；始终短于整条可见弧 */
    double len = total * 0.18;
    if (len < 26.0) len = 26.0;
    if (len > 90.0) len = 90.0;
    if (len >= total) len = total * 0.5;

    /* 归一化相位（调用方已 clamp，这里再保一次，防外部脏值） */
    double ph = phase;
    while (ph < 0.0) ph += 1.0;
    while (ph >= 1.0) ph -= 1.0;

    double head = ph * total;                /* 弧头在可见弧上的位置 */
    double startLen = head - len;            /* 弧尾位置，可能为负 → 环绕 */
    /* 统一到 [0, total) 的连续坐标：把可能为负的起点折回来 */
    while (startLen < 0.0) startLen += total;
    if (startLen >= total) startLen -= total;

    /* 真实弧头角度（只画一次亮斑，避免弧尾出现假亮斑） */
    double headAngle = duoSegAngle(segs, nseg, total, head);

    /* 把 [startLen, startLen+len] 按缺口切成连续子段。可见弧由 1~2 个 seg 组成，
     * 每段边界处的"长度坐标"就是累计长度，遇到边界就断开。 */
    double cuts[4];
    int ncut = 0;
    cuts[ncut++] = 0.0;
    {
        double acc = 0.0;
        for (int i = 0; i < nseg; i++) {
            acc += (segs[i].a1 - segs[i].a0);
            if (acc > 0.5 && acc < total - 0.5) cuts[ncut++] = acc;   /* 缺口位置 */
        }
    }
    cuts[ncut++] = total;

    /* 扫光区间最多被切 3 段（环绕 + 缺口），逐段绘制 */
    for (int k = 0; k + 1 < ncut; k++) {
        double segA = cuts[k], segB = cuts[k + 1];
        /* 与本扫光区间求交，区间长度为 total，环绕时加一份 total 偏移 */
        for (int rep = 0; rep < 2; rep++) {
            double off = (double)rep * total;
            double s0 = startLen + off, s1 = startLen + len + off;
            double i0 = (s0 > segA) ? s0 : segA;
            double i1 = (s1 < segB) ? s1 : segB;
            if (!(i1 > i0)) continue;
            /* 段内真实位置比（0=尾 1=头），用它决定亮度，保证整条扫光单调变亮 */
            double t0 = (i0 - startLen) / len;
            double t1 = (i1 - startLen) / len;
            if (t0 < 0.0) t0 = 0.0;
            if (t1 > 1.0) t1 = 1.0;
            if (!(t1 > t0)) continue;
            double a0 = duoSegAngle(segs, nseg, total, i0);
            double a1 = duoSegAngle(segs, nseg, total, i1);
            if (!(a1 > a0)) continue;

            /* 沿本子段再细分，模拟"尾淡头亮"的渐变（C 里不依赖渐变 API） */
            int N = 8;
            for (int j = 0; j < N; j++) {
                double u0 = (double)j / (double)N;
                double u1 = (double)(j + 1) / (double)N;
                double b0 = a0 + (a1 - a0) * u0;
                double b1 = a0 + (a1 - a0) * u1;
                double tt = t0 + (t1 - t0) * (u0 + u1) * 0.5;   /* 本小块的真实位置 */
                double alpha = 0.16 + 0.74 * tt;
                if (alpha > 0.90) alpha = 0.90;
                duoArcN(c, cx, cy, r, b0, b1 + 0.25, w * 0.92, col, alpha, 6);
            }
        }
    }

    /* 弧头亮斑：只在真实 head 处画一个，半径约环宽 47% */
    {
        double ah = headAngle * (double)M_PI / 180.0;
        duoDot(c, cx + r * cos(ah), cy + r * sin(ah), w * 0.47, col, 0.92);
    }
}

static void duoDashDecor(CGContextRef c, DuoCol ink, int dark) {
    if (!c) return;
    for (int i = 0; i < 60; i++) {
        double a = (double)i * 6.0 * (double)M_PI / 180.0;
        int major = (i % 5 == 0);
        double r0 = major ? 238.0 : 242.0;
        double r1 = major ? 256.0 : 250.0;
        double w = major ? 4.0 : 2.4;
        double alpha = major ? (dark ? 0.43 : 0.30) : (dark ? 0.22 : 0.16);
        double x0 = DUO_CX + r0 * cos(a), y0 = DUO_CY + r0 * sin(a);
        double x1 = DUO_CX + r1 * cos(a), y1 = DUO_CY + r1 * sin(a);
        CGContextSaveGState(c);
        CGContextSetRGBStrokeColor(c, ink.r, ink.g, ink.b, alpha);
        CGContextSetLineWidth(c, w);
        CGContextSetLineCap(c, kCGLineCapRound);
        CGContextBeginPath(c);
        CGContextMoveToPoint(c, x0, y0);
        CGContextAddLineToPoint(c, x1, y1);
        CGContextStrokePath(c);
        CGContextRestoreGState(c);
    }
    duoArc(c, DUO_CX, DUO_CY, 232.0, 0.0, 360.0, 3.0, ink, dark ? 0.16 : 0.12);
    duoArc(c, DUO_CX, DUO_CY, 176.0, 0.0, 360.0, 3.0, ink, dark ? 0.14 : 0.10);
}

/* 文字辉光：先画两层放大低 alpha 同色，再画清晰文字（能量风格用）。 */
static void duoTextGlow(CGContextRef c, const char *utf8, double cx, double cy,
                        double size, DuoCol col, double glowA) {
    if (!c || !utf8 || !*utf8 || size <= 0.0) return;
    duoTextA(c, utf8, cx, cy, size * 1.10, col, glowA * 0.35);
    duoTextA(c, utf8, cx, cy, size * 1.04, col, glowA * 0.55);
    duoTextA(c, utf8, cx, cy, size, col, 1.0);
}

/* 5 个新风格（style>=2）统一绘制。经典(0)/玻璃(1) 仍走 duoDrawContent 原路径，
 * 保证已验收的经典 31 张渲染零回归。中心组坐标严格复用 #47 充电+WiFi 布局。 */
static void duoDrawModern(CGContextRef c, const JBDuoState *st,
                          const JBDuoPrefs *pf, double s, CGImageRef wifiGlyph) {
    DuoCol ink = duoInkFor(st, pf);
    DuoCol active = duoActiveColor(st, pf, ink);
    DuoCol vpnCol = duoCol(10.0/255.0, 132.0/255.0, 1.0);
    DuoCol centerInk = st->vpn ? vpnCol : ink;

    int pct = duoClampI(st->batteryPct, 0, 100);
    int cell = duoClampI(st->cellBars, 0, 4);
    int cell2 = duoClampI(st->cellBars2, 0, 4);
    int dual = (st->dualSim || cell2 > 0);
    int wifiBars = duoClampI(st->wifiBars, 0, 3);
    int numPos = duoClampI(pf->numPos, 0, 2);
    double fs = duoClampD(pf->fontScale, 0.7, 1.5);
    int centerMode = (numPos == JB_DUO_NUM_CENTER) || pf->expanded;
    int ringMode = (numPos == JB_DUO_NUM_RING);
    int style = duoClampI(pf->style, JB_DUO_STYLE_MINIMAL, JB_DUO_STYLE_DASHBOARD);
    int dark = st->dark;
    int useState = pf->stateColor ? 1 : 0;

    /* 缺口 + 可见弧段（RING 两段 / OFF 整段） */
    double gL = DUO_GAP_L, gR = DUO_GAP_R;
    duoGapAngles(pf->gapSize, &gL, &gR);
    DuoSeg segs[2];
    double total = 0.0;
    int nseg = duoVisibleSegs(ringMode, gL, gR, segs, &total);
    double prog = ((double)pct / 100.0) * total;

    /* 各风格参数（先给安全默认，再按 style 覆盖） */
    double ringW = 26.0, trackA = 0.18, dotR = 17.0, dotR8 = 15.0;
    double wifiBaseW = 27.0, topSize = 56.0;
    int ringKind = 0;   /* 0单色 1双渐变 2多色 3分段 4能量发光 */
    DuoCol g0 = duoCol(52.0/255.0, 211.0/255.0, 153.0/255.0);
    DuoCol g1 = duoCol(45.0/255.0, 226.0/255.0, 230.0/255.0);
    DuoCol ringCol = ink;
    DuoCol boltCol = ink;
    DuoCol candyDot = dark ? duoCol(200.0/255.0, 140.0/255.0, 255.0/255.0)
                           : duoCol(168.0/255.0, 85.0/255.0, 247.0/255.0);
    DuoCol energyDot = duoCol(150.0/255.0, 245.0/255.0, 255.0/255.0);

    if (style == JB_DUO_STYLE_MINIMAL) {
        ringW = 13.0; trackA = 0.22; dotR = 13.0; dotR8 = 12.0;
        wifiBaseW = 22.0; topSize = 50.0; ringKind = 0;
        ringCol = useState ? active
                 : (dark ? duoCol(70.0/255.0, 160.0/255.0, 255.0/255.0)
                         : duoCol(10.0/255.0, 132.0/255.0, 255.0/255.0));
        boltCol = ringCol;
    } else if (style == JB_DUO_STYLE_SEGMENT) {
        ringW = 22.0; trackA = 0.22; dotR = 17.0; dotR8 = 15.0;
        wifiBaseW = 25.0; topSize = 56.0; ringKind = 3;
        if (useState) {
            if (st->charging) { g0 = duoCol(52.0/255.0,199.0/255.0,89.0/255.0); g1 = duoCol(120.0/255.0,255.0/255.0,170.0/255.0); }
            else if (pct <= 20) { g0 = duoCol(255.0/255.0,59.0/255.0,48.0/255.0); g1 = duoCol(255.0/255.0,149.0/255.0,0.0/255.0); }
            else if (st->lowPower) { g0 = duoCol(255.0/255.0,204.0/255.0,0.0/255.0); g1 = duoCol(52.0/255.0,211.0/255.0,153.0/255.0); }
        }
        boltCol = useState ? active : g0;
    } else if (style == JB_DUO_STYLE_CANDY) {
        ringW = 28.0; trackA = 0.18; dotR = 18.0; dotR8 = 16.0;
        wifiBaseW = 27.0; topSize = 56.0;
        if (useState) {
            ringKind = 1;
            g0 = active;
            g1 = duoBlendCol(active, duoCol(1.0,1.0,1.0), 0.35);
        } else {
            ringKind = 2;
        }
        boltCol = useState ? active : duoCol(255.0/255.0, 94.0/255.0, 156.0/255.0);
    } else if (style == JB_DUO_STYLE_ENERGY) {
        ringW = 26.0; trackA = dark ? 0.15 : 0.12; dotR = 18.0; dotR8 = 16.0;
        wifiBaseW = 27.0; topSize = 58.0; ringKind = 4;
        if (useState) {
            g0 = active;
            g1 = duoBlendCol(active, duoCol(1.0,1.0,1.0), 0.35);
        } else {
            g0 = duoCol(45.0/255.0, 226.0/255.0, 230.0/255.0);
            g1 = duoCol(52.0/255.0, 211.0/255.0, 153.0/255.0);
        }
        boltCol = useState ? active : g0;
    } else { /* DASHBOARD */
        ringW = 30.0; trackA = 0.16; dotR = 17.0; dotR8 = 15.0;
        wifiBaseW = 27.0; topSize = 58.0; ringKind = 0;
        ringCol = useState ? active : ink;
        boltCol = ringCol;
    }

    /* 1) 风格背景层 */
    if (style == JB_DUO_STYLE_ENERGY) {
        duoEnergyBackdrop(c, dark);
    } else if (style == JB_DUO_STYLE_SEGMENT) {
        duoDot(c, DUO_CX, DUO_CY, 248.0, duoCol(1.0,1.0,1.0), dark ? 26.0/255.0 : 42.0/255.0);
    } else if (style == JB_DUO_STYLE_DASHBOARD) {
        duoDashDecor(c, ink, dark);
    }

    /* 2) 轨道 + 填充区间（分段风格自己画槽，跳过连续环） */
    if (ringKind != 3) {
        if (ringMode) {
            duoArc(c, DUO_CX, DUO_CY, DUO_RING_R, DUO_A_L, gL, ringW, ink, trackA);
            duoArc(c, DUO_CX, DUO_CY, DUO_RING_R, gR, DUO_A_END, ringW, ink, trackA);
        } else {
            duoArc(c, DUO_CX, DUO_CY, DUO_RING_R, DUO_A_L, DUO_A_END, ringW, ink, trackA);
        }

        DuoSeg fills[2];
        int nf = 0;
        if (ringMode) {
            double l1 = gL - DUO_A_L;
            double l2 = DUO_A_END - gR;
            double pp = ((double)pct / 100.0) * (l1 + l2);
            if (pp > 0.0) {
                fills[nf].a0 = DUO_A_L;
                fills[nf].a1 = DUO_A_L + fmin(pp, l1);
                nf++;
                if (pp > l1) {
                    double rp = fmin(pp - l1, l2);
                    fills[nf].a0 = gR;
                    fills[nf].a1 = gR + rp;
                    nf++;
                }
            }
        } else {
            double end = DUO_A_L + (DUO_A_END - DUO_A_L) * ((double)pct / 100.0);
            if (end > DUO_A_L) {
                fills[nf].a0 = DUO_A_L;
                fills[nf].a1 = end;
                nf++;
            }
        }

        for (int fi = 0; fi < nf; fi++) {
            double a0 = fills[fi].a0, a1 = fills[fi].a1;
            if (a1 <= a0) continue;
            if (ringKind == 0) {
                duoArc(c, DUO_CX, DUO_CY, DUO_RING_R, a0, a1, ringW, ringCol, 1.0);
            } else if (ringKind == 1) {
                DuoCol glow = duoBlendCol(g0, g1, 0.5);
                duoArc(c, DUO_CX, DUO_CY, DUO_RING_R, a0, a1, ringW + 12.0, glow, 0.10);
                duoArc(c, DUO_CX, DUO_CY, DUO_RING_R, a0, a1, ringW + 5.0, glow, 0.16);
                duoGradientArc(c, DUO_CX, DUO_CY, DUO_RING_R, a0, a1, ringW, g0, g1, 64, 1.0);
            } else if (ringKind == 2) {
                DuoStop candyStops[3] = {
                    { 0.0, duoCol(255.0/255.0, 94.0/255.0, 156.0/255.0) },
                    { 0.5, duoCol(168.0/255.0, 85.0/255.0, 247.0/255.0) },
                    { 1.0, duoCol(56.0/255.0, 189.0/255.0, 248.0/255.0) }
                };
                DuoCol mid = duoStopsCol(candyStops, 3, 0.5);
                duoArc(c, DUO_CX, DUO_CY, DUO_RING_R, a0, a1, ringW + 8.0, mid, 0.10);
                duoMultiArc(c, DUO_CX, DUO_CY, DUO_RING_R, a0, a1, ringW, candyStops, 3, 1.0);
            } else if (ringKind == 4) {
                duoArc(c, DUO_CX, DUO_CY, DUO_RING_R, a0, a1, ringW + 22.0, g0, 0.12);
                duoArc(c, DUO_CX, DUO_CY, DUO_RING_R, a0, a1, ringW + 8.0, g0, 0.20);
                duoGradientArc(c, DUO_CX, DUO_CY, DUO_RING_R, a0, a1, ringW, g0, g1, 80, 1.0);
            }
            /* 精密仪表盘内高光（沿填充弧内侧 r=R-9 的白色细弧） */
            if (style == JB_DUO_STYLE_DASHBOARD) {
                duoArc(c, DUO_CX, DUO_CY, DUO_RING_R - 9.0, a0, a1, 7.0,
                       duoCol(1.0, 1.0, 1.0), dark ? 0.12 : 0.18);
            }
        }
    } else {
        /* 分段电量格：14 个槽沿可见弧均匀分布，未点亮淡灰块、点亮渐变彩块 */
        const int N = 14;
        double slot = total / (double)N;
        double half = slot * 0.31;   /* 块占槽角约 0.62 */
        for (int i = 0; i < N; i++) {
            double centerLen = ((double)i + 0.5) * slot;
            double a0 = duoSegAngle(segs, nseg, total, centerLen - half);
            double a1 = duoSegAngle(segs, nseg, total, centerLen + half);
            int lit = (centerLen <= prog + 0.001);
            if (lit) {
                double t = (N > 1) ? (double)i / (double)(N - 1) : 0.0;
                DuoCol col = duoBlendCol(g0, g1, t);
                duoArc(c, DUO_CX, DUO_CY, DUO_RING_R, a0, a1, 22.0, col, 1.0);
            } else {
                duoArc(c, DUO_CX, DUO_CY, DUO_RING_R, a0, a1, 22.0, ink,
                       dark ? 60.0/255.0 : 55.0/255.0);
            }
        }
    }

    /* 3) 底部信号点（形态 / 强度变色 / 能量发光 / 仪表描边） */
    double sR = dual ? dotR8 : dotR;
    for (int i = 0; i < (dual ? 8 : 4); i++) {
        double ang;
        int lit, cardBars;
        if (dual) {
            ang = DUO_DOT_ANG8[i] * (double)M_PI / 180.0;
            if (i < 4) { lit = (i < cell); cardBars = cell; }
            else { lit = ((7 - i) < cell2); cardBars = cell2; }
        } else {
            ang = DUO_DOT_ANG[i] * (double)M_PI / 180.0;
            lit = (i < cell); cardBars = cell;
        }
        double x = DUO_CX + DUO_RING_R * cos(ang);
        double y = DUO_CY + DUO_RING_R * sin(ang);
        int shape = duoClampI(pf->dotShape, 0, 3);

        if (style == JB_DUO_STYLE_ENERGY) {
            DuoCol col = pf->dotColor ? duoSignalTint(cardBars) : energyDot;
            if (lit) {
                duoSignalShape(c, x, y, shape, sR + 5.0, col, 0.30);
                duoSignalShape(c, x, y, shape, sR, col, 1.0);
            } else {
                duoSignalShape(c, x, y, shape, sR, ink, trackA);
            }
        } else if (style == JB_DUO_STYLE_DASHBOARD && shape == 0) {
            DuoCol col = pf->dotColor ? duoSignalTint(cardBars) : ink;
            if (lit) {
                duoArc(c, x, y, sR + 3.0, 0.0, 360.0, 2.5, col, 0.70);
                duoDot(c, x, y, sR, col, 1.0);
            } else {
                duoArc(c, x, y, sR + 3.0, 0.0, 360.0, 2.5, ink, 0.40);
                duoDot(c, x, y, sR, ink, trackA);
            }
        } else {
            DuoCol col;
            if (pf->dotColor) col = duoSignalTint(cardBars);
            else if (style == JB_DUO_STYLE_CANDY) col = candyDot;
            else col = ink;
            duoSignalShape(c, x, y, shape, sR, col, lit ? 1.0 : trackA);
        }
    }

    /* 3.5) 1.0.50 充电环形扫光（新风格 style>=2，与经典路径同一实现） */
    if (st->charging && pf->chargeSweep && ringKind != 3) {
        DuoCol sc_col = duoBlendCol(ringKind == 2 ? duoCol(168.0/255.0, 85.0/255.0, 247.0/255.0)
                                                 : (ringKind == 0 ? ringCol : g0),
                                    duoCol(200.0/255.0, 255.0/255.0, 235.0/255.0), 0.62);
        JBDuoChargeSweep(c, DUO_CX, DUO_CY, DUO_RING_R, ringW,
                         (numPos == JB_DUO_NUM_RING), gL, gR,
                         DUO_A_L, DUO_A_END, pf->sweepPhase, sc_col);
    }

    /* 4) 中心组（坐标复用 #47；应用闪电徽章 / WiFi 细线变色 / 数字变色百分号） */
    double cxOff = pf->centerX / s;
    double cyOff = pf->centerY / s;
    CGContextSaveGState(c);
    CGContextTranslateCTM(c, cxOff, cyOff);

    int showBolt = pf->bolt && st->charging;
    int showAirplane = pf->airplane && st->airplane;
    int showNet = pf->netType && !st->wifiOn && !st->airplane && st->netType[0] != '\0';
    int showBoltNet = showBolt && showNet;
    DuoCol wifiCol = pf->wifiColor ? duoWifiTint(wifiBars) : centerInk;
    double wifiW = pf->wifiThin ? 20.0 : wifiBaseW;

    if (showAirplane) {
        duoAirplane(c, ink, 1.0);
    } else if (showBoltNet) {
        if (pf->boltBadge) duoBoltBadge(c, DUO_CX, 205.0, 56.0, boltCol, 1.0);
        if (style == JB_DUO_STYLE_ENERGY)
            duoBolt(c, DUO_CX, 205.0, 72.0, 100.0, boltCol, 0.30);
        duoBolt(c, DUO_CX, 205.0, 60.0, 84.0, boltCol, 1.0);
        if (style == JB_DUO_STYLE_ENERGY)
            duoTextGlow(c, st->netType, DUO_CX, 345.0, 96.0 * fs, centerInk, 0.9);
        else
            duoText(c, st->netType, DUO_CX, 345.0, 96.0 * fs, centerInk);
    } else if (showBolt) {
        if (st->wifiOn) {
            if (centerMode) {
                duoModernWifi(c, wifiGlyph, wifiBars, wifiCol, 0.60, 0.0, -96.0, wifiW);
                if (pf->boltBadge) duoBoltBadge(c, DUO_CX, 344.0, 80.0, boltCol, 1.0);
                if (style == JB_DUO_STYLE_ENERGY)
                    duoBolt(c, DUO_CX, 344.0, 116.0, 158.0, boltCol, 0.30);
                duoBolt(c, DUO_CX, 344.0, 96.0, 132.0, boltCol, 1.0);
            } else {
                if (pf->boltBadge) duoBoltBadge(c, DUO_CX, 205.0, 56.0, boltCol, 1.0);
                if (style == JB_DUO_STYLE_ENERGY)
                    duoBolt(c, DUO_CX, 205.0, 72.0, 100.0, boltCol, 0.30);
                duoBolt(c, DUO_CX, 205.0, 60.0, 84.0, boltCol, 1.0);
                duoModernWifi(c, wifiGlyph, wifiBars, wifiCol, 0.62, 0.0, 18.0, wifiW);
            }
        } else {
            if (pf->boltBadge) duoBoltBadge(c, DUO_CX, DUO_CONTENT_CY, 68.0, boltCol, 1.0);
            if (style == JB_DUO_STYLE_ENERGY)
                duoBolt(c, DUO_CX, DUO_CONTENT_CY, 86.0, 120.0, boltCol, 0.30);
            duoBolt(c, DUO_CX, DUO_CONTENT_CY, 72.0, 100.0, boltCol, 1.0);
        }
    } else if (showNet) {
        if (style == JB_DUO_STYLE_ENERGY)
            duoTextGlow(c, st->netType, DUO_CX, DUO_CONTENT_CY, 104.0 * fs, centerInk, 0.9);
        else
            duoText(c, st->netType, DUO_CX, DUO_CONTENT_CY, 104.0 * fs, centerInk);
    } else {
        if (st->wifiOn)
            duoModernWifi(c, wifiGlyph, wifiBars, wifiCol,
                          centerMode ? 0.60 : 1.0, 0.0,
                          centerMode ? -96.0 : 0.0, wifiW);
        if (centerMode) {
            char buf[16];
            duoNumBuf(buf, sizeof(buf), pct, pf->numPct);
            DuoCol nc = pf->numColor ? duoNumTint(pct, ink) : ink;
            if (style == JB_DUO_STYLE_ENERGY)
                duoTextGlow(c, buf, DUO_CX, 352.0, 118.0 * fs, nc, 0.9);
            else
                duoText(c, buf, DUO_CX, 352.0, 118.0 * fs, nc);
        }
    }
    CGContextRestoreGState(c);

    /* 4.5) 1.0.52 充电环形扫光：只在充电时画，叠在电量弧上。
     * 注意本函数（经典/玻璃路径）里没有 ringMode / ringCol 这两个变量——
     * 它们只在 duoDrawModern 里定义。1.0.50 的补丁照抄了现代路径的写法，
     * 导致 classic 分支引用未声明标识符，整包编译不过。这里改为内联判断，
     * 颜色取 active（经典路径的电量弧颜色）。 */
    if (st->charging && pf->chargeSweep) {
        DuoCol sc_col = duoBlendCol(active, duoCol(200.0/255.0, 255.0/255.0, 235.0/255.0), 0.62);
        JBDuoChargeSweep(c, DUO_CX, DUO_CY, DUO_RING_R, ringW,
                         (numPos == JB_DUO_NUM_RING) ? 1 : 0, gL, gR,
                         DUO_A_L, DUO_A_END, pf->sweepPhase, sc_col);
    }

    /* 5) 环顶缺口数字（RING 模式） */
    if (numPos == JB_DUO_NUM_RING) {
        char buf[16];
        duoNumBuf(buf, sizeof(buf), pct, pf->numPct);
        DuoCol nc = pf->numColor ? duoNumTint(pct, ink) : ink;
        if (style == JB_DUO_STYLE_ENERGY)
            duoTextGlow(c, buf, DUO_CX, 76.0, topSize * fs, nc, 0.9);
        else
            duoText(c, buf, DUO_CX, 76.0, topSize * fs, nc);
    }
}

/* ==== MODERN_DRAW_MARKER ==== */

/* ---------------- 主绘制（CTM 已进入 1080 坐标、y 向下） ---------------- */
static void duoDrawContent(CGContextRef c, const JBDuoState *st,
                           const JBDuoPrefs *pf, double s, CGImageRef wifiGlyph) {
    /* 1.0.47 同号追加：style>=2 的 5 个新风格走独立绘制函数，经典(0)/玻璃(1)
     * 保持下方原路径逐像素不变（经典 31 张渲染零回归）。 */
    if (pf->style >= JB_DUO_STYLE_MINIMAL) {
        duoDrawModern(c, st, pf, s, wifiGlyph);
        return;
    }
    /* 1.0.43#37 自适应黑白：adaptive=1 时按采集侧写入的 st->dark 取白/黑；
     * 关闭时固定近黑（保持原装极简外观，与旧版一致）。 */
    DuoCol ink = duoInkFor(st, pf);
    DuoCol active = duoActiveColor(st, pf, ink);
    /* VPN 连接中：环心 WiFi 图标与 5G/4G 制式统一染系统蓝（#0A84FF，深浅底均清晰），
     * 与 iOS/其他状态栏插件的 VPN 变色一致；仅作用于 WiFi/制式，不影响电量环与信号点。 */
    DuoCol vpnCol = duoCol(10.0/255.0, 132.0/255.0, 1.0);
    DuoCol centerInk = st->vpn ? vpnCol : ink;

    int pct = duoClampI(st->batteryPct, 0, 100);
    int cell = duoClampI(st->cellBars, 0, 4);
    int cell2 = duoClampI(st->cellBars2, 0, 4);
    /* 1.0.43#35：dualSim 由 STStatusBarData.secondaryCellularEntry 权威给出，
     * 双卡机即使副卡 0 格也画 8 点（右 4 点全暗）；cell2>0 兼容旧 host 采集。 */
    int dual = (st->dualSim || cell2 > 0);
    int wifiBars = duoClampI(st->wifiBars, 0, 3);
    int numPos = duoClampI(pf->numPos, 0, 2);
    double fs = duoClampD(pf->fontScale, 0.7, 1.5);
    int centerMode = (numPos == JB_DUO_NUM_CENTER) || pf->expanded;
    int glass = (pf->style == JB_DUO_STYLE_GLASS);

    /* 1.0.47 同号追加：细节增强在经典/玻璃路径同样生效；默认值（gapSize=1、
     * 其余开关 0）下与原绘制逐像素一致。 */
    double gL = DUO_GAP_L, gR = DUO_GAP_R;
    duoGapAngles(pf->gapSize, &gL, &gR);
    double wifiW = pf->wifiThin ? 20.0 : DUO_W_W;
    DuoCol wifiCol = pf->wifiColor ? duoWifiTint(wifiBars) : centerInk;

    /* 液态玻璃风格：先画玻璃圆盘底衬（柔影/圆盘/描边/顶部高光），作为环与
     * 中心内容的最底层；经典风格不画。 */
    if (glass) duoGlassBackdrop(c, st->dark);

    /* 玻璃风格专用参数：纤细环宽 26（经典 31.5）、轨道半透明 0.16（经典 0.28）；
     * 轨道颜色与图标同源 ink（自适应黑白 / 固定色），仅 alpha 不同。 */
    double ringW  = glass ? 26.0 : DUO_RING_W;
    double trackA = glass ? 0.16 : DUO_TRACK_A;

    /* 玻璃风格闪电与电量弧同色系：默认青绿（浅底 TEAL / 深底 CYAN，对齐概念
     * 预览 active_c）；开启状态配色后改用状态渐变起点（充电绿/低电红/省电黄），
     * 与环起点一致。经典风格 boltCol 恒等于 active，绘制行为不变。 */
    DuoCol boltCol = active;
    if (glass) {
        DuoCol g0, g1;
        duoGlassGradient(st, pf, &g0, &g1);
        if (pf->stateColor) {
            boltCol = g0;
        } else {
            boltCol = st->dark
                ? duoCol(45.0/255.0, 226.0/255.0, 230.0/255.0)   /* 深底 CYAN */
                : duoCol(52.0/255.0, 211.0/255.0, 153.0/255.0);  /* 浅底 TEAL */
        }
    }

    /* 1) C 形电量环：底轨（前景色半透明）+ 按电量填充的激活弧。
     *    RING 模式顶部留数字缺口 [232,308]，轨道与激活弧都在缺口处断开。
     *    1.0.43 修正"环电量不准"：缺口是给数字让位的空段，不占电量进度，
     *    激活填充按两段【可见轨道】总弧长 (GAP_L-A_L)+(A_END-GAP_R) 映射，
     *    先填左段、填满后跨缺口填右段，保证环填充比例与环顶数字严格一致。
     *    玻璃风格：轨道更细更透，填充改为青绿（或状态色）分段渐变 + 两层宽
     *    低 alpha 发光模拟（C 无高斯模糊）。 */
    if (numPos == JB_DUO_NUM_RING) {
        double l1 = gL - DUO_A_L;                 /* 左段轨道长 */
        double l2 = DUO_A_END - gR;               /* 右段轨道长 */
        double lTot = l1 + l2;
        double prog = ((double)pct / 100.0) * lTot;
        duoArc(c, DUO_CX, DUO_CY, DUO_RING_R, DUO_A_L, gL,
               ringW, ink, trackA);
        duoArc(c, DUO_CX, DUO_CY, DUO_RING_R, gR, DUO_A_END,
               ringW, ink, trackA);
        if (prog > 0.0) {
            double leftEnd = DUO_A_L + fmin(prog, l1);
            if (glass) {
                DuoCol g0, g1; duoGlassGradient(st, pf, &g0, &g1);
                DuoCol glow = duoBlendCol(g0, g1, 0.5);
                duoArc(c, DUO_CX, DUO_CY, DUO_RING_R, DUO_A_L, leftEnd,
                       ringW + 12.0, glow, 0.10);
                duoArc(c, DUO_CX, DUO_CY, DUO_RING_R, DUO_A_L, leftEnd,
                       ringW + 5.0, glow, 0.16);
                duoGradientArc(c, DUO_CX, DUO_CY, DUO_RING_R,
                               DUO_A_L, leftEnd, ringW, g0, g1, 64, 1.0);
            } else {
                duoArc(c, DUO_CX, DUO_CY, DUO_RING_R, DUO_A_L, leftEnd,
                       ringW, active, 1.0);
            }
            if (prog > l1) {
                double rightProg = fmin(prog - l1, l2);
                double rightEnd = gR + rightProg;
                if (glass) {
                    DuoCol g0, g1; duoGlassGradient(st, pf, &g0, &g1);
                    DuoCol glow = duoBlendCol(g0, g1, 0.5);
                    duoArc(c, DUO_CX, DUO_CY, DUO_RING_R, gR, rightEnd,
                           ringW + 12.0, glow, 0.10);
                    duoArc(c, DUO_CX, DUO_CY, DUO_RING_R, gR, rightEnd,
                           ringW + 5.0, glow, 0.16);
                    duoGradientArc(c, DUO_CX, DUO_CY, DUO_RING_R,
                                   gR, rightEnd, ringW, g0, g1, 64, 1.0);
                } else {
                    duoArc(c, DUO_CX, DUO_CY, DUO_RING_R, gR,
                           rightEnd, ringW, active, 1.0);
                }
            }
        }
    } else {
        /* OFF / CENTER：顶部无数字缺口，完整 C 形环，按 C 弧总长映射 */
        double end = DUO_A_L + (DUO_A_END - DUO_A_L) * ((double)pct / 100.0);
        duoArc(c, DUO_CX, DUO_CY, DUO_RING_R, DUO_A_L, DUO_A_END,
               ringW, ink, trackA);
        if (end > DUO_A_L) {
            if (glass) {
                DuoCol g0, g1; duoGlassGradient(st, pf, &g0, &g1);
                DuoCol glow = duoBlendCol(g0, g1, 0.5);
                duoArc(c, DUO_CX, DUO_CY, DUO_RING_R, DUO_A_L, end,
                       ringW + 12.0, glow, 0.10);
                duoArc(c, DUO_CX, DUO_CY, DUO_RING_R, DUO_A_L, end,
                       ringW + 5.0, glow, 0.16);
                duoGradientArc(c, DUO_CX, DUO_CY, DUO_RING_R,
                               DUO_A_L, end, ringW, g0, g1, 96, 1.0);
            } else {
                duoArc(c, DUO_CX, DUO_CY, DUO_RING_R, DUO_A_L, end,
                       ringW, active, 1.0);
            }
        }
    }

    /* 2) 底部信号圆点：
     *    单卡（cellBars2=0）：原装 4 点 [121,100,80,60]，从左到右点亮；
     *    双卡（cellBars2>0）：竞品同款 8 点宽弧，左半 4 点主卡、右半 4 点副卡，
     *    主卡从最左向中间、副卡从最右向中间对称点亮。 */
    /* 玻璃风格信号点更小（单卡 18 / 双卡 16，适配 8 点密弧），未点亮用玻璃轨道
     * 透明度；经典风格沿用原半径与 0.28 透明度。 */
    double dotR8 = glass ? 16.0 : DUO_DOT_R8;
    double dotR  = glass ? 18.0 : DUO_DOT_R;
    int dotShape = duoClampI(pf->dotShape, 0, 3);
    if (dual) {
        for (int i = 0; i < 8; i++) {
            double a = DUO_DOT_ANG8[i] * (double)M_PI / 180.0;
            double x = DUO_CX + DUO_RING_R * cos(a);
            double y = DUO_CY + DUO_RING_R * sin(a);
            int lit, cardBars;
            if (i < 4) { lit = (i < cell); cardBars = cell; }
            else { lit = ((7 - i) < cell2); cardBars = cell2; }
            DuoCol dc = pf->dotColor ? duoSignalTint(cardBars) : ink;
            duoSignalShape(c, x, y, dotShape, dotR8, dc, lit ? 1.0 : trackA);
        }
    } else {
        for (int i = 0; i < 4; i++) {
            double a = DUO_DOT_ANG[i] * (double)M_PI / 180.0;
            double x = DUO_CX + DUO_RING_R * cos(a);
            double y = DUO_CY + DUO_RING_R * sin(a);
            int lit = (i < cell);
            DuoCol dc = pf->dotColor ? duoSignalTint(cell) : ink;
            duoSignalShape(c, x, y, dotShape, dotR, dc, lit ? 1.0 : trackA);
        }
    }

    /* 3) 中心组（WiFi / 闪电 / 数字 / 制式），随 centerX/Y 整体偏移。
     *    centerX/Y 是 pt，除以当前缩放 s 换算成 1080 设计单位。 */
    double cxOff = pf->centerX / s;
    double cyOff = pf->centerY / s;
    CGContextSaveGState(c);
    CGContextTranslateCTM(c, cxOff, cyOff);

    int showBolt = pf->bolt && st->charging;
    int showAirplane = pf->airplane && st->airplane;
    int showNet = pf->netType && !st->wifiOn && !st->airplane && st->netType[0] != '\0';
    /* 1.0.46 修复"充电时 5G 消失"：充电且无 WiFi、但有蜂窝制式（5G/4G）时，
     * 闪电与制式必须同显。旧逻辑 showBolt 分支只画闪电，把 5G 整个吞掉。 */
    int showBoltNet = showBolt && showNet;

    if (showAirplane) {
        /* 飞行模式：环心飞机剪影（不画 WiFi/制式/中心数字，避免拥挤） */
        duoAirplane(c, ink, 1.0);
    } else if (showBoltNet) {
        /* 充电 + 无 WiFi + 5G/4G：小闪电在上、制式在下，上下组合不重叠。 */
        if (pf->boltBadge) duoBoltBadge(c, DUO_CX, 205.0, 56.0, boltCol, 1.0);
        duoBolt(c, DUO_CX, 205.0, 60.0, 84.0, boltCol, 1.0);
        duoText(c, st->netType, DUO_CX, 345.0, 96.0 * fs, centerInk);
    } else if (showBolt) {
        /* 充电 + WiFi：CENTER 大数字模式 WiFi 缩小上移、大闪电置下；RING/OFF 小闪电
         * 在上 y205、WiFi 缩小下移 dy18，两者垂直分离不重合（#47 布局）。 */
        if (st->wifiOn) {
            if (centerMode) {
                duoModernWifi(c, wifiGlyph, wifiBars, wifiCol, 0.60, 0.0, -96.0, wifiW);
                if (pf->boltBadge) duoBoltBadge(c, DUO_CX, 344.0, 80.0, boltCol, 1.0);
                duoBolt(c, DUO_CX, 344.0, 96.0, 132.0, boltCol, 1.0);
            } else {
                if (pf->boltBadge) duoBoltBadge(c, DUO_CX, 205.0, 56.0, boltCol, 1.0);
                duoBolt(c, DUO_CX, 205.0, 60.0, 84.0, boltCol, 1.0);
                duoModernWifi(c, wifiGlyph, wifiBars, wifiCol, 0.62, 0.0, 18.0, wifiW);
            }
        } else {
            if (pf->boltBadge) duoBoltBadge(c, DUO_CX, DUO_CONTENT_CY, 68.0, boltCol, 1.0);
            duoBolt(c, DUO_CX, DUO_CONTENT_CY, 72.0, 100.0, boltCol, 1.0);
        }
    } else if (showNet) {
        /* 无 WiFi 且开启制式：环心显示 5G/4G/LTE，对齐统一中心线。 */
        duoText(c, st->netType, DUO_CX, DUO_CONTENT_CY, 104.0 * fs, centerInk);
    } else {
        /* 常规：WiFi（center 模式缩小上移）+ 环内大数字 */
        if (st->wifiOn)
            duoModernWifi(c, wifiGlyph, wifiBars, wifiCol,
                          centerMode ? 0.60 : 1.0, 0.0,
                          centerMode ? -96.0 : 0.0, wifiW);
        if (centerMode) {
            char buf[16];
            duoNumBuf(buf, sizeof(buf), pct, pf->numPct);
            DuoCol nc = pf->numColor ? duoNumTint(pct, ink) : ink;
            duoText(c, buf, DUO_CX, 352.0, 118.0 * fs, nc);
        }
    }
    CGContextRestoreGState(c);

    /* 4) 环顶缺口数字（仅 RING 模式；不随中心偏移，属于环的一部分） */
    if (numPos == JB_DUO_NUM_RING) {
        char buf[16];
        duoNumBuf(buf, sizeof(buf), pct, pf->numPct);
        DuoCol nc = pf->numColor ? duoNumTint(pct, ink) : ink;
        duoText(c, buf, DUO_CX, 76.0, 58.0 * fs, nc);
    }
}

/* ---------------- 对外入口 ---------------- */

void JBDuoDrawWithWifi(CGContextRef ctx, CGRect rect,
                       const JBDuoState *st, const JBDuoPrefs *pf,
                       CGImageRef wifiGlyph) {
    if (!ctx || rect.size.width <= 0.0 || rect.size.height <= 0.0) return;

    JBDuoState localState;
    if (!st) { localState = g_duoState; st = &localState; }

    JBDuoPrefs localPrefs;
    if (!pf) { localPrefs = JBDuoDefaultPrefs(); pf = &localPrefs; }

    /* 钳制偏好，防脏数据 / 异常值触发 CG 断言 */
    JBDuoPrefs p = *pf;
    p.scale     = duoClampD(p.scale, 0.5, 1.5);
    p.offX      = duoClampD(p.offX, -60.0, 60.0);
    p.offY      = duoClampD(p.offY, -60.0, 60.0);
    p.centerX   = duoClampD(p.centerX, -30.0, 30.0);
    p.centerY   = duoClampD(p.centerY, -30.0, 30.0);
    p.fontScale = duoClampD(p.fontScale, 0.7, 2.0);
    p.numPos    = duoClampI(p.numPos, 0, 2);
    p.bolt       = p.bolt ? 1 : 0;
    p.stateColor = p.stateColor ? 1 : 0;
    p.netType    = p.netType ? 1 : 0;
    p.expanded   = p.expanded ? 1 : 0;
    p.adaptive   = p.adaptive ? 1 : 0;
    p.colorMode  = duoClampI(p.colorMode, 0, 2);
    p.airplane   = p.airplane ? 1 : 0;
    p.style      = duoClampI(p.style, 0, 6);
    /* 1.0.47 同号追加：细节增强字段钳制（防脏数据触发 CG 断言） */
    p.dotShape   = duoClampI(p.dotShape, 0, 3);
    p.dotColor   = p.dotColor ? 1 : 0;
    p.boltBadge  = p.boltBadge ? 1 : 0;
    p.wifiThin   = p.wifiThin ? 1 : 0;
    p.wifiColor  = p.wifiColor ? 1 : 0;
    p.numColor   = p.numColor ? 1 : 0;
    p.numPct     = p.numPct ? 1 : 0;
    p.gapSize    = duoClampI(p.gapSize, 0, 2);
    p.chargeSweep = p.chargeSweep ? 1 : 0;
    if (!isfinite(p.sweepPhase)) p.sweepPhase = 0.0;
    while (p.sweepPhase < 0.0) p.sweepPhase += 1.0;
    while (p.sweepPhase >= 1.0) p.sweepPhase -= 1.0;

    /* 540 方形窗等比 fit 到 rect 并居中 */
    double s = fmin(rect.size.width / DUO_BOX, rect.size.height / DUO_BOX) * p.scale;
    if (!isfinite(s) || s <= 0.0) s = 1.0;
    double dw = DUO_BOX * s;
    double dh = DUO_BOX * s;
    double tx = rect.origin.x + (rect.size.width - dw) * 0.5;
    double ty = rect.origin.y + (rect.size.height - dh) * 0.5;

    /* 注意：整体偏移 offX/offY 由 SpringBoard 视图层（JBDuoBarView）作用于
     * imageView.frame，让整个图标在状态栏移动；绘制层内部不再叠加，避免双重
     * 偏移以及内容偏移后超出 imageView 被裁切。centerX/centerY 仍在内容层做
     * 中心元素（WiFi/数字/闪电/制式）的微调。 */

    CGContextSaveGState(ctx);
    CGContextTranslateCTM(ctx, tx, ty);
    CGContextScaleCTM(ctx, s, s);
    /* 翻转 y：之后坐标按 y 向下设计稿书写（与 JBWifiDraw/JBCellularDraw 一致） */
    CGContextTranslateCTM(ctx, 0.0, DUO_BOX);
    CGContextScaleCTM(ctx, 1.0, -1.0);
    /* 进入 1080 权威坐标系：可视窗左边界 270 */
    CGContextTranslateCTM(ctx, -DUO_WIN_X0, 0.0);

    duoDrawContent(ctx, st, &p, s, wifiGlyph);

    CGContextRestoreGState(ctx);
}

/* 旧入口（无第三方 WiFi 快照）：设置页预览 / 命令行自检器继续使用内置矢量 WiFi。 */
void JBDuoDraw(CGContextRef ctx, CGRect rect,
               const JBDuoState *st, const JBDuoPrefs *pf) {
    JBDuoDrawWithWifi(ctx, rect, st, pf, NULL);
}

CGImageRef JBDuoCreateImageWithWifi(double wPt, double hPt, double scale,
                                    const JBDuoState *st, const JBDuoPrefs *pf,
                                    CGImageRef wifiGlyph) {
    if (wPt <= 0.0 || hPt <= 0.0) return NULL;
    if (scale <= 0.0) scale = 2.0;
    size_t wPx = (size_t)ceil(wPt * scale);
    size_t hPx = (size_t)ceil(hPt * scale);
    if (wPx < 2 || hPx < 2) return NULL;

    CGColorSpaceRef cs = CGColorSpaceCreateDeviceRGB();
    CGContextRef ctx = CGBitmapContextCreate(NULL, wPx, hPx, 8, 0, cs,
                                             kCGImageAlphaPremultipliedLast);
    CGColorSpaceRelease(cs);
    if (!ctx) return NULL;

    CGContextScaleCTM(ctx, scale, scale); /* 之后用 pt 坐标 */
    JBDuoDrawWithWifi(ctx, CGRectMake(0.0, 0.0, wPt, hPt), st, pf, wifiGlyph);

    CGImageRef img = CGBitmapContextCreateImage(ctx);
    CGContextRelease(ctx);
    return img;
}

CGImageRef JBDuoCreateImage(double wPt, double hPt, double scale,
                           const JBDuoState *st, const JBDuoPrefs *pf) {
    return JBDuoCreateImageWithWifi(wPt, hPt, scale, st, pf, NULL);
}
