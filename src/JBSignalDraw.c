/*
 * JBSignalDraw.c —— 季伯信号 · 五款蜂窝信号主题的纯 CoreGraphics 矢量绘制
 *
 * 设计权威来源：tools/render_signal_preview.py（Pillow 定稿）。
 * 本文件只依赖 CoreGraphics（纯 C），同时被 SpringBoard 主 dylib 与 Preferences
 * 设置 dylib 编译，保证「设置页卡片预览」和「状态栏真机渲染」是同一套几何/配色，
 * 所见即所得。后期加款：在 JBSignalStyleName/Desc 表、JBSignalDraw 的 switch 里各加一项。
 *
 * 坐标系：统一在 120 x 96 的设计盒里绘制，绘制前由 JBSignalDraw 做等比 fit 并翻转
 * y 轴，使本文件内所有坐标都与 Pillow 脚本一致（原点左上、y 向下、底部基线 84）。
 * 状态栏实际视图很小，调用方把 host.bounds 或卡片尺寸传进来即可，矢量自动缩放。
 */

#include "JBSignalDraw.h"
#include <math.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

/* ---------------- 设计盒几何（与 render_signal_preview.py 一致） ---------------- */
#define SIG_W      120.0
#define SIG_H      96.0
#define SIG_BASE   84.0   /* 四根条共同的底部基线（逻辑坐标，y 向下） */
#define SIG_BW     20.0   /* 通用条宽 */
#define SIG_GAP    9.0    /* 条间距 */
#define SIG_X0     6.5    /* 第一根条左缘 */
static const double SIG_HS[4] = {26.0, 42.0, 58.0, 74.0}; /* 四根条高度，递增 */

static double sigCenterX(int i) {
    return SIG_X0 + (double)i * (SIG_BW + SIG_GAP) + SIG_BW * 0.5;
}
static double sigTopY(int i) {
    return SIG_BASE - SIG_HS[i];
}

/* ---------------- 基础绘制辅助 ---------------- */

static void sigFillRGB(CGContextRef c, double r, double g, double b, double a) {
    CGContextSetRGBFillColor(c, r, g, b, a);
}
static void sigStrokeRGB(CGContextRef c, double r, double g, double b, double a) {
    CGContextSetRGBStrokeColor(c, r, g, b, a);
}

/* 把圆角矩形路径追加到当前 path（不绘制）。
 * 真机崩溃教训（iOS16.5 Preferences SIGABRT，CGPathAddRoundedRect 断言）：
 * CoreGraphics 要求 2*cornerWidth<=rect.width 且 2*cornerHeight<=rect.height，
 * 尺寸为负/NaN 或半径超过短边一半都会 _CGHandleAssert→abort。
 * 这里统一做合法性校验并把半径 clamp 到短边一半，保证任何调用点（含后期新增款式）都安全。 */
static void sigAddRoundRect(CGContextRef c, double x, double y, double w, double h, double r) {
    if (!isfinite(x) || !isfinite(y) || !isfinite(w) || !isfinite(h) || !isfinite(r)) return;
    if (w <= 0.0 || h <= 0.0) return;
    if (r < 0.0) r = 0.0;
    double maxR = (w < h ? w : h) * 0.5;
    if (r > maxR) r = maxR;
    CGMutablePathRef p = CGPathCreateMutable();
    CGPathAddRoundedRect(p, NULL, CGRectMake(x, y, w, h), r, r);
    CGContextAddPath(c, p);
    CGPathRelease(p);
}

static void sigFillRoundRect(CGContextRef c, double x, double y, double w, double h, double r,
                             double r_, double g, double b, double a) {
    sigAddRoundRect(c, x, y, w, h, r);
    sigFillRGB(c, r_, g, b, a);
    CGContextFillPath(c);
}

/* 在 rect 内画竖向线性渐变：逻辑顶部 = top，逻辑底部 = bot（CTM 已翻转 y） */
static void sigVerticalGradient(CGContextRef c, double x, double y, double w, double h,
                               const double top[3], const double bot[3], double alpha) {
    CGColorSpaceRef cs = CGColorSpaceCreateDeviceRGB();
    CGFloat comps[8] = {
        top[0], top[1], top[2], alpha,
        bot[0], bot[1], bot[2], alpha
    };
    CGGradientRef grad = CGGradientCreateWithColorComponents(cs, comps, NULL, 2);
    CGColorSpaceRelease(cs);
    if (!grad) return;
    CGContextSaveGState(c);
    CGContextClipToRect(c, CGRectMake(x, y, w, h));
    CGContextDrawLinearGradient(c, grad, CGPointMake(x, y), CGPointMake(x, y + h), 0);
    CGContextRestoreGState(c);
    CGGradientRelease(grad);
}

