#ifndef JB_SIGNAL_DRAW_H
#define JB_SIGNAL_DRAW_H

#include <CoreGraphics/CoreGraphics.h>

#ifdef __cplusplus
extern "C" {
#endif

/* 蜂窝信号主题数量。后期加款：在 JBSignalDraw.c 的名字/描述/绘制 switch 里追加即可，
 * 设置页网格与 SpringBoard hook 都按这个数量自动扩展。 */
#define JB_SIGNAL_STYLE_COUNT 5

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

#ifdef __cplusplus
}
#endif

#endif /* JB_SIGNAL_DRAW_H */
