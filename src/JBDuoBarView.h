/*
 * JBDuoBarView.h — 季伯状态栏 · iPhone Duo 三合一聚合视图管理器（SpringBoard 侧）
 *
 * 职责：
 *   1. 在状态栏容器（STUIStatusBar / _UIStatusBar / UIStatusBar，沿电池视图
 *      superview 链按类名 "StatusBar" 查找）上挂载一个 UIImageView，显示
 *      JBDuoDraw 生成的三合一圆形图；
 *   2. 以原生电池/WiFi/信号/蜂窝 glyph 的联合 frame（cluster union）中心定位，
 *      适配 iOS 15.0–17.3.1 不同状态栏布局；
 *   3. 递归隐藏原生电池/WiFi/信号/蜂窝/飞行模式 glyph（UIView.hidden + 关联对象
 *      记录原始 hidden，关闭时精确还原），实现互斥接管——Duo 开启时只显示聚合图，
 *      关闭时原样恢复；
 *   4. 定时重绘 + 重新挂载，自愈容器重建 / App 切换 / 布局变化。
 *
 * 数据：JBTweak.m 采集后写 C 全局 JBDuoState（JBDuoStateUpdate），
 *       本管理器定时器每秒 JBDuoStateGet 读取并重绘，避免高频重绘。
 *
 * 规范：主 dylib 禁 CFString 字面量与 block——字符串/选择器运行时构造，
 *       NSTimer 用 target-action。
 */
#import <UIKit/UIKit.h>
#import "JBDuoDraw.h"

NS_ASSUME_NONNULL_BEGIN

/* JBTweak.m 实现：每秒轮询 STStatusBarData 权威模型 + 各 host 表兜底采集最新状态。
 * Duo 接管后原生 glyph 被 UIView.hidden 隐藏，系统可能不再回调 layoutSubviews，
 * 仅靠 Apply 采集会停在旧值/空值，故由 JBDuoManager 定时器在启用时每秒调用。 */
void JBDuoPollCollect(void);

/* 1.0.48 自适应 v2：权威时间文字色 + 多 window 扫描 + 多帧迟滞 + 矛盾自愈。
 * 由 1s poll 与 manager 的 0.2s 复检 timer 共同调用；候选变化时内部自驱动复检。 */
void JBDuoAdaptPoll(void);

/* 控制中心场景识别（iOS15–17 由 SpringBoard 的 SBControlCenter 系列与 CCUI 系列
 * 类承载，其顶部有独立状态栏实例）：
 *   JBDuoIsControlCenterView —— 视图是否处于控制中心层级（沿 superview 链与 window）；
 *   JBDuoControlCenterVisible —— 当前是否存在可见的控制中心窗口（覆盖控制中心复用
 *                                 主屏状态栏实例的情况）。
 * 控制中心下拉时 Duo 必须完全不注入并恢复原生 glyph，关闭后再自动恢复。 */
BOOL JBDuoIsControlCenterView(UIView *v);
BOOL JBDuoControlCenterVisible(void);

@interface JBDuoManager : NSObject

+ (instancetype)shared;

/* 总开关：YES=挂载聚合图 + 隐藏原生 glyph + 启动定时刷新；
 *         NO =移除聚合图 + 恢复全部原生 glyph + 停止定时器。 */
- (void)setDuoEnabled:(BOOL)on;

/* 偏好变化（JBReload）：更新绘制偏好，并立即重绘一次。 */
- (void)applyPrefs:(const JBDuoPrefs *)pf;

/* 用最新全局状态 + 当前偏好，让所有已挂载且启用的 bar 立即重绘
 * （poll 更新 dark/状态后调用，不等下一秒 tick）。 */
- (void)refreshAllBars;

/* 自适应候选变化时启动 0.2s 短复检 timer（约 1.6s 后自动停止），让切换 App 后的
 * 深浅确认在 1s poll 之外快速完成；timer 已存在时不重建、不重置计数。 */
- (void)ensureAdaptTimer;

/* 电池视图 layout 时调用：以 anchor 为锚点查找容器、定位、隐藏 glyph、重绘。
 * 内部幂等，可在每次电池 layoutSubviews 重复调用。 */
- (void)attachWithAnchor:(UIView *)anchor;

@end

NS_ASSUME_NONNULL_END