/* 椭圆填充（逻辑坐标，y 向下） */
static void sigFillEllipse(CGContextRef c, double cx, double cy, double rx, double ry,
                           double r_, double g, double b, double a) {
    CGRect rect = CGRectMake(cx - rx, cy - ry, rx * 2.0, ry * 2.0);
    sigFillRGB(c, r_, g, b, a);
    CGContextFillEllipseInRect(c, rect);
}

/* 未激活格统一压到 25% 不透明度；返回是否激活，方便调用方决定装饰是否绘制 */
static int sigBarActive(int i, int activeBars) {
    return i < activeBars;
}

/* ---------------- 01 霓虹能量：青蓝紫粉渐变胶囊 + 外发光 + 顶部高光 ---------------- */

static const double NEON_MAIN[4][3] = {
    {45.0/255.0, 212.0/255.0, 191.0/255.0},
    {56.0/255.0, 189.0/255.0, 248.0/255.0},
    {167.0/255.0, 139.0/255.0, 250.0/255.0},
    {244.0/255.0, 114.0/255.0, 182.0/255.0}
};
static const double NEON_LIGHT[4][3] = {
    {190.0/255.0, 250.0/255.0, 244.0/255.0},
    {200.0/255.0, 235.0/255.0, 255.0/255.0},
    {226.0/255.0, 220.0/255.0, 255.0/255.0},
    {255.0/255.0, 214.0/255.0, 236.0/255.0}
};

static void sigDrawNeon(CGContextRef c, int activeBars) {
    for (int i = 0; i < 4; i++) {
        double x = SIG_X0 + (double)i * (SIG_BW + SIG_GAP);
        double y = sigTopY(i);
        double h = SIG_BASE - y;
        const double *main = NEON_MAIN[i];
        const double *light = NEON_LIGHT[i];

        CGContextSaveGState(c);
        CGContextSetAlpha(c, sigBarActive(i, activeBars) ? 1.0 : 0.25);

        /* 外发光：用同色圆角条做 shadow 源，blur 6（设计盒单位） */
        CGContextSaveGState(c);
        CGColorRef glow = CGColorCreateGenericRGB(main[0], main[1], main[2], 120.0/255.0);
        CGContextSetShadowWithColor(c, CGSizeMake(0, 0), 6.0, glow);
        CGColorRelease(glow);
        sigFillRoundRect(c, x, y, SIG_BW, h, SIG_BW * 0.5,
                         main[0], main[1], main[2], 1.0);
        CGContextRestoreGState(c);

        /* 主体：圆角裁剪后竖向渐变（与 Pillow 定稿一致：顶部饱和 main、底部浅亮 light）+ 顶部胶囊高光 */
        CGContextSaveGState(c);
        sigAddRoundRect(c, x, y, SIG_BW, h, SIG_BW * 0.5);
        CGContextClip(c);
        sigVerticalGradient(c, x, y, SIG_BW, h, main, light, 1.0);
        double hw = SIG_BW * 0.56;
        double hx = x + (SIG_BW - hw) * 0.5;
        double hy = y + 3.0;
        double hh = h * 0.30;
        double hr = hw * 0.5;
        if (hr > hh * 0.5) hr = hh * 0.5; /* 矮条高光半径不超过其高度一半，与 Pillow 自动 clamp 后一致 */
        sigFillRoundRect(c, hx, hy, hw, hh, hr, 1.0, 1.0, 1.0, 95.0/255.0);
        CGContextRestoreGState(c);

        CGContextRestoreGState(c);
    }
}

/* ---------------- 02 糖果萌系：粉彩粗描边胶囊 + 高光 + 最高格笑脸 ---------------- */

static const double CANDY_COL[4][3] = {
    {255.0/255.0, 143.0/255.0, 179.0/255.0},
    {255.0/255.0, 209.0/255.0, 102.0/255.0},
    {110.0/255.0, 231.0/255.0, 183.0/255.0},
    {124.0/255.0, 196.0/255.0, 255.0/255.0}
};
#define CANDY_INK_R (43.0/255.0)
#define CANDY_INK_G (43.0/255.0)
#define CANDY_INK_B (58.0/255.0)

