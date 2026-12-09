#ifndef JB_SIGNAL_DRAW_H
#define JB_SIGNAL_DRAW_H

#include <CoreGraphics/CoreGraphics.h>

#ifdef __cplusplus
extern "C" {
#endif

/* 信号主题数量 = 前 25 款纯矢量主题 + 15 款奇葩双卡位图主题（5 款 × 3 配色）。
 * 后期加款：矢量在 JBSignalDraw.c 的名字/描述/绘制 switch 里追加，位图在 weird/ 入库；
 * 设置页网格与 SpringBoard hook 都按这个数量自动扩展。 */
#define JB_SIGNAL_STYLE_COUNT 40

/* ---- 奇葩双卡位图系列（Weird Signal Icons Dual SIM，index 25..39）----
 * 与前 25 款矢量主题不同：这 15 款是整图位图（一张图内含上排 SIM1 / 下排 SIM2），
 * 资源在 JiboBatteryIconResources.bundle/weird/，由 JBWeirdSignalCreateImage 解码。
 * 布局：index = 25 + mode*5 + design；mode 0=color 1=white 2=black，design 0..4。 */
#define JB_WEIRD_START     25
#define JB_WEIRD_DESIGNS   5
#define JB_WEIRD_MODES     3
#define JB_WEIRD_COUNT     (JB_WEIRD_DESIGNS * JB_WEIRD_MODES) /* 15 */
#define JB_WEIRD_W_PT      36.0   /* 素材逻辑尺寸 36x22 pt（@3x 108x66） */
#define JB_WEIRD_H_PT      22.0

/* 主题显示名（UTF-8 静态 C 字符串，设置页卡片用）；越界返回空串。 */
const char *JBSignalStyleName(int style);

/* 主题一句话描述（UTF-8）；越界返回空串。 */
const char *JBSignalStyleDesc(int style);

/* 在 rect 内按 120x96 设计盒等比居中绘制蜂窝信号（4 格递增、底部对齐）。
 * activeBars = 已激活格数（0..totalBars），totalBars = 总格数（通常 4）。
 * 未激活格统一用同色系约 25% 透明度表达。
 * dark = 1 表示深色状态栏背景（预留；当前五款均为自带描边的彩色矢量，深浅底都可见）。 */
void JBSignalDraw(CGContextRef ctx, CGRect rect, int style,
                  int activeBars, int totalBars, int dark);

/* 直接渲染成一张 RGBA 位图（wPt*hPt 点，scale 倍像素），供 SpringBoard
 * layer.contents 与设置页 UIImageView 共用。返回的 CGImage 由调用方 CGImageRelease。 */
CGImageRef JBSignalCreateImage(int style, int activeBars, int totalBars,
                               double wPt, double hPt, double scale);

/* 副卡信号：在 rect 内自适应绘制 4 个等大圆角方块点（方案 A：点随主题配色/质感）。
 * 供 SpringBoard 双卡副卡 host（独立小视图）使用，4 点在 rect 内均匀填满、垂直居中。 */
void JBSignalDrawDots(CGContextRef ctx, CGRect rect, int style,
                      int activeBars, int totalBars, int dark);

/* 双卡组合预览：一个 120x112 设计盒内，上半为主卡 4 格递增条、下半为 4 个等大主题色点，
 * 副卡点与主卡条逐列对齐（设置页「双卡」卡片用，所见即所得）。 */
void JBSignalDrawDualCombo(CGContextRef ctx, CGRect rect, int style,
                           int activeBars, int totalBars, int dark);

/* 副卡点位图（SpringBoard 副卡 host 用）/ 双卡组合位图（设置页卡片用）。 */
CGImageRef JBSignalCreateDotsImage(int style, int activeBars, int totalBars,
                                   double wPt, double hPt, double scale);
CGImageRef JBSignalCreateDualImage(int style, int activeBars, int totalBars,
                                   double wPt, double hPt, double scale);

/* ---- 奇葩双卡位图系列 ---- */
/* style 是否属于奇葩位图系列（25..39）。 */
int JBWeirdIsStyle(int style);
/* 全局 style 解码为 design(0..4) 与 mode(0=color,1=white,2=black)；非奇葩返回 0。 */
void JBWeirdDecode(int style, int *design, int *mode);
/* 配色短名（"color"/"white"/"black"），越界返回 "color"。 */
const char *JBWeirdModeName(int mode);
/* 加载奇葩双卡整图并渲染到 wPt×hPt（点，scale 倍像素）。
 * sim1/sim2 为 0..4 格（上排 SIM1 / 下排 SIM2）；返回 CGImageRef 由调用方
 * CGImageRelease，失败返回 NULL（调用方应回退原生，避免空白）。
 * 内部按 scale 选 @2x/@3x 源图并 aspect-fit 重绘，保证不变形。 */
CGImageRef JBWeirdSignalCreateImage(int style, int sim1, int sim2,
                                    double wPt, double hPt, double scale);

#ifdef __cplusplus
}
#endif

#endif /* JB_SIGNAL_DRAW_H */