static void sigDrawCandy(CGContextRef c, int activeBars) {
    for (int i = 0; i < 4; i++) {
        double x = SIG_X0 + (double)i * (SIG_BW + SIG_GAP);
        double y = sigTopY(i);
        double h = SIG_BASE - y;
        const double *col = CANDY_COL[i];

        CGContextSaveGState(c);
        CGContextSetAlpha(c, sigBarActive(i, activeBars) ? 1.0 : 0.25);

        /* 填充 + 粗描边（一次 FillStroke） */
        sigAddRoundRect(c, x, y, SIG_BW, h, SIG_BW * 0.5);
        sigFillRGB(c, col[0], col[1], col[2], 1.0);
        sigStrokeRGB(c, CANDY_INK_R, CANDY_INK_G, CANDY_INK_B, 1.0);
        CGContextSetLineWidth(c, 4.5);
        CGContextSetLineJoin(c, kCGLineJoinRound);
        CGContextDrawPath(c, kCGPathFillStroke);

        /* 糖果反光：偏左上方的柔和椭圆，裁在胶囊内 */
        CGContextSaveGState(c);
        sigAddRoundRect(c, x, y, SIG_BW, h, SIG_BW * 0.5);
        CGContextClip(c);
        double ew = SIG_BW * 0.36;
        double eh = fmax(5.0, h * 0.18);
        double ecx = x + SIG_BW * 0.38;
        double ecy = y + h * 0.26;
        sigFillEllipse(c, ecx, ecy, ew * 0.5, eh * 0.5, 1.0, 1.0, 1.0, 140.0/255.0);
        CGContextRestoreGState(c);

        /* 最高格（第 4 根）笑脸：两只眼睛 + 微笑弧线 */
        if (i == 3) {
            double ex = sigCenterX(3);
            double ey = y; /* = stop(3) = 10 */
            sigFillEllipse(c, ex - 4.2, ey + 34.0, 1.9, 1.9,
                           CANDY_INK_R, CANDY_INK_G, CANDY_INK_B, 1.0);
            sigFillEllipse(c, ex + 4.2, ey + 34.0, 1.9, 1.9,
                           CANDY_INK_R, CANDY_INK_G, CANDY_INK_B, 1.0);
            CGContextBeginPath(c);
            CGContextAddArc(c, ex, ey + 43.0, 5.0,
                             20.0 * M_PI / 180.0, 160.0 * M_PI / 180.0, 0);
            sigStrokeRGB(c, CANDY_INK_R, CANDY_INK_G, CANDY_INK_B, 1.0);
            CGContextSetLineWidth(c, 2.6);
            CGContextSetLineCap(c, kCGLineCapRound);
            CGContextStrokePath(c);
        }
        CGContextRestoreGState(c);
    }
}

/* ---------------- 03 爱心信号：四颗爱心递增 + 玫红渐变 + 深描边 + 高光 ---------------- */

static const double HEART_CX[4] = {16.5, 45.5, 74.5, 103.5};
static const double HEART_W[4]  = {15.0, 20.0, 25.0, 29.0};
static const double HEART_H[4]  = {17.0, 23.0, 29.0, 34.0};
static const double HEART_COL[4][3] = {
    {255.0/255.0, 183.0/255.0, 200.0/255.0},
    {255.0/255.0, 120.0/255.0, 155.0/255.0},
    {244.0/255.0,  63.0/255.0,  94.0/255.0},
    {225.0/255.0,  29.0/255.0,  72.0/255.0}
};
#define HEART_EDGE_R (159.0/255.0)
#define HEART_EDGE_G (18.0/255.0)
#define HEART_EDGE_B (57.0/255.0)

/* 用心形参数方程生成路径，映射到 (cx, base) 底部对齐、宽 w 高 h 的逻辑盒 */
static void sigAddHeartPath(CGContextRef c, double cx, double base, double w, double h) {
    const int N = 90;
    double rx[90], ry[90];
    double minX = 1e9, maxX = -1e9, minY = 1e9, maxY = -1e9;
    for (int i = 0; i < N; i++) {
        double t = 2.0 * M_PI * (double)i / (double)N;
        double s = sin(t);
        double x = 16.0 * s * s * s;
        double y = 13.0 * cos(t) - 5.0 * cos(2.0*t) - 2.0 * cos(3.0*t) - cos(4.0*t);
        rx[i] = x; ry[i] = y;
        if (x < minX) minX = x;
        if (x > maxX) maxX = x;
        if (y < minY) minY = y;
        if (y > maxY) maxY = y;
    }
    CGMutablePathRef p = CGPathCreateMutable();
    for (int i = 0; i < N; i++) {
        double px = cx + (rx[i] - minX) / (maxX - minX) * w - w * 0.5;
        double py = base - (ry[i] - minY) / (maxY - minY) * h;
        if (i == 0) CGPathMoveToPoint(p, NULL, px, py);
        else CGPathAddLineToPoint(p, NULL, px, py);
    }
    CGPathCloseSubpath(p);
    CGContextAddPath(c, p);
    CGPathRelease(p);
}

static void sigDrawHeart(CGContextRef c, int activeBars) {
    for (int i = 0; i < 4; i++) {
        double cx = HEART_CX[i], w = HEART_W[i], h = HEART_H[i];
        const double *col = HEART_COL[i];

        CGContextSaveGState(c);
        CGContextSetAlpha(c, sigBarActive(i, activeBars) ? 1.0 : 0.25);

        sigAddHeartPath(c, cx, SIG_BASE, w, h);
        sigFillRGB(c, col[0], col[1], col[2], 1.0);
        sigStrokeRGB(c, HEART_EDGE_R, HEART_EDGE_G, HEART_EDGE_B, 1.0);
        CGContextSetLineWidth(c, 3.2);
        CGContextSetLineJoin(c, kCGLineJoinRound);
        CGContextDrawPath(c, kCGPathFillStroke);

        /* 左上高光 */
        double hx = cx - w * 0.18;
        double hy = SIG_BASE - h * 0.72;
        sigFillEllipse(c, hx, hy, 2.4, 3.2, 1.0, 1.0, 1.0, 140.0/255.0);

        CGContextRestoreGState(c);
    }
}

/* ---------------- 04 电摩速度：荧光绿切角条 + 速度线 + 头顶闪电 ---------------- */

static const double MOTO_TOP[3] = {217.0/255.0, 249.0/255.0, 157.0/255.0};
static const double MOTO_BOT[3] = {101.0/255.0, 163.0/255.0, 13.0/255.0};
static const double MOTO_HS[4]  = {24.0, 38.0, 50.0, 60.0};
#define MOTO_INK_R (15.0/255.0)
#define MOTO_INK_G (23.0/255.0)
#define MOTO_INK_B (42.0/255.0)

/* 右上角斜切的五边形条 */
static void sigAddMotoBarPath(CGContextRef c, double x, double y, double w, double h, double cut) {
    CGMutablePathRef p = CGPathCreateMutable();
    CGPathMoveToPoint(p, NULL, x, y);
    CGPathAddLineToPoint(p, NULL, x + w - cut, y);
    CGPathAddLineToPoint(p, NULL, x + w, y + cut);
    CGPathAddLineToPoint(p, NULL, x + w, y + h);
    CGPathAddLineToPoint(p, NULL, x, y + h);
    CGPathCloseSubpath(p);
    CGContextAddPath(c, p);
    CGPathRelease(p);
}

/* 闪电多边形（归一化 0..1 点），映射到中心 (cx,cy)、宽 w 高 h */
static void sigAddBoltPath(CGContextRef c, double cx, double cy, double w, double h) {
    static const double pts[7][2] = {
        {0.55, 0.00}, {0.12, 0.56}, {0.42, 0.56}, {0.30, 1.00},
        {0.92, 0.38}, {0.60, 0.38}, {0.74, 0.00}
    };
    CGMutablePathRef p = CGPathCreateMutable();
    for (int i = 0; i < 7; i++) {
        double px = cx + (pts[i][0] - 0.5) * w;
        double py = cy + (pts[i][1] - 0.5) * h;
        if (i == 0) CGPathMoveToPoint(p, NULL, px, py);
        else CGPathAddLineToPoint(p, NULL, px, py);
    }
    CGPathCloseSubpath(p);
    CGContextAddPath(c, p);
    CGPathRelease(p);
}

static void sigDrawMoto(CGContextRef c, int activeBars) {
    for (int i = 0; i < 4; i++) {
        double x = SIG_X0 + (double)i * (SIG_BW + SIG_GAP);
        double y = SIG_BASE - MOTO_HS[i];
        double h = MOTO_HS[i];
        double cut = 7.0;

        CGContextSaveGState(c);
        CGContextSetAlpha(c, sigBarActive(i, activeBars) ? 1.0 : 0.25);

        /* 渐变主体（裁在切角多边形内） */
        CGContextSaveGState(c);
        sigAddMotoBarPath(c, x, y, SIG_BW, h, cut);
        CGContextClip(c);
        /* 与 Pillow 定稿一致：顶部深绿 MOTO_BOT(green_bot) → 底部浅黄绿 MOTO_TOP(green_top) */
        sigVerticalGradient(c, x, y, SIG_BW, h, MOTO_BOT, MOTO_TOP, 1.0);

        /* 速度线：矮条 1 条、高条 2 条，斜向右上，不伸出条外 */
        int lines = (h < 30.0) ? 1 : 2;
        CGContextSetLineWidth(c, 2.0);
        CGContextSetLineCap(c, kCGLineCapRound);
        sigStrokeRGB(c, 1.0, 1.0, 1.0, 110.0/255.0);
        for (int k = 0; k < lines; k++) {
            double yy = y + h * (0.34 + 0.30 * (double)k);
            CGContextBeginPath(c);
            CGContextMoveToPoint(c, x + 4.0, yy + 6.0);
            CGContextAddLineToPoint(c, x + SIG_BW - 5.0, yy);
            CGContextStrokePath(c);
        }
        CGContextRestoreGState(c);

        /* 深色描边 */
        sigAddMotoBarPath(c, x, y, SIG_BW, h, cut);
        sigStrokeRGB(c, MOTO_INK_R, MOTO_INK_G, MOTO_INK_B, 1.0);
        CGContextSetLineWidth(c, 3.0);
        CGContextSetLineJoin(c, kCGLineJoinRound);
        CGContextStrokePath(c);

        CGContextRestoreGState(c);
    }

    /* 头顶闪电：跟随最高格激活状态，与条顶留缝 */
    CGContextSaveGState(c);
    CGContextSetAlpha(c, activeBars >= 4 ? 1.0 : 0.25);
    sigAddBoltPath(c, sigCenterX(3), 9.0, 14.0, 15.0);
    sigFillRGB(c, 250.0/255.0, 204.0/255.0, 21.0/255.0, 1.0);
    sigStrokeRGB(c, MOTO_INK_R, MOTO_INK_G, MOTO_INK_B, 1.0);
    CGContextSetLineWidth(c, 2.6);
    CGContextSetLineJoin(c, kCGLineJoinRound);
    CGContextDrawPath(c, kCGPathFillStroke);
    CGContextRestoreGState(c);
}

/* ---------------- 05 像素复古：8-bit 像素柱 + 投影 + 高光 + 纹理点 ---------------- */

#define PIX_PW 18.0
static const double PIX_HS[4] = {24.0, 36.0, 48.0, 60.0};
#define PIX_DARK_R (15.0/255.0)
#define PIX_DARK_G (56.0/255.0)
#define PIX_DARK_B (15.0/255.0)
#define PIX_BODY_R (139.0/255.0)
#define PIX_BODY_G (172.0/255.0)
#define PIX_BODY_B (15.0/255.0)
#define PIX_LITE_R (188.0/255.0)
#define PIX_LITE_G (220.0/255.0)
#define PIX_LITE_B (15.0/255.0)
#define PIX_DOT_R (48.0/255.0)
#define PIX_DOT_G (98.0/255.0)
#define PIX_DOT_B (48.0/255.0)

static void sigDrawPixel(CGContextRef c, int activeBars) {
    for (int i = 0; i < 4; i++) {
        double cx = sigCenterX(i);
        double x = cx - PIX_PW * 0.5;
        double y = SIG_BASE - PIX_HS[i];
        double h = PIX_HS[i];

        CGContextSaveGState(c);
        CGContextSetAlpha(c, sigBarActive(i, activeBars) ? 1.0 : 0.25);

        /* 右下投影 */
        sigFillRoundRect(c, x + 3.0, y + 3.0, PIX_PW, h, 0.0,
                         PIX_DARK_R, PIX_DARK_G, PIX_DARK_B, 1.0);

        /* 主体 + 深色描边 */
        sigAddRoundRect(c, x, y, PIX_PW, h, 0.0);
        sigFillRGB(c, PIX_BODY_R, PIX_BODY_G, PIX_BODY_B, 1.0);
        sigStrokeRGB(c, PIX_DARK_R, PIX_DARK_G, PIX_DARK_B, 1.0);
        CGContextSetLineWidth(c, 3.0);
        CGContextDrawPath(c, kCGPathFillStroke);

        /* 顶部亮条 */
        sigFillRoundRect(c, x + 2.0, y + 2.0, PIX_PW - 4.0, 4.0, 0.0,
                         PIX_LITE_R, PIX_LITE_G, PIX_LITE_B, 1.0);

        /* 左侧高光列 */
        sigFillRoundRect(c, x + 2.0, y + 8.0, 3.0, h - 10.0, 0.0,
                         PIX_LITE_R, PIX_LITE_G, PIX_LITE_B, 120.0/255.0);

        /* 像素纹理点 */
        for (double ry = y + 12.0; ry < SIG_BASE - 4.0; ry += 10.0) {
            sigFillRoundRect(c, x + 8.0, ry, 4.0, 4.0, 0.0,
                             PIX_DOT_R, PIX_DOT_G, PIX_DOT_B, 200.0/255.0);
        }

        CGContextRestoreGState(c);
    }
}

/* ---------------- 主题表（后期加款只改这里 + switch） ---------------- */

static const char *const SIG_NAMES[JB_SIGNAL_STYLE_COUNT] = {
    "霓虹能量", "糖果萌系", "爱心信号", "电摩速度", "像素复古"
};
static const char *const SIG_DESCS[JB_SIGNAL_STYLE_COUNT] = {
    "青蓝紫粉渐变 · 外发光",
    "粉彩胶囊 · 粗描边 · 笑脸",
    "四颗爱心递增 · 玫红渐变",
    "黑底荧光绿切角 · 闪电",
    "8-bit 像素柱 · GameBoy 绿"
};

const char *JBSignalStyleName(int style) {
    if (style < 0 || style >= JB_SIGNAL_STYLE_COUNT) return "";
    return SIG_NAMES[style];
}
const char *JBSignalStyleDesc(int style) {
    if (style < 0 || style >= JB_SIGNAL_STYLE_COUNT) return "";
    return SIG_DESCS[style];
}

/* ---------------- 主绘制入口 ---------------- */

/* 五款主题分发。调用前 CTM 必须已进入「120x96 设计盒、原点左上、y 向下」坐标系。
 * 抽出独立函数是为了让双卡组合预览能把主卡嵌套映射到子 rect 后复用同一套画法。 */
static void sigDrawStyle(CGContextRef ctx, int style, int activeBars) {
    switch (style) {
        case 0: sigDrawNeon(ctx, activeBars); break;
        case 1: sigDrawCandy(ctx, activeBars); break;
        case 2: sigDrawHeart(ctx, activeBars); break;
        case 3: sigDrawMoto(ctx, activeBars); break;
        default: sigDrawPixel(ctx, activeBars); break;
    }
}

void JBSignalDraw(CGContextRef ctx, CGRect rect, int style,
                  int activeBars, int totalBars, int dark) {
    (void)totalBars; (void)dark;
    if (!ctx || rect.size.width <= 0.0 || rect.size.height <= 0.0) return;
    if (style < 0 || style >= JB_SIGNAL_STYLE_COUNT) style = 0;
    if (activeBars < 0) activeBars = 0;
    if (activeBars > 4) activeBars = 4; /* iOS 蜂窝信号固定 4 格 */

    /* 120x96 设计盒等比 fit 到 rect 并居中 */
    double s = fmin(rect.size.width / SIG_W, rect.size.height / SIG_H);
    if (!isfinite(s) || s <= 0.0) s = 1.0;
    double dw = SIG_W * s, dh = SIG_H * s;
    double tx = rect.origin.x + (rect.size.width - dw) * 0.5;
    double ty = rect.origin.y + (rect.size.height - dh) * 0.5;

    CGContextSaveGState(ctx);
    CGContextTranslateCTM(ctx, tx, ty);
    CGContextScaleCTM(ctx, s, s);
    /* 翻转 y：之后所有坐标都按 Pillow 设计稿（原点左上、y 向下）书写 */
    CGContextTranslateCTM(ctx, 0.0, SIG_H);
    CGContextScaleCTM(ctx, 1.0, -1.0);

    sigDrawStyle(ctx, style, activeBars);

    CGContextRestoreGState(ctx);
}

/* ---------------- 位图导出（SB layer.contents / 设置页 UIImageView 共用） ---------------- */

CGImageRef JBSignalCreateImage(int style, int activeBars, int totalBars,
                               double wPt, double hPt, double scale) {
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
    JBSignalDraw(ctx, CGRectMake(0.0, 0.0, wPt, hPt), style, activeBars, totalBars, 0);

    CGImageRef img = CGBitmapContextCreateImage(ctx);
    CGContextRelease(ctx);
    return img;
}

/* ==========================================================================
 * 双卡副卡「点状」方案（定稿：tools/render_signal_dual_dots_preview.py 方案 A）
 * 主卡 = 各款 4 格递增条（复用 sigDrawStyle）；副卡 = 4 个等大圆角方块点，
 * 点随主题配色/质感，与主卡逐列对齐。本区块同时服务：
 *   - 设置页双卡组合预览（JBSignalDrawDualCombo，固定几何对齐）
 *   - SpringBoard 双卡副卡 host（JBSignalDrawDots，在小 rect 内自适应填满）
 * ==========================================================================*/

/* 画一个副卡方块点。调用前 CTM 必须已进入「y 向下」设计坐标系；
 * cx=中心点 x，top=点顶 y，d=边长。active=0 时整体压到 25% 不透明度。 */
static void sigDrawOneDotAt(CGContextRef c, int style, int i,
                            double cx, double top, double d, int active) {
    if (!isfinite(cx) || !isfinite(top) || !isfinite(d) || d <= 0.0) return;
    double x = cx - d * 0.5;
    double y = top;
    double r = d * 0.30;

    CGContextSaveGState(c);
    CGContextSetAlpha(c, active ? 1.0 : 0.25);

    if (style == 0) {
        /* 霓虹：同色 shadow 外发光 + 顶部主色→底部浅色竖向渐变 + 顶部高光 */
        const double *main = NEON_MAIN[i];
        const double *light = NEON_LIGHT[i];
        CGContextSaveGState(c);
        CGColorRef glow = CGColorCreateGenericRGB(main[0], main[1], main[2], 110.0/255.0);
        CGContextSetShadowWithColor(c, CGSizeMake(0, 0), d * 0.22, glow);
        CGColorRelease(glow);
        sigFillRoundRect(c, x, y, d, d, r, main[0], main[1], main[2], 1.0);
        CGContextRestoreGState(c);

        CGContextSaveGState(c);
        sigAddRoundRect(c, x, y, d, d, r);
        CGContextClip(c);
        sigVerticalGradient(c, x, y, d, d, main, light, 1.0);
        double hw = d * 0.42, hh = d * 0.26;
        sigFillRoundRect(c, cx - hw * 0.5, y + d * 0.16, hw, hh, hw * 0.5,
                         1.0, 1.0, 1.0, 110.0/255.0);
        CGContextRestoreGState(c);
    } else if (style == 1) {
        /* 糖果：粉彩填充 + 墨色粗描边 + 顶部椭圆高光 */
        const double *col = CANDY_COL[i];
        sigAddRoundRect(c, x, y, d, d, r);
        sigFillRGB(c, col[0], col[1], col[2], 1.0);
        sigStrokeRGB(c, CANDY_INK_R, CANDY_INK_G, CANDY_INK_B, 1.0);
        CGContextSetLineWidth(c, d * 0.17);
        CGContextSetLineJoin(c, kCGLineJoinRound);
        CGContextDrawPath(c, kCGPathFillStroke);
        sigFillEllipse(c, cx, y + d * 0.34, d * 0.17, d * 0.10,
                       1.0, 1.0, 1.0, 150.0/255.0);
    } else if (style == 2) {
        /* 爱心款副卡：玫红圆角方块点（保持「点」的统一形态）+ 深玫红描边 + 高光 */
        sigAddRoundRect(c, x, y, d, d, r);
        sigFillRGB(c, 225.0/255.0, 29.0/255.0, 72.0/255.0, 1.0);
        sigStrokeRGB(c, HEART_EDGE_R, HEART_EDGE_G, HEART_EDGE_B, 1.0);
        CGContextSetLineWidth(c, d * 0.16);
        CGContextSetLineJoin(c, kCGLineJoinRound);
        CGContextDrawPath(c, kCGPathFillStroke);
        sigFillEllipse(c, cx - d * 0.09, y + d * 0.31, d * 0.11, d * 0.11,
                       1.0, 1.0, 1.0, 150.0/255.0);
    } else if (style == 3) {
        /* 电摩：右上切角五边形 + 顶浅黄绿→底深绿竖向渐变 + 深色描边 */
        double cut = d * 0.26;
        CGMutablePathRef p = CGPathCreateMutable();
        CGPathMoveToPoint(p, NULL, x, y);
        CGPathAddLineToPoint(p, NULL, x + d - cut, y);
        CGPathAddLineToPoint(p, NULL, x + d, y + cut);
        CGPathAddLineToPoint(p, NULL, x + d, y + d);
        CGPathAddLineToPoint(p, NULL, x, y + d);
        CGPathCloseSubpath(p);
        CGContextAddPath(c, p);
        CGContextSaveGState(c);
        CGContextClip(c);
        sigVerticalGradient(c, x, y, d, d, MOTO_TOP, MOTO_BOT, 1.0);
        CGContextRestoreGState(c);
        CGContextAddPath(c, p);
        sigStrokeRGB(c, MOTO_INK_R, MOTO_INK_G, MOTO_INK_B, 1.0);
        CGContextSetLineWidth(c, d * 0.16);
        CGContextSetLineJoin(c, kCGLineJoinRound);
        CGContextStrokePath(c);
        CGPathRelease(p);
    } else {
        /* 像素：直角方块 + 深绿描边 + 顶部亮条 + 内部像素点 */
        sigAddRoundRect(c, x, y, d, d, 0.0);
        sigFillRGB(c, PIX_BODY_R, PIX_BODY_G, PIX_BODY_B, 1.0);
        sigStrokeRGB(c, PIX_DARK_R, PIX_DARK_G, PIX_DARK_B, 1.0);
        CGContextSetLineWidth(c, d * 0.16);
        CGContextDrawPath(c, kCGPathFillStroke);
        double inset = d * 0.13;
        sigFillRoundRect(c, x + inset, y + inset, d - 2.0 * inset, d * 0.30, 0.0,
                         PIX_LITE_R, PIX_LITE_G, PIX_LITE_B, 1.0);
        sigFillRoundRect(c, cx - d * 0.12, y + d * 0.52, d * 0.24, d * 0.20, 0.0,
                         PIX_DOT_R, PIX_DOT_G, PIX_DOT_B, 220.0/255.0);
    }

    CGContextRestoreGState(c);
}

/* 副卡 host：在任意 rect 内自适应画 4 个等大点（均匀填满、垂直居中）。
 * 与设置页组合预览不同，这里不要求与主卡逐列对齐——主/副是状态栏里两个独立视图，
 * iOS 已各自定位，副卡只需在自己的小 bounds 内把 4 个点画饱满。 */
void JBSignalDrawDots(CGContextRef ctx, CGRect rect, int style,
                      int activeBars, int totalBars, int dark) {
    (void)totalBars; (void)dark;
    if (!ctx || rect.size.width <= 0.0 || rect.size.height <= 0.0) return;
    if (style < 0 || style >= JB_SIGNAL_STYLE_COUNT) style = 0;
    if (activeBars < 0) activeBars = 0;
    if (activeBars > 4) activeBars = 4;

    CGContextSaveGState(ctx);
    CGContextTranslateCTM(ctx, rect.origin.x, rect.origin.y);
    CGContextTranslateCTM(ctx, 0.0, rect.size.height);
    CGContextScaleCTM(ctx, 1.0, -1.0);
    /* 此后坐标：原点在 rect 左上角，x 向右、y 向下，范围 W x H */
    double W = rect.size.width, H = rect.size.height;
    const double gapRatio = 0.62;
    double dByW = W * 0.92 / (4.0 + 3.0 * gapRatio);
    double d = fmin(dByW, H * 0.86);
    if (!isfinite(d) || d <= 0.0) d = fmin(W / 6.0, H * 0.8);
    double gap = d * gapRatio;
    double totalW = 4.0 * d + 3.0 * gap;
    double x0 = (W - totalW) * 0.5;
    double top = (H - d) * 0.5;
    for (int i = 0; i < 4; i++) {
        double cx = x0 + d * 0.5 + (double)i * (d + gap);
        sigDrawOneDotAt(ctx, style, i, cx, top, d, i < activeBars);
    }
    CGContextRestoreGState(ctx);
}

/* 双卡组合预览：120x112 设计盒，主卡条在上、副卡点在下且逐列对齐。 */
void JBSignalDrawDualCombo(CGContextRef ctx, CGRect rect, int style,
                           int activeBars, int totalBars, int dark) {
    (void)totalBars; (void)dark;
    if (!ctx || rect.size.width <= 0.0 || rect.size.height <= 0.0) return;
    if (style < 0 || style >= JB_SIGNAL_STYLE_COUNT) style = 0;
    if (activeBars < 0) activeBars = 0;
    if (activeBars > 4) activeBars = 4;

    const double DW = 120.0, DH = 112.0;
    double s = fmin(rect.size.width / DW, rect.size.height / DH);
    if (!isfinite(s) || s <= 0.0) s = 1.0;
    double dw = DW * s, dh = DH * s;
    double tx = rect.origin.x + (rect.size.width - dw) * 0.5;
    double ty = rect.origin.y + (rect.size.height - dh) * 0.5;

    CGContextSaveGState(ctx);
    CGContextTranslateCTM(ctx, tx, ty);
    CGContextScaleCTM(ctx, s, s);
    CGContextTranslateCTM(ctx, 0.0, DH);
    CGContextScaleCTM(ctx, 1.0, -1.0);
    /* 此后进入 120x112 组合盒、原点左上、y 向下 */

    /* 主卡：把 120x96 单卡盒映射到 (M_X,M_Y,M_W,M_H)，K=M_W/120。
     * 内外都是 y 向下，只需平移+缩放，不能再翻转。 */
    const double M_X = 11.0, M_Y = 6.0, M_W = 98.0, M_H = 78.4;
    /* 98:78.4 = 120:96，宽高缩放一致；用 fmin 兜底，比例万一偏差也不会拉伸变形 */
    const double K = fmin(M_W / SIG_W, M_H / SIG_H);
    CGContextSaveGState(ctx);
    CGContextTranslateCTM(ctx, M_X, M_Y);
    CGContextScaleCTM(ctx, K, K);
    sigDrawStyle(ctx, style, activeBars);
    CGContextRestoreGState(ctx);

    /* 副卡点：点中心与主卡第 i 根条中心同列（M_X + scx(i)*K），几何与 Pillow 定稿一致 */
    double dotD = SIG_BW * K * 0.92;
    double dotTop = M_Y + SIG_BASE * K + 9.0 * K;
    for (int i = 0; i < 4; i++) {
        double cx = M_X + sigCenterX(i) * K;
        sigDrawOneDotAt(ctx, style, i, cx, dotTop, dotD, i < activeBars);
    }

    CGContextRestoreGState(ctx);
}

CGImageRef JBSignalCreateDotsImage(int style, int activeBars, int totalBars,
                                   double wPt, double hPt, double scale) {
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

    CGContextScaleCTM(ctx, scale, scale);
    JBSignalDrawDots(ctx, CGRectMake(0.0, 0.0, wPt, hPt), style, activeBars, totalBars, 0);

    CGImageRef img = CGBitmapContextCreateImage(ctx);
    CGContextRelease(ctx);
    return img;
}

CGImageRef JBSignalCreateDualImage(int style, int activeBars, int totalBars,
                                   double wPt, double hPt, double scale) {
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

    CGContextScaleCTM(ctx, scale, scale);
    JBSignalDrawDualCombo(ctx, CGRectMake(0.0, 0.0, wPt, hPt), style, activeBars, totalBars, 0);

    CGImageRef img = CGBitmapContextCreateImage(ctx);
    CGContextRelease(ctx);
    return img;
}
