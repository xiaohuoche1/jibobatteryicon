/*
 * JBDuoBarView.m — iPhone Duo 三合一聚合视图管理器（SpringBoard 侧）
 *
 * 见 JBDuoBarView.h 的职责说明。本文件含两个类：
 *   JBDuoBarView  —— 单个状态栏容器上的聚合视图（imageView + 定位 + 隐藏 + 重绘）；
 *   JBDuoManager   —— 单例，管理所有容器的 bar、全局偏好与一个 1s 刷新定时器。
 *
 * 1.0.43#35 真机反馈修复：
 *   - 关闭 Duo 后右上角原生图标全空白、必须 respring：隐藏 glyph 从 layer.hidden
 *     改回 UIView.hidden，并在关联对象里记录【隐藏前的原始 hidden】，恢复时精确
 *     还原原值（不再用 sub.hidden——Duo 运行期间系统可能改写它，导致恢复后仍隐藏）；
 *   - 删除「单击展开，3 秒自动收缩」整套交互（JBDuoTapImageView / peek / tapExpand）；
 *   - 数据采集改由 JBTweak.m 的 STStatusBarData 权威模型负责，本文件只负责显示与隐藏。
 *
 * 规范：主 dylib 禁 CFString 字面量与 block；本文件所有 NSString/SEL 运行时构造，
 *       NSTimer 用 target-action，递归用普通 ObjC 方法。
 */
#import "JBDuoBarView.h"
#import <objc/runtime.h>
#import <objc/message.h>
#import <stdio.h>
#import <stdarg.h>
#import <time.h>
#import <string.h>

/* 运行时选择器（与 JBTweak.m 的 JBSel 同规范，本文件独立；类名/日志均用 C 串） */
static SEL JBDSel(const char *name) {
    return sel_registerName(name);
}

/* 与 JBTweak.m 同一日志文件，加 [duo] 前缀便于真机排查 */
static void JBDuoLog(const char *format, ...) __attribute__((format(printf,1,2)));
static void JBDuoLog(const char *format, ...) {
    FILE *file = fopen("/var/mobile/Library/Logs/JiboBatteryIcon.log", "a");
    if (!file) return;
    time_t now = time(NULL);
    struct tm stamp;
    localtime_r(&now, &stamp);
    fprintf(file, "%04d-%02d-%02d %02d:%02d:%02d [duo] ",
            stamp.tm_year + 1900, stamp.tm_mon + 1, stamp.tm_mday,
            stamp.tm_hour, stamp.tm_min, stamp.tm_sec);
    va_list args; va_start(args, format);
    vfprintf(file, format, args);
    va_end(args);
    fputc('\n', file);
    fclose(file);
}

/* 关联对象 key：container -> 对应 bar；glyph -> 被我们隐藏前的原始 hidden(NSNumber BOOL)；
 * 祖先视图 -> 被我们临时打开 userInteractionEnabled 前的原始值(NSNumber BOOL)。 */
static const char JBDuoBarKey = 0;
static const char JBDuoHiddenKey = 0;
static const char JBDuoTouchOrigKey = 0;

/* 判定一个视图类是否为原生电池/WiFi/信号/蜂窝/飞行模式 glyph（C 字符串匹配，
 * 不产生 CFString 字面量）。DuoBar 同款类名策略。 */
static BOOL JBDuoIsGlyphClass(Class cls) {
    if (!cls) return NO;
    const char *name = class_getName(cls);
    if (!name) return NO;
    return (strstr(name, "Battery") != NULL) ||
           (strstr(name, "Wifi") != NULL) ||
           (strstr(name, "WiFi") != NULL) ||
           (strstr(name, "Cellular") != NULL) ||
           (strstr(name, "Signal") != NULL) ||
           (strstr(name, "Airplane") != NULL); /* 覆盖 AirplaneMode/AirplaneView 等飞行 glyph */
}

/* 控制中心类名识别：iOS15–17 控制中心由 SpringBoard 的 SBControlCenter 系列与
 * CCUI 系列框架承载（SBControlCenterController/Window、CCUIControlCenter* 等），
 * 类名均含驼峰关键词。用 C 串 strstr 匹配，不产生 CFString 字面量。 */
static BOOL JBDuoNameIsControlCenter(const char *name) {
    if (!name) return NO;
    return (strstr(name, "ControlCenter") != NULL) ||
           (strstr(name, "CCUI") != NULL);
}

/* 视图是否处于控制中心层级：沿 superview 链（含自身 window）找特征类名。
 * 覆盖"控制中心使用独立状态栏实例"的情况（其 glyph/container 都在控制中心子树内）。 */
BOOL JBDuoIsControlCenterView(UIView *v) {
    if (!v) return NO;
    UIView *cur = v;
    for (int i = 0; cur && i < 32; i++, cur = cur.superview) {
        const char *cn = class_getName(cur.class);
        if (JBDuoNameIsControlCenter(cn)) return YES;
        UIWindow *w = cur.window;
        if (w && JBDuoNameIsControlCenter(class_getName(w.class))) return YES;
    }
    return NO;
}

/* 当前是否存在可见的控制中心窗口（诊断/备用）。1.0.43#44 起主屏 bar 的生命周期
 * 不再使用本函数：全局窗口检测在控制中心关闭动画/window 残留期间会延迟解除，误拆
 * 主屏 bar，造成"先露原生、过约 1 秒才回 Duo"的闪烁；主屏/控制中心 bar 一律以
 * JBDuoIsControlCenterView(视图链) 精确判定。本函数保留供日志与未来特殊机型兜底。 */
BOOL JBDuoControlCenterVisible(void) {
    @try {
        UIApplication *app = [UIApplication sharedApplication];
        if (!app) return NO;
        CGRect screenBounds = [UIScreen mainScreen].bounds;
        NSArray *windows = app.windows;
        for (NSUInteger i = 0; i < windows.count; i++) {
            UIWindow *w = windows[i];
            if (!w || w.hidden || w.alpha < 0.05) continue;
            BOOL nameHit = JBDuoNameIsControlCenter(class_getName(w.class));
            UIViewController *rvc = w.rootViewController;
            if (!nameHit && rvc) {
                nameHit = JBDuoNameIsControlCenter(class_getName(rvc.class));
            }
            if (!nameHit) continue;
            /* 必须真正在屏幕上呈现：rootView 可见且有尺寸、window frame 与屏幕相交。
             * 避免控制中心关闭后 window 对象残留（hidden=NO、alpha=1 但 rootView 已
             * 移除/无尺寸/移到屏外）被误判为仍在显示，导致 Duo 被永久抑制。 */
            if (rvc && rvc.isViewLoaded) {
                UIView *rv = rvc.view;
                if (rv.hidden || rv.alpha < 0.05) continue;
                if (rv.bounds.size.width <= 1.0 || rv.bounds.size.height <= 1.0) continue;
            }
            CGRect wf = w.frame;
            if (CGRectIsEmpty(wf) || !CGRectIntersectsRect(wf, screenBounds)) continue;
            return YES;
        }
    } @catch (NSException *e) {
        /* 检测异常按"非控制中心"处理，避免误杀主屏 Duo */
    }
    return NO;
}

/* 诊断：打印 container 到 window 的类名链，供真机确认控制中心状态栏真实类名。
 * 仅在新建 bar / 场景状态切换时打一次，不每秒刷屏。 */
static void JBDuoLogViewChain(UIView *v, const char *tag) {
    if (!v || !tag) return;
    char buf[512];
    size_t len = 0;
    UIView *cur = v;
    for (int i = 0; cur && i < 14; i++, cur = cur.superview) {
        const char *cn = class_getName(cur.class);
        if (!cn) cn = "?";
        size_t remain = sizeof(buf) - len;
        if (remain < 2) break;
        int n = snprintf(buf + len, remain, "%s%s", len ? " <- " : "", cn);
        if (n <= 0) break;
        len += (size_t)n;
        if (len >= sizeof(buf) - 1) break;
    }
    JBDuoLog("%s chain=%s win=%s", tag, buf,
             v.window ? class_getName(v.window.class) : "(nil)");
}

/* ------------------------------------------------------------------ */
/* 可点击的 Duo 图像视图：touchesEnded 判定 tap 走 target-action；       */
/* 1.0.45 起 JBDuoBarView 另挂 UITapGestureRecognizer 兜底，双路都进     */
/* duoTapped（内部 0.4s 防抖），避免系统手势吞掉自定义 touches。         */
/* ------------------------------------------------------------------ */
@interface JBDuoTapImageView : UIImageView
@property (nonatomic, weak) id tapTarget;
@property (nonatomic) SEL tapAction;
@property (nonatomic, assign) CGPoint jbStart;
@end

@implementation JBDuoTapImageView

- (void)touchesBegan:(NSSet<UITouch *> *)touches withEvent:(UIEvent *)event {
    [super touchesBegan:touches withEvent:event];
    UITouch *t = touches.anyObject;
    if (t) {
        self.jbStart = [t locationInView:self];
        JBDuoLog("tap touch began");
    }
}

- (void)touchesEnded:(NSSet<UITouch *> *)touches withEvent:(UIEvent *)event {
    [super touchesEnded:touches withEvent:event];
    UITouch *t = touches.anyObject;
    if (!t) return;
    if (!self.tapTarget || !self.tapAction) {
        JBDuoLog("tap touch ended but target/action missing");
        return;
    }
    CGPoint end = [t locationInView:self];
    CGFloat dx = end.x - self.jbStart.x;
    CGFloat dy = end.y - self.jbStart.y;
    if (dx * dx + dy * dy <= 100.0) {
        if ([self.tapTarget respondsToSelector:self.tapAction]) {
            ((void (*)(id, SEL))objc_msgSend)(self.tapTarget, self.tapAction);
        }
    } else {
        JBDuoLog("tap touch moved dx=%.1f dy=%.1f ignored", dx, dy);
    }
}

- (void)touchesCancelled:(NSSet<UITouch *> *)touches withEvent:(UIEvent *)event {
    [super touchesCancelled:touches withEvent:event];
    self.jbStart = CGPointZero;
}

@end

/* ------------------------------------------------------------------ */
/* 单个状态栏容器上的 Duo 聚合视图                                      */
/* ------------------------------------------------------------------ */
@interface JBDuoBarView : NSObject <UIGestureRecognizerDelegate> {
@private
    /* 1.0.43#39 attach 诊断：最近一次 walk 命中的原生 glyph 数与类名摘要 */
    NSUInteger _glyphHitCount;
    char _glyphNames[640];
    size_t _glyphNamesLen;
    /* 控制中心场景临时抑制：YES=控制中心下拉中，已 teardown 恢复原生 glyph 并移除
     * 圆环；退出控制中心后由 tick 检测到 cc=NO 自动 attach 恢复。 */
    BOOL _sceneSuppressed;
    /* 点击 peek：YES=用户点了圆环，当前临时露出原生状态栏，_peekAt 记录进入时间，
     * tick 每秒检查超过 3 秒自动 collapsePeek 换回 Duo。 */
    BOOL _peekNative;
    NSTimeInterval _peekAt;
    /* 1.0.45：touches 与 UITapGestureRecognizer 双路触发时的防抖时间戳 */
    NSTimeInterval _lastTapAt;
    /* 1.0.46：attach 全量挂载节流（已挂载时短时间内重复 layout 回调不重复 walk/重绘） */
    NSTimeInterval _lastFullAttachAt;
    /* 1.0.46：第三方 WiFi glyph 快照捕获节流（避免每秒重复渲染视图层级） */
    NSTimeInterval _lastWifiCaptureAt;
    /* 1.0.48 点击展开动画重做：串行时序单次 timer（Duo 先收拢→再恢复原生；
     * 原生先淡出→再让 Duo 弹出），以及本次 peek 恢复/隐藏的 glyph 列表。
     * glyph 只做 layer opacity 动画（presentation），不改 model。 */
    NSTimer *_peekStepTimer;
    NSMutableArray *_peekGlyphs;
    /* 收回动画进行中标志：glyph 淡出→Duo 弹出的 0.17s 窗口内若再次点击，
     * 走"收回途中重新展开"快速路径，避免状态机错乱/空白闪烁。 */
    BOOL _peekClosing;
    /* 1.0.48 连贯动画：点击展开/收回时的绿色扩散环（CAShapeLayer 矢量描边），
     * 作为"Duo 收起"与"原生 glyph 展开"两段串行之间的视觉桥梁，消除硬切感。
     * 只做 transform.scale + opacity 动画（线宽随缩放轻微变化，配合淡出可接受），
     * 不做 CGPath 插值，规避不同 iOS 版本 path 动画的兼容风险。 */
    CAShapeLayer *_peekRingLayer;
}

@property (nonatomic, strong) JBDuoTapImageView *imageView;
@property (nonatomic, weak) UIView *container;
@property (nonatomic, weak) UIView *anchor;
@property (nonatomic, assign) CGRect unionFrame;
@property (nonatomic, assign) JBDuoPrefs prefs;
@property (nonatomic, assign) JBDuoState lastDrawn;
@property (nonatomic, assign) BOOL enabled;
/* 1.0.45：最近一次命中的系统 WiFi glyph（弱引用，仅诊断/下一轮快照兼容第三方图标） */
@property (nonatomic, weak) UIView *wifiGlyphView;
/* 1.0.46：系统 WiFi glyph 隐藏前的真实渲染快照（第三方图标插件兼容）。
 * 由 walkGlyphsIn 在 hidden=YES 之前捕获，绘制层取其 alpha 作蒙版染色。 */
@property (nonatomic, strong) UIImage *wifiGlyphImage;

- (instancetype)initWithContainer:(UIView *)container;
- (void)installImageView;
- (void)attach;
- (void)layoutImage;
- (void)refreshImage;
- (void)tick;
- (void)restoreGlyphs;
- (void)teardown;
- (NSArray *)filterTopLevelGlyphs:(NSArray *)glyphs;
- (void)playPeekRingOpen;
- (void)playPeekRingClose;

@end

@implementation JBDuoBarView

- (instancetype)initWithContainer:(UIView *)container {
    if ((self = [super init])) {
        _container = container;
        _unionFrame = CGRectNull;
        _prefs = JBDuoDefaultPrefs();
        /* 1.0.48：新 bar 的 lastDrawn 初始化为当前全局状态（含最新 dark），
         * 避免零值 dark=0 与全局 dark=1 比较后首帧画错颜色；attach 末尾还会
         * 再用最新 state refreshImage 一次。 */
        _lastDrawn = JBDuoStateGet();
    }
    return self;
}

- (void)installImageView {
    if (self.imageView) return;
    JBDuoTapImageView *view = [[JBDuoTapImageView alloc] initWithFrame:CGRectZero];
    view.contentMode = UIViewContentModeScaleAspectFit;
    view.backgroundColor = UIColor.clearColor;
    /* 1.0.43#44 恢复点击交互：点圆环临时露出原生状态栏 3 秒（带淡出/淡入动画）。
     * 仅圆环小区域接收触摸，不影响状态栏其他区域的下拉/控制中心/通知手势。 */
    view.userInteractionEnabled = YES;
    view.tapTarget = self;
    view.tapAction = JBDSel("duoTapped");
    view.layer.zPosition = 1000;
    /* 1.0.45：UITapGestureRecognizer 兜底。部分机型/系统手势会吞掉自定义
     * touchesBegan（表现为点圆环无任何反应），gesture 与 touches 双路并存，
     * duoTapped 内用 _lastTapAt 防抖，保证一次点击只触发一次 peek。
     * cancelsTouchesInView=NO 且允许与系统手势同时识别，不影响下拉控制中心。 */
    UITapGestureRecognizer *tap = [[UITapGestureRecognizer alloc] initWithTarget:self action:JBDSel("duoTapped")];
    tap.delegate = self;
    tap.cancelsTouchesInView = NO;
    tap.delaysTouchesBegan = NO;
    tap.delaysTouchesEnded = NO;
    [view addGestureRecognizer:tap];
    self.imageView = view;
}

/* 1.0.45：允许圆环 tap 与状态栏系统手势（下拉控制中心/通知）同时识别，
 * 且不阻止其他手势；只有点在 44pt 圆环上才会进入本 gesture。 */
- (BOOL)gestureRecognizerShouldBegin:(UIGestureRecognizer *)gestureRecognizer {
    return YES;
}

- (BOOL)gestureRecognizer:(UIGestureRecognizer *)gestureRecognizer
shouldRecognizeSimultaneouslyWithGestureRecognizer:(UIGestureRecognizer *)otherGestureRecognizer {
    return YES;
}

/* 从 anchor 沿 superview 链找最近的含 "StatusBar" 的容器（通常是
 * STUIStatusBarForegroundView / _UIStatusBar 等直接承载 glyph 的视图）。 */
- (UIView *)findStatusBarContainer:(UIView *)anchor {
    if (!anchor) return nil;
    /* 1.0.43#39 真机修复（15pm iOS17.1 ST 体系，现象：开 Duo 后原生信号/WiFi/电池
     * 不消失、与圆环重复，圆环偏右套在电池上）：anchor 本身常是
     * STUIStatusBarStaticBatteryView / STUIStatusBarBatteryView /
     * STUIStatusBarWifiSignalView / STUIStatusBarCellularSignalView 等 glyph，
     * 类名前缀就含 "STUIStatusBar"；旧实现“从 anchor 起第一个类名含 StatusBar
     * 即返回”会把 glyph 自身误当成状态栏容器，导致 imageView 被加进电池视图内部、
     * walk 只遍历电池子树（信号/WiFi 原生图标隐藏不到）、unionFrame 只剩电池框
     * （圆环中心偏到电池上）。改为：优先取沿 superview 链最近的、响应 currentData
     * 的状态栏根（STUIStatusBar，与 JBTweak.m JBDuoDataBarOf 同判据，其下承载全部
     * glyph）；找不到则取链上最顶层的 StatusBar 祖先（兼容旧 _UIStatusBar /
     * UIStatusBar 体系），而不是第一个命中的 glyph。 */
    UIView *dataBar = nil;
    UIView *topBar = nil;
    UIView *v = anchor;
    for (int i = 0; v && i < 24; i++, v = v.superview) {
        const char *name = class_getName(v.class);
        if (name && strstr(name, "StatusBar")) {
            topBar = v; /* 持续覆盖，保留最顶层（状态栏根/其外层容器） */
            if (!dataBar && [v respondsToSelector:JBDSel("currentData")]) {
                dataBar = v; /* 最近的 currentData 响应者，通常即 STUIStatusBar */
            }
        }
    }
    return dataBar ? dataBar : topBar;
}

/* 1.0.46 第三方 WiFi 图标兼容：在系统 WiFi glyph 被 Duo 隐藏【之前】捕获其真实
 * 渲染快照。无论第三方插件是替换 UIImageView.image、layer.contents、自定义
 * drawRect 还是加子视图，drawViewHierarchyInRect 都能拍到最终外观；绘制层再取
 * 其 alpha 作蒙版、按 Duo 主题色染色，形状跟随第三方、颜色跟随自适应/VPN。
 * 只在 glyph 仍可见时捕获（首次 attach 状态栏已就绪，第三方图标此时已是替换后
 * 样式）；被 Duo 隐藏后无法直接渲染，保留首次快照。2s 节流，失败保留旧图。 */
- (void)captureWifiGlyph:(UIView *)glyph cls:(const char *)cn {
    if (!glyph) return;
    if (glyph.hidden || glyph.alpha < 0.1) return;
    NSTimeInterval now = [NSDate timeIntervalSinceReferenceDate];
    /* 1.0.47：无论是否已有快照都 2s 节流——坏快照被有效性校验拒绝后，也不会在
     * 每次 walk 时重复 drawViewHierarchyInRect / 刷日志。 */
    if (now - self->_lastWifiCaptureAt < 2.0) return;
    self->_lastWifiCaptureAt = now;

    UIImage *snapshot = nil;
    @try {
        CGRect b = glyph.bounds;
        if (b.size.width > 1.0 && b.size.height > 1.0) {
            /* opaque=NO 保留透明背景，alpha 通道即图标形状；scale=0 用主屏 scale 高清渲染 */
            UIGraphicsBeginImageContextWithOptions(b.size, NO, 0.0);
            CGContextRef ctx = UIGraphicsGetCurrentContext();
            if (ctx) {
                BOOL ok = [glyph drawViewHierarchyInRect:b afterScreenUpdates:NO];
                if (!ok) [glyph.layer renderInContext:ctx];
                snapshot = UIGraphicsGetImageFromCurrentImageContext();
            }
            UIGraphicsEndImageContext();
        }
    } @catch (NSException *e) {
        JBDuoLog("duo wifi capture exception: %s", e.name.UTF8String ?: "?");
        snapshot = nil;
    }
    if (!snapshot || !snapshot.CGImage) {
        JBDuoLog("duo wifi snapshot empty cls=%s (fallback vector)", cn ? cn : "?");
        return;
    }

    CGImageRef newRef = snapshot.CGImage;

    /* 1.0.47 有效性校验：无 alpha / 几乎全不透明（第三方不透明方形图标、黑底块、
     * 误捕到不透明容器）的快照不采用，保留已有有效旧图；首次即坏则保持 nil，
     * 绘制层 JBDuoWifiSnapshotValid 还会二次拦截并回退内置矢量，杜绝实心黑块。 */
    double capOp = 0.0, capTr = 0.0;
    int capAi = 0;
    if (!JBDuoWifiSnapshotValid(newRef, &capOp, &capTr, &capAi)) {
        static int s_wifiOpaqueLogged = 0;
        if (s_wifiOpaqueLogged < 10) {
            s_wifiOpaqueLogged++;
            JBDuoLog("duo wifi snapshot opaque-block cls=%s %lux%lu ai=%d op=%.2f tr=%.2f (fallback vector)",
                     cn ? cn : "?",
                     (unsigned long)CGImageGetWidth(newRef),
                     (unsigned long)CGImageGetHeight(newRef),
                     capAi, capOp, capTr);
        }
        return;
    }

    CGImageRef oldRef = self.wifiGlyphImage.CGImage;
    BOOL changed = (newRef != oldRef) ||
                   (CGImageGetWidth(newRef) != CGImageGetWidth(oldRef)) ||
                   (CGImageGetHeight(newRef) != CGImageGetHeight(oldRef));
    self.wifiGlyphImage = snapshot;
    if (changed) {
        static int s_wifiCapLogged = 0;
        if (s_wifiCapLogged < 12) {
            s_wifiCapLogged++;
            JBDuoLog("duo wifi snapshot cls=%s %lux%lu alpha=%d",
                     cn ? cn : "?",
                     (unsigned long)CGImageGetWidth(newRef),
                     (unsigned long)CGImageGetHeight(newRef),
                     (CGImageGetAlphaInfo(newRef) != kCGImageAlphaNone) ? 1 : 0);
        }
        /* 快照更新后立即重绘（refreshImage 只生成 Duo 位图，不触碰系统视图树，
         * 与正在进行的 walk 遍历互不干扰）。 */
        [self refreshImage];
    }
}

/* 递归遍历 container 子树：收集所有 glyph 在 container 坐标系的联合 frame，
 * 并在 hide=YES 时用 UIView.hidden 隐藏（首次记录原始 hidden，供精确恢复）。 */
- (void)walkGlyphsIn:(UIView *)root container:(UIView *)container hide:(BOOL)hide {
    if (!root) return;
    /* 1.0.46：飞行模式/制式切换会触发 STUIStatusBar item 增删重建。先 copy 快照
     * （retain 遍历期间的子视图，防枚举期释放野指针），再对【每个 sub 单独 @try】，
     * 单个视图异常不影响其余 glyph 与递归。@try 挡不住 EXC_BAD_ACCESS，故另有
     * 飞行模式静默窗口（tick/attach 跳过 walk）从源头避开重建竞态。 */
    NSArray *subs = nil;
    @try { subs = [root.subviews copy]; }
    @catch (NSException *e) {
        JBDuoLog("duo walk subviews copy exception: %s", e.name.UTF8String ?: "?");
        return;
    }
    for (UIView *sub in subs) {
        @try {
            if (!sub) continue;
            if (JBDuoIsGlyphClass(sub.class)) {
                /* 1.0.43#39 诊断：累计命中数与类名摘要（attach 时打一条） */
                self->_glyphHitCount++;
                const char *cn = class_getName(sub.class);
                if (cn && self->_glyphNamesLen < sizeof(self->_glyphNames) - 1) {
                    size_t cap = sizeof(self->_glyphNames);
                    int n = snprintf(self->_glyphNames + self->_glyphNamesLen,
                                     cap - self->_glyphNamesLen,
                                     "%s%s", self->_glyphNamesLen ? "," : "", cn);
                    if (n > 0) {
                        size_t add = (size_t)n;
                        size_t room = cap - 1 - self->_glyphNamesLen;
                        if (add > room) add = room;
                        self->_glyphNamesLen += add;
                        self->_glyphNames[self->_glyphNamesLen] = '\0';
                    }
                }
                /* 1.0.45 WiFi 第三方图标兼容诊断 + 1.0.46 快照捕获（必须在下方
                 * sub.hidden=YES 之前；captureWifiGlyph 内部判可见性/节流）。 */
                if (cn && (strstr(cn, "Wifi") || strstr(cn, "WiFi"))) {
                    if (!self.wifiGlyphView) self.wifiGlyphView = sub;
                    static int s_wifiGlyphLogged = 0;
                    if (!s_wifiGlyphLogged) {
                        s_wifiGlyphLogged = 1;
                        BOOL hasImage = [sub isKindOfClass:UIImageView.class]
                                        && ((UIImageView *)sub).image != nil;
                        id contents = nil;
                        @try { contents = sub.layer.contents; }
                        @catch (__unused NSException *e) { contents = nil; }
                        JBDuoLog("duo wifi glyph cls=%s image=%d contents=%d",
                                 cn, hasImage ? 1 : 0, contents ? 1 : 0);
                    }
                    [self captureWifiGlyph:sub cls:cn];
                }
                CGRect frame = [container convertRect:sub.bounds fromView:sub];
                if (CGRectIsNull(self.unionFrame)) self.unionFrame = frame;
                else self.unionFrame = CGRectUnion(self.unionFrame, frame);
                if (hide) {
                    /* 只在第一次隐藏时记录系统原始 hidden（可能本来就是 YES，
                     * 如 WiFi 关闭时的 WiFi 视图）；每秒重复 walk 不覆盖，保证恢复值
                     * 始终是 Duo 介入前的真实状态。 */
                    NSNumber *orig = objc_getAssociatedObject(sub, &JBDuoHiddenKey);
                    if (!orig) {
                        objc_setAssociatedObject(sub, &JBDuoHiddenKey,
                            @(sub.hidden), OBJC_ASSOCIATION_RETAIN_NONATOMIC);
                    }
                    sub.hidden = YES;
                }
            }
            [self walkGlyphsIn:sub container:container hide:hide];
        } @catch (NSException *e) {
            JBDuoLog("duo walk glyph exception cls=%s: %s",
                     class_getName(sub.class) ? class_getName(sub.class) : "?",
                     e.name.UTF8String ?: "?");
        }
    }
}

- (void)restoreGlyphs {
    if (!self.container) return;
    [self restoreWalkIn:self.container];
    /* 恢复后请求状态栏重新布局，让系统按最新数据重配 glyph（保险，幂等）。 */
    [self.container setNeedsLayout];
    UIView *v = self.container;
    for (int i = 0; v && i < 12; i++, v = v.superview) {
        if ([v respondsToSelector:JBDSel("currentData")]) {
            [v setNeedsLayout];
            break;
        }
    }
}

- (void)restoreWalkIn:(UIView *)root {
    if (!root) return;
    /* 1.0.46：快照 + 单视图 @try，与 walkGlyphsIn 同理，防飞行模式切换重建期
     * 枚举变异 / 单个视图异常中断整棵恢复。 */
    NSArray *subs = nil;
    @try { subs = [root.subviews copy]; }
    @catch (NSException *e) {
        JBDuoLog("duo restore subviews copy exception: %s", e.name.UTF8String ?: "?");
        return;
    }
    for (UIView *sub in subs) {
        @try {
            if (!sub) continue;
            NSNumber *orig = objc_getAssociatedObject(sub, &JBDuoHiddenKey);
            if (orig) {
                /* 精确还原到 Duo 介入前的 hidden，而不是 sub.hidden（Duo 运行期间
                 * 系统可能已改写它），也不是无条件 NO（会把系统本就隐藏的 glyph 显示出来）。 */
                sub.hidden = orig.boolValue;
                /* 同时清掉旧版（1.0.43#34 及以前）layer.hidden 方案可能残留的图层隐藏，
                 * 避免覆盖安装后未 respring 的极端情况下恢复仍空白。 */
                sub.layer.hidden = NO;
                objc_setAssociatedObject(sub, &JBDuoHiddenKey, nil,
                                        OBJC_ASSOCIATION_RETAIN_NONATOMIC);
            }
            [self restoreWalkIn:sub];
        } @catch (NSException *e) {
            JBDuoLog("duo restore walk exception cls=%s: %s",
                     class_getName(sub.class) ? class_getName(sub.class) : "?",
                     e.name.UTF8String ?: "?");
        }
    }
}

/* ------------------------------------------------------------------ */
/* 点击 peek：临时恢复原生状态栏 3 秒 + 淡出/淡入动画                    */
/* ------------------------------------------------------------------ */

/* UIKit hit-test 要求 window→imageView 路径上所有视图 userInteractionEnabled=YES，
 * 否则圆环收不到触摸。状态栏某层容器可能默认 NO（纯展示），临时打开并把原值存入
 * 关联对象，teardown 时恢复，避免污染系统视图状态。 */
- (void)ensureTouchableChain {
    UIView *v = self.container;
    int patched = 0;
    while (v) {
        if (!v.userInteractionEnabled) {
            if (!objc_getAssociatedObject(v, &JBDuoTouchOrigKey)) {
                objc_setAssociatedObject(v, &JBDuoTouchOrigKey, @(NO),
                                        OBJC_ASSOCIATION_RETAIN_NONATOMIC);
            }
            v.userInteractionEnabled = YES;
            patched++;
        }
        v = v.superview;
    }
    if (patched > 0) JBDuoLog("touch chain patched %d ancestor(s) enabled=YES", patched);
}

- (void)restoreTouchChain {
    UIView *v = self.container;
    while (v) {
        NSNumber *orig = objc_getAssociatedObject(v, &JBDuoTouchOrigKey);
        if (orig) {
            v.userInteractionEnabled = orig.boolValue;
            objc_setAssociatedObject(v, &JBDuoTouchOrigKey, nil,
                                    OBJC_ASSOCIATION_RETAIN_NONATOMIC);
        }
        v = v.superview;
    }
}

/* 进入 peek 第一步：Duo 圆图轻微收缩并淡出（scale 1→0.72 + opacity 1→0，0.20s EaseIn），
 * forwards 保持终态透明；等完全透明后由 jbPeekOpenStep2 再恢复原生 glyph 并展开。
 * 严格串行：Duo 先消失、原生 glyph 后出现，任何时刻都不会两套内容半透明叠加（旧版
 * 0.28s 内 Duo 缩放淡出与原生硬切同时发生，交叉期叠成"散点+残弧"碎裂帧；1.0.47 首版
 * 又因 Duo 缩到 0.35 且原生在最终位置直接淡入而显得像硬切）。扩散环 playPeekRingOpen
 * 在同一时刻启动，填补"Duo 消失→原生展开"之间的视觉空档，形成连续的"环扩散打开"。
 * model 的 opacity/transform 始终为 1/identity，仅动画 presentation，无需 completion block。 */
- (void)playPeekOutAnimation {
    if (!self.imageView) return;
    CALayer *layer = self.imageView.layer;
    [layer removeAnimationForKey:@"jbPeekInFade"];
    [layer removeAnimationForKey:@"jbPeekInScale"];
    CABasicAnimation *fade = [CABasicAnimation animationWithKeyPath:@"opacity"];
    fade.fromValue = @1;
    fade.toValue = @0;
    fade.duration = 0.20;
    fade.timingFunction = [CAMediaTimingFunction functionWithName:kCAMediaTimingFunctionEaseIn];
    fade.fillMode = kCAFillModeForwards;
    fade.removedOnCompletion = NO;
    CABasicAnimation *scale = [CABasicAnimation animationWithKeyPath:@"transform.scale"];
    scale.fromValue = @1;
    scale.toValue = @0.72;
    scale.duration = 0.20;
    scale.timingFunction = [CAMediaTimingFunction functionWithName:kCAMediaTimingFunctionEaseIn];
    scale.fillMode = kCAFillModeForwards;
    scale.removedOnCompletion = NO;
    [layer addAnimation:fade forKey:@"jbPeekOutFade"];
    [layer addAnimation:scale forKey:@"jbPeekOutScale"];
}

/* 退出 peek 第二步：清掉收缩保持态，Duo 从中心 0.72 弹性弹出（关键帧过冲
 * 1.10→0.97→1.0，分段曲线：加速冲出→减速回落→回正）并淡入。动画结束即移除，
 * presentation 回到 model 值（opacity=1、scale=1），无跳变、无需回调。 */
- (void)playPeekInAnimation {
    if (!self.imageView) return;
    CALayer *layer = self.imageView.layer;
    [layer removeAllAnimations];
    CABasicAnimation *fade = [CABasicAnimation animationWithKeyPath:@"opacity"];
    fade.fromValue = @0;
    fade.toValue = @1;
    fade.duration = 0.26;
    fade.timingFunction = [CAMediaTimingFunction functionWithName:kCAMediaTimingFunctionEaseOut];
    CAKeyframeAnimation *scale = [CAKeyframeAnimation animationWithKeyPath:@"transform.scale"];
    scale.values = @[@0.72, @1.10, @0.97, @1.0];
    scale.keyTimes = @[@0.0, @0.55, @0.80, @1.0];
    scale.duration = 0.36;
    scale.timingFunctions = @[
        [CAMediaTimingFunction functionWithName:kCAMediaTimingFunctionEaseIn],
        [CAMediaTimingFunction functionWithName:kCAMediaTimingFunctionEaseOut],
        [CAMediaTimingFunction functionWithName:kCAMediaTimingFunctionEaseOut]
    ];
    [layer addAnimation:fade forKey:@"jbPeekInFade"];
    [layer addAnimation:scale forKey:@"jbPeekInScale"];
}

/* ------------------------------------------------------------------ */
/* 1.0.48 连贯动画：绿色扩散环（Duo 收起 ↔ 原生展开之间的视觉桥梁）      */
/* ------------------------------------------------------------------ */

/* 扩散环中心：与 Duo 环中心一致（imageView.center 为 container 坐标，
 * 与 unionFrame 中心重合）；imageView 缺失时退回 unionFrame 中心。 */
- (CGPoint)peekRingCenter {
    if (self.imageView) return self.imageView.center;
    if (!CGRectIsNull(self.unionFrame) && self.unionFrame.size.width > 0.0)
        return CGPointMake(CGRectGetMidX(self.unionFrame), CGRectGetMidY(self.unionFrame));
    return CGPointMake(0.0, 0.0);
}

/* 扩散环起始半径 = Duo 环半径（diameter/2，diameter 已按 prefs.scale clamp 24~72）。 */
- (CGFloat)peekRingR0 {
    CGFloat d = 44.0 * (CGFloat)self.prefs.scale;
    if (!(d > 0.0) || !isfinite((double)d)) d = 44.0;
    if (d < 24.0) d = 24.0;
    if (d > 72.0) d = 72.0;
    return d / 2.0;
}

/* 扩散环终态半径 = 覆盖原生 glyph 簇外接圆 + 12pt 余量，clamp 32~140 防异常值。 */
- (CGFloat)peekRingR1 {
    CGFloat r = 0.0;
    if (!CGRectIsNull(self.unionFrame) && self.unionFrame.size.width > 0.0)
        r = MAX(self.unionFrame.size.width, self.unionFrame.size.height) / 2.0 + 12.0;
    if (!(r > 0.0) || !isfinite((double)r)) r = 64.0;
    if (r < 32.0) r = 32.0;
    if (r > 140.0) r = 140.0;
    return r;
}

- (CAShapeLayer *)peekRingLayerEnsure {
    if (_peekRingLayer) return _peekRingLayer;
    CAShapeLayer *ring = [CAShapeLayer layer];
    ring.fillColor = [UIColor clearColor].CGColor;
    ring.strokeColor = [UIColor colorWithRed:0.20 green:0.78 blue:0.35 alpha:1.0].CGColor; /* #34C759 系统绿，与 Duo 环同色 */
    ring.lineWidth = 2.5;
    ring.zPosition = 999; /* 低于 Duo imageView(1000)，高于普通 glyph */
    ring.hidden = YES;
    _peekRingLayer = ring;
    return ring;
}

/* 展开扩散环：从 Duo 环半径放大到覆盖 glyph 簇并淡出（0.34s EaseOut）。
 * model 固定为终态 r1 圆、opacity=0；动画用 Backwards 显示 from，结束移除后回 model 隐藏，
 * 因此无需 completion block。缩放围绕 layer 中心（=Duo 环中心），lineWidth 随缩放轻微变化，
 * 配合整体淡出不可察觉。 */
- (void)playPeekRingOpen {
    UIView *container = self.container;
    if (!container) return;
    CAShapeLayer *ring = [self peekRingLayerEnsure];
    if (ring.superlayer != container.layer) {
        [ring removeFromSuperlayer];
        [container.layer addSublayer:ring];
    }
    CGPoint c = [self peekRingCenter];
    CGFloat r0 = [self peekRingR0], r1 = [self peekRingR1];
    ring.hidden = NO;
    ring.opacity = 0.0;
    ring.transform = CATransform3DIdentity;
    ring.frame = CGRectMake(c.x - r1, c.y - r1, r1 * 2.0, r1 * 2.0);
    CGPathRef path = CGPathCreateWithEllipseInRect(CGRectMake(0.0, 0.0, r1 * 2.0, r1 * 2.0), NULL);
    ring.path = path;
    CGPathRelease(path);
    [ring removeAnimationForKey:@"jbPeekRingScale"];
    [ring removeAnimationForKey:@"jbPeekRingFade"];
    CABasicAnimation *scale = [CABasicAnimation animationWithKeyPath:@"transform.scale"];
    scale.fromValue = @(r0 / r1);
    scale.toValue = @1.0;
    scale.duration = 0.34;
    scale.timingFunction = [CAMediaTimingFunction functionWithName:kCAMediaTimingFunctionEaseOut];
    scale.fillMode = kCAFillModeBackwards;
    scale.removedOnCompletion = YES;
    CABasicAnimation *fade = [CABasicAnimation animationWithKeyPath:@"opacity"];
    fade.fromValue = @0.85;
    fade.toValue = @0.0;
    fade.duration = 0.34;
    fade.timingFunction = [CAMediaTimingFunction functionWithName:kCAMediaTimingFunctionEaseOut];
    fade.fillMode = kCAFillModeBackwards;
    fade.removedOnCompletion = YES;
    [ring addAnimation:scale forKey:@"jbPeekRingScale"];
    [ring addAnimation:fade forKey:@"jbPeekRingFade"];
}

/* 收回收缩环：从覆盖 glyph 簇缩回 Duo 环半径并淡出（0.22s EaseIn）。 */
- (void)playPeekRingClose {
    UIView *container = self.container;
    if (!container || !_peekRingLayer) return;
    CAShapeLayer *ring = _peekRingLayer;
    if (ring.superlayer != container.layer) return;
    CGPoint c = [self peekRingCenter];
    CGFloat r0 = [self peekRingR0], r1 = [self peekRingR1];
    ring.hidden = NO;
    ring.opacity = 0.0;
    ring.transform = CATransform3DIdentity;
    ring.frame = CGRectMake(c.x - r1, c.y - r1, r1 * 2.0, r1 * 2.0);
    CGPathRef path = CGPathCreateWithEllipseInRect(CGRectMake(0.0, 0.0, r1 * 2.0, r1 * 2.0), NULL);
    ring.path = path;
    CGPathRelease(path);
    [ring removeAnimationForKey:@"jbPeekRingScale"];
    [ring removeAnimationForKey:@"jbPeekRingFade"];
    CABasicAnimation *scale = [CABasicAnimation animationWithKeyPath:@"transform.scale"];
    scale.fromValue = @1.0;
    scale.toValue = @(r0 / r1);
    scale.duration = 0.22;
    scale.timingFunction = [CAMediaTimingFunction functionWithName:kCAMediaTimingFunctionEaseIn];
    scale.fillMode = kCAFillModeBackwards;
    scale.removedOnCompletion = YES;
    CABasicAnimation *fade = [CABasicAnimation animationWithKeyPath:@"opacity"];
    fade.fromValue = @0.85;
    fade.toValue = @0.0;
    fade.duration = 0.22;
    fade.timingFunction = [CAMediaTimingFunction functionWithName:kCAMediaTimingFunctionEaseIn];
    fade.fillMode = kCAFillModeBackwards;
    fade.removedOnCompletion = YES;
    [ring addAnimation:scale forKey:@"jbPeekRingScale"];
    [ring addAnimation:fade forKey:@"jbPeekRingFade"];
}

/* 从 collectRestoredGlyphsIn 收集到的"所有命中 glyph（含电池填充/信号条等内部零件）"
 * 中过滤出【最外层 glyph】：若某 glyph 的祖先链上也有命中 glyph，则它是内部零件，
 * 跳过。只对最外层图标做整体动画，内部零件跟随父视图一起动，避免旧版"每个零件各自
 * 飞散"的碎裂感。返回新数组（不修改入参）。 */
- (NSArray *)filterTopLevelGlyphs:(NSArray *)glyphs {
    if (glyphs.count <= 1) return glyphs;
    NSMutableSet *hitSet = [NSMutableSet setWithCapacity:glyphs.count];
    for (UIView *g in glyphs) [hitSet addObject:g];
    NSMutableArray *top = [NSMutableArray arrayWithCapacity:glyphs.count];
    for (UIView *g in glyphs) {
        UIView *p = g.superview;
        BOOL hasHitAncestor = NO;
        while (p) {
            if ([hitSet containsObject:p]) { hasHitAncestor = YES; break; }
            p = p.superview;
        }
        if (!hasHitAncestor) [top addObject:g];
    }
    return top;
}

/* 点击圆环：在「显示 Duo」与「临时恢复原生状态栏」之间切换；peek 中再点立即收回。 */
- (void)duoTapped {
    if (!self.enabled || !self.imageView) return;
    /* 1.0.45：touchesEnded 与 UITapGestureRecognizer 会对同一次物理点击各回调一次，
     * 必须在最前面防抖，否则第二次调用会因 _peekNative=YES 走 collapsePeek，表现为
     * "点了没反应/闪一下"。0.4s 内的重复回调直接忽略；用户主动再点关闭间隔远大于此。 */
    NSTimeInterval now = [NSDate timeIntervalSinceReferenceDate];
    if (self->_lastTapAt > 0.0 && now - self->_lastTapAt < 0.4) {
        JBDuoLog("tap peek duplicate ignored dt=%.3f", now - self->_lastTapAt);
        return;
    }
    self->_lastTapAt = now;
    /* 1.0.48 粉圆诊断：统计触摸链上的 UIControl 数量（排查系统状态栏控件点击高亮）。
     * 若日志为 0 但录屏仍有粉色扩散圆，基本可判定是 iOS 录屏"显示触摸操作"涟漪，
     * 而非本插件绘制或 App 层控件高亮。 */
    NSUInteger ctrlCount = 0;
    UIView *cv = self.container;
    for (int ci = 0; cv && ci < 16; ci++, cv = cv.superview) {
        if ([cv isKindOfClass:[UIControl class]]) ctrlCount++;
    }
    JBDuoLog("tap peek touch chain controls=%lu", (unsigned long)ctrlCount);
    if (self->_peekNative) {
        [self collapsePeek];
        return;
    }
    /* 收回动画进行中（glyph 正在淡出、Duo 尚未弹出）又点击：取消收回，让 glyph
     * 立即重新淡入、Duo 保持收缩隐藏，重置 3s 计时，避免空白/跳变。 */
    if (self->_peekClosing) {
        [self cancelPeekStepTimer];
        self->_peekClosing = NO;
        self->_peekNative = YES;
        self->_peekAt = now;
        /* 收回途中重开：Duo 可能正在弹性弹出，先撤掉弹出动画重新收起，扩散环重新扩散，
         * glyph 撤掉收拢动画重新展开，保证快速连点也走同一套串行时序。 */
        [self playPeekOutAnimation];
        [self playPeekRingOpen];
        [self animateGlyphsIn:self->_peekGlyphs];
        JBDuoLog("tap peek re-open during close glyphs=%lu",
                 (unsigned long)self->_peekGlyphs.count);
        return;
    }
    self->_peekNative = YES;
    self->_peekAt = now;
    /* 1.0.48 连贯动画：先让 Duo 收缩淡出（0.20s），同一时刻扩散环从环边扩散填补空档；
     * 0.20s 后由 jbPeekOpenStep2 恢复原生 glyph 并整体缩放淡入，杜绝两套图标交叉叠加。
     * 先取消可能残留的串行 timer（快速连点）。 */
    [self cancelPeekStepTimer];
    [self playPeekOutAnimation];
    [self playPeekRingOpen];
    self->_peekStepTimer = [NSTimer scheduledTimerWithTimeInterval:0.20
                                                            target:self
                                                          selector:JBDSel("jbPeekOpenStep2")
                                                          userInfo:nil
                                                           repeats:NO];
    JBDuoLog("tap peek open container=%s",
             self.container ? class_getName(self.container.class) : "(nil)");
}

- (void)collapsePeek {
    if (!self->_peekNative) return;
    self->_peekNative = NO;
    self->_peekAt = 0.0;
    if (!self.enabled || !self.container || !self.imageView) {
        [self cancelPeekStepTimer];
        self->_peekGlyphs = nil;
        /* 异常中止：停掉扩散环并隐藏，避免 container/imageView 缺失时残留 */
        if (_peekRingLayer) {
            [_peekRingLayer removeAllAnimations];
            _peekRingLayer.hidden = YES;
        }
        return;
    }
    /* 1.0.48 连贯动画：先让原生 glyph 整体收拢淡出（0.18s），同一时刻收缩环向环心收回；
     * 0.18s 后在 jbPeekCloseStep2 里隐藏 glyph 并让 Duo 弹性弹出，避免"原生隐藏"与
     * "Duo 淡入"同时发生造成散点/残弧叠加。 */
    [self cancelPeekStepTimer];
    NSUInteger glyphCount = self->_peekGlyphs.count;
    /* 无论是否有 glyph 可收拢都启动收缩环：极快连点（展开 step2 尚未执行、glyphCount=0）
     * 时也能把正在扩散的环收回来，避免残留。 */
    [self playPeekRingClose];
    if (glyphCount > 0) {
        self->_peekClosing = YES;
        [self animateGlyphsOut:self->_peekGlyphs];
        self->_peekStepTimer = [NSTimer scheduledTimerWithTimeInterval:0.18
                                                                target:self
                                                              selector:JBDSel("jbPeekCloseStep2")
                                                              userInfo:nil
                                                               repeats:NO];
    } else {
        /* 展开第二步尚未执行（极快连点）或未收集到 glyph：直接收尾 */
        [self jbPeekCloseStep2];
    }
    JBDuoLog("tap peek close glyphs=%lu", (unsigned long)glyphCount);
}

- (void)cancelPeekStepTimer {
    if (self->_peekStepTimer) {
        [self->_peekStepTimer invalidate];
        self->_peekStepTimer = nil;
    }
}

/* 收集"被 Duo 隐藏过、本次需要恢复"的 glyph（带 JBDuoHiddenKey 关联），
 * 排除系统本就隐藏的 glyph（如关闭的 WiFi），避免淡入时错误显示。 */
- (void)collectRestoredGlyphsIn:(UIView *)root into:(NSMutableArray *)out {
    if (!root || !out) return;
    NSArray *subs = nil;
    @try { subs = [root.subviews copy]; }
    @catch (__unused NSException *e) { return; }
    for (UIView *sub in subs) {
        @try {
            if (!sub) continue;
            if (JBDuoIsGlyphClass(sub.class) &&
                objc_getAssociatedObject(sub, &JBDuoHiddenKey) != nil) {
                [out addObject:sub];
            }
            [self collectRestoredGlyphsIn:sub into:out];
        } @catch (__unused NSException *e) {
            /* 单个视图异常不影响其余收集 */
        }
    }
}

/* 展开第二步（Duo 已收缩透明后）：恢复原生 glyph 并整体淡入。 */
- (void)jbPeekOpenStep2 {
    self->_peekStepTimer = nil;
    /* timer 触发时若已被收回/teardown，放弃本次恢复，避免与 close 竞争 */
    if (!self->_peekNative || !self.enabled || !self.container) return;
    NSMutableArray *glyphs = [NSMutableArray array];
    [self collectRestoredGlyphsIn:self.container into:glyphs];
    /* 只对最外层图标做整体缩放淡入；内部零件（电池填充/信号条等）随父视图一起动，
     * 避免每个零件各自做动画导致旧版"散点乱飞"的碎裂感。restoreGlyphs 仍恢复全部。 */
    NSArray *top = [self filterTopLevelGlyphs:glyphs];
    self->_peekGlyphs = [top mutableCopy];
    [self restoreGlyphs];
    [self animateGlyphsIn:top];
    JBDuoLog("tap peek open step2 glyphs=%lu top=%lu",
             (unsigned long)glyphs.count, (unsigned long)top.count);
}

/* 原生顶层 glyph 展开：opacity 0→1（0.24s）+ scale 0.88→1（0.28s，EaseOut），
 * 只动 layer presentation、不改 model；从透明+略小开始可掩盖系统恢复 hidden 后首帧
 * 布局未稳（信号变点阵/电池残弧），缩放则给"从环里展开"的连续动势。内部零件不单独
 * 动画（已在 jbPeekOpenStep2 过滤为顶层），随父视图整体运动，避免碎裂。 */
- (void)animateGlyphsIn:(NSArray *)glyphs {
    for (UIView *g in glyphs) {
        @try {
            CALayer *layer = g.layer;
            [layer removeAnimationForKey:@"jbPeekGlyphFade"];
            [layer removeAnimationForKey:@"jbPeekGlyphScale"];
            CABasicAnimation *fade = [CABasicAnimation animationWithKeyPath:@"opacity"];
            fade.fromValue = @0;
            fade.toValue = @1;
            fade.duration = 0.24;
            fade.timingFunction = [CAMediaTimingFunction functionWithName:kCAMediaTimingFunctionEaseOut];
            fade.fillMode = kCAFillModeBackwards;
            fade.removedOnCompletion = YES;
            [layer addAnimation:fade forKey:@"jbPeekGlyphFade"];
            CABasicAnimation *scale = [CABasicAnimation animationWithKeyPath:@"transform.scale"];
            scale.fromValue = @0.88;
            scale.toValue = @1.0;
            scale.duration = 0.28;
            scale.timingFunction = [CAMediaTimingFunction functionWithName:kCAMediaTimingFunctionEaseOut];
            scale.fillMode = kCAFillModeBackwards;
            scale.removedOnCompletion = YES;
            [layer addAnimation:scale forKey:@"jbPeekGlyphScale"];
        } @catch (__unused NSException *e) {
            /* 单个 glyph 动画失败不影响其余 */
        }
    }
}

/* 原生顶层 glyph 收拢：opacity 1→0（0.18s）+ scale 1→0.88（0.18s，EaseIn），
 * forwards 保持终态透明/缩小，直到 jbPeekCloseStep2 真正 hidden=YES 后再移除动画。 */
- (void)animateGlyphsOut:(NSArray *)glyphs {
    for (UIView *g in glyphs) {
        @try {
            CALayer *layer = g.layer;
            [layer removeAnimationForKey:@"jbPeekGlyphFade"];
            [layer removeAnimationForKey:@"jbPeekGlyphScale"];
            CABasicAnimation *fade = [CABasicAnimation animationWithKeyPath:@"opacity"];
            fade.fromValue = @1;
            fade.toValue = @0;
            fade.duration = 0.18;
            fade.timingFunction = [CAMediaTimingFunction functionWithName:kCAMediaTimingFunctionEaseIn];
            fade.fillMode = kCAFillModeForwards;
            fade.removedOnCompletion = NO;
            [layer addAnimation:fade forKey:@"jbPeekGlyphFade"];
            CABasicAnimation *scale = [CABasicAnimation animationWithKeyPath:@"transform.scale"];
            scale.fromValue = @1;
            scale.toValue = @0.88;
            scale.duration = 0.18;
            scale.timingFunction = [CAMediaTimingFunction functionWithName:kCAMediaTimingFunctionEaseIn];
            scale.fillMode = kCAFillModeForwards;
            scale.removedOnCompletion = NO;
            [layer addAnimation:scale forKey:@"jbPeekGlyphScale"];
        } @catch (__unused NSException *e) {
            /* ignore */
        }
    }
}

/* 收回第二步（原生已淡出）：先重新隐藏 glyph（hidden=YES 后再移除动画，避免移除
 * 动画瞬间 presentation 回 model=1 闪一帧），再让 Duo 弹性弹出。 */
- (void)jbPeekCloseStep2 {
    self->_peekStepTimer = nil;
    self->_peekClosing = NO;
    if (!self.enabled || !self.container || !self.imageView) {
        self->_peekGlyphs = nil;
        return;
    }
    self.unionFrame = CGRectNull;
    [self walkGlyphsIn:self.container container:self.container hide:YES];
    /* 先 hidden=YES（上面 walk 已做）再移除动画，避免移除瞬间 presentation 回 model=1 闪帧；
     * fade/scale 两个 key 都要移除。扩散环不在这里强拆，让 0.22s 收缩动画自然结束
     * （model opacity=0，结束即隐藏），避免打断收尾的连贯感。 */
    for (UIView *g in self->_peekGlyphs) {
        @try {
            [g.layer removeAnimationForKey:@"jbPeekGlyphFade"];
            [g.layer removeAnimationForKey:@"jbPeekGlyphScale"];
        } @catch (__unused NSException *e) {}
    }
    self->_peekGlyphs = nil;
    [self layoutImage];
    self.imageView.hidden = NO;
    [self refreshImage];
    [self playPeekInAnimation];
    JBDuoLog("tap peek close step2");
}

- (void)setEnabled:(BOOL)on {
    if (_enabled == on) {
        /* 状态相同也要保证关闭路径幂等清理（manager 每次 reload 都会同步） */
        if (!on) [self teardown];
        return;
    }
    _enabled = on;
    if (on) {
        self->_peekNative = NO;
        self->_peekAt = 0.0;
        self.imageView.hidden = NO;
        [self attach];
    } else {
        [self teardown];
    }
}

/* 关闭 / 总开关关闭：恢复全部原生 glyph、移除聚合视图、清空定位。 */
- (void)teardown {
    self->_peekNative = NO;
    self->_peekAt = 0.0;
    self->_peekClosing = NO;
    /* 1.0.48：取消串行时序 timer，移除 glyph 淡入淡出/缩放动画，避免 teardown 后
     * timer 触发操作已移除的视图树。 */
    [self cancelPeekStepTimer];
    for (UIView *g in self->_peekGlyphs) {
        @try {
            [g.layer removeAnimationForKey:@"jbPeekGlyphFade"];
            [g.layer removeAnimationForKey:@"jbPeekGlyphScale"];
        } @catch (__unused NSException *e) {}
    }
    self->_peekGlyphs = nil;
    [self restoreTouchChain];
    [self restoreGlyphs];
    if (self.imageView) {
        [self.imageView.layer removeAllAnimations];
        [self.imageView removeFromSuperview];
        self.imageView.hidden = YES;
    }
    /* 1.0.48：移除扩散环并释放，避免容器重建/关闭后残留透明 layer 或泄漏 */
    if (_peekRingLayer) {
        [_peekRingLayer removeAllAnimations];
        [_peekRingLayer removeFromSuperlayer];
        _peekRingLayer = nil;
    }
    /* 1.0.46：释放第三方 WiFi 快照与节流时间戳，CC 场景恢复 / 重挂载时重新捕获 */
    self.wifiGlyphImage = nil;
    self->_lastWifiCaptureAt = 0.0;
    self->_lastFullAttachAt = 0.0;
    self.unionFrame = CGRectNull;
}

- (void)attach {
    if (!self.enabled) return;
    /* 局部强引用 container：方法执行期间即使 weak 属性被系统释放也不会变成野指针 */
    UIView *container = self.container;
    if (!container) return;
    /* 1.0.43#44：只按"本 bar 视图链是否属于控制中心"精确拦截控制中心自己的独立
     * 状态栏实例；不再用全局 JBDuoControlCenterVisible()——它在控制中心关闭动画/window
     * 残留期间会延迟解除，把主屏 bar 的重新 attach 也挡住，导致关闭后先露原生、
     * 过约 1 秒才回 Duo 的闪烁。主屏 bar 视图链不含 CCUI，正常挂载。 */
    if (JBDuoIsControlCenterView(container)) return;

    BOOL alreadyMounted = (self.imageView.superview == container);
    NSTimeInterval now = [NSDate timeIntervalSinceReferenceDate];

    /* 1.0.46 高风险时段跳过全量挂载（walk 整棵系统状态栏树 + 改 hidden/关联对象）：
     *  (a) 飞行模式切换静默窗口：air 0↔1 后 1.2s，系统重建 Airplane/WiFi/Cellular item；
     *  (b) 控制中心可见期间：真机反馈"CC 下拉后快速点飞行模式数次自动注销/进安全模式"
     *      的明确场景——CC 下拉时系统同时重建 CC 与主屏状态栏 item，电池 layoutSubviews
     *      高频触发 attach，全树 walk 易与重建竞态触发 EXC_BAD_ACCESS/SIGABRT（@try 挡不住）。
     *  已挂载时仅做轻量层级保持（bringToFront 不遍历系统 glyph）；未挂载则等窗口结束由
     *  tick/poll 自愈。这里【不 teardown、不移除 imageView】，故 CC 关闭后 Duo 圆环始终在，
     *  不会重现 #44"先露原生、过一会才回 Duo"的闪烁（全局 CC 检测仅用于跳过遍历，不用于拆 bar）。 */
    if (JBDuoAirQuiet() || JBDuoControlCenterVisible()) {
        if (alreadyMounted) [container bringSubviewToFront:self.imageView];
        return;
    }

    /* 幂等节流：已挂载且 0.6s 内刚完整 attach 过（电池 layoutSubviews 高频回调会
     * 反复触发 attachWithAnchor），只确保圆环在最前，跳过全树 walk 与位图重绘。
     * 首次挂载 / 容器重建（superview 不符）不受节流，必须完整执行。 */
    if (alreadyMounted && self->_lastFullAttachAt > 0.0 &&
        now - self->_lastFullAttachAt < 0.6) {
        [container bringSubviewToFront:self.imageView];
        return;
    }

    [self installImageView];
    if (self.imageView.superview != container) {
        [self.imageView removeFromSuperview];
        [container addSubview:self.imageView];
    }
    [container bringSubviewToFront:self.imageView];
    [self ensureTouchableChain];
    self.unionFrame = CGRectNull;
    self->_glyphHitCount = 0;
    self->_glyphNames[0] = '\0';
    self->_glyphNamesLen = 0;
    [self walkGlyphsIn:container container:container hide:YES];
    self->_lastFullAttachAt = now;
    /* 1.0.43#39 诊断：确认容器已升到状态栏根、walk 命中并隐藏了哪些原生 glyph。
     * 仅 attach（首次/重挂载）打一条；tick 周期 walk 不打，避免每秒刷屏。 */
    char frameBuf[96];
    if (CGRectIsNull(self.unionFrame)) {
        snprintf(frameBuf, sizeof(frameBuf), "null");
    } else {
        snprintf(frameBuf, sizeof(frameBuf), "(%.1f,%.1f,%.1f,%.1f)",
                 self.unionFrame.origin.x, self.unionFrame.origin.y,
                 self.unionFrame.size.width, self.unionFrame.size.height);
    }
    JBDuoLog("duo attach anchor=%s container=%s win=%d glyphs=%lu names=[%s] frame=%s",
             self.anchor ? class_getName(self.anchor.class) : "(nil)",
             class_getName(container.class),
             container.window ? 1 : 0,
             (unsigned long)self->_glyphHitCount,
             self->_glyphNames,
             frameBuf);
    [self layoutImage];
    [self refreshImage];
}

- (void)layoutImage {
    UIView *container = self.container;
    if (!container || !self.imageView) return;
    CGFloat diameter = 44.0 * (CGFloat)self.prefs.scale;
    if (!(diameter > 0.0) || !isfinite((double)diameter)) diameter = 44.0;
    if (diameter < 24.0) diameter = 24.0;
    if (diameter > 72.0) diameter = 72.0;

    CGRect cluster = self.unionFrame;
    if (CGRectIsNull(cluster) || cluster.size.width <= 0.0 || cluster.size.height <= 0.0) {
        if (self.anchor) cluster = [container convertRect:self.anchor.bounds fromView:self.anchor];
        else return;
    }
    /* 整体偏移 offX/offY 作用于 imageView 屏幕位置（绘制层内部不再重复偏移） */
    CGFloat centerX = CGRectGetMidX(cluster) + (CGFloat)self.prefs.offX;
    CGFloat centerY = CGRectGetMidY(cluster) + (CGFloat)self.prefs.offY;
    self.imageView.frame = CGRectMake(centerX - diameter / 2.0,
                                       centerY - diameter / 2.0,
                                       diameter, diameter);
    self.imageView.hidden = NO;
}

- (void)refreshImage {
    if (!self.imageView) return;
    JBDuoState state = JBDuoStateGet();
    self.lastDrawn = state;
    JBDuoPrefs prefs = self.prefs;
    prefs.expanded = 0;   /* 视图层不使用展开态（该字段仅命令行自检器使用） */
    CGFloat diameter = 44.0 * (CGFloat)prefs.scale;
    if (!(diameter > 0.0) || !isfinite((double)diameter)) diameter = 44.0;
    CGFloat scale = [UIScreen mainScreen].scale;
    if (!(scale > 0.0) || !isfinite((double)scale)) scale = 3.0;
    /* 1.0.46：传入系统 WiFi glyph 快照（第三方图标兼容）；nil 时绘制层回退内置矢量 */
    CGImageRef wifiGlyph = self.wifiGlyphImage ? self.wifiGlyphImage.CGImage : NULL;
    CGImageRef image = JBDuoCreateImageWithWifi(diameter, diameter, scale,
                                                &state, &prefs, wifiGlyph);
    if (image) {
        UIImage *uiImage = [UIImage imageWithCGImage:image];
        self.imageView.image = uiImage;
        CGImageRelease(image);
    }
}

- (void)tick {
    if (!self.enabled) return;
    /* 局部强引用 container：tick 执行期间即使 weak 被系统释放也不野指针 */
    UIView *container = self.container;

    /* 控制中心场景状态机（1.0.43#44 修正）：只对"视图链确实属于控制中心"的独立
     * 状态栏 bar 做临时拆除；主屏 bar 绝不能因全局控制中心窗口可见而 teardown，否则
     * 关闭控制中心后要等全局检测解除 + 下一次 tick 才重新挂载，露出原生状态栏，形成
     * "短暂回原生、过一会才变回 Duo"的闪烁。主屏 bar 在控制中心覆盖期间维持 Duo 不动
     * （本就被遮挡），关闭后立即仍是 Duo。 */
    BOOL cc = JBDuoIsControlCenterView(container);
    if (cc) {
        if (!self->_sceneSuppressed) {
            self->_sceneSuppressed = YES;
            [self teardown];
            JBDuoLog("duo scene suppress control-center container=%s",
                     container ? class_getName(container.class) : "(nil)");
            JBDuoLogViewChain(container, "duo scene cc");
        }
        /* 控制中心显示期间不做自愈/walk/重绘，避免 teardown 后下一秒又被自愈逻辑挂回 */
        return;
    }
    if (self->_sceneSuppressed) {
        self->_sceneSuppressed = NO;
        JBDuoLog("duo scene restore control-center container=%s",
                 container ? class_getName(container.class) : "(nil)");
        [self attach];
        return;
    }

    /* 点击 peek：临时露出原生状态栏，满 3 秒自动收回（再点一次立即收回）。
     * 超时判断放在每秒 tick，不引入 dispatch_after/block。 */
    if (self->_peekNative && self->_peekAt > 0.0) {
        NSTimeInterval now = [NSDate timeIntervalSinceReferenceDate];
        if (now - self->_peekAt > 3.0) [self collapsePeek];
    }
    /* peek 期间原生 glyph 可见、Duo 圆图透明：不做 walkHide/layout/重绘，避免打断动画。
     * 1.0.48：收回动画的 0.17s 淡出窗口（_peekClosing）同样跳过——否则 3s 超时在本 tick
     * 内调用 collapsePeek 刚启动 glyph 淡出，紧接着的 walkGlyphsIn 会立即 hidden=YES，
     * 把淡出打断成"瞬间消失 + 短暂空白"，与新串行动画设计相悖。 */
    if (self->_peekNative || self->_peekClosing) return;

    /* 1.0.46 高风险时段跳过自愈 attach 与周期 walk/layout（这些会遍历/隐藏/修改系统
     * 视图树，是"CC 快速点飞行模式注销"的竞态源）：
     *  (a) 飞行模式静默窗口（air 0↔1 后 1.2s，系统重建状态栏 item）；
     *  (b) 控制中心可见期间（CC 下拉时系统同时重建 CC/主屏状态栏 item）。
     *  只保留不触碰系统视图的位图重绘（memcmp 变化才 refreshImage）。窗口结束后下一次
     *  tick（≤1s）自动 walk 隐藏新 glyph、自愈重新挂载；Duo imageView 全程不拆除，无闪烁。 */
    BOOL skipTree = JBDuoAirQuiet() || JBDuoControlCenterVisible();
    if (!skipTree) {
        /* 自愈：容器重建 / imageView 被系统移除时重新挂载 */
        if (self.anchor.window &&
            (!self.imageView.superview || container.window == nil)) {
            [self attach];
            return;
        }
        /* 周期跟随：隐藏容器重建后新出现的原生 glyph、重算 cluster 定位
         * （旋转 / 控制中心 / App 切换导致的布局变化）。状态栏子树很小，每秒一次。 */
        if (container) {
            self.unionFrame = CGRectNull;
            self->_glyphHitCount = 0;
            self->_glyphNamesLen = 0;
            self->_glyphNames[0] = '\0';
            [self walkGlyphsIn:container container:container hide:YES];
            [self layoutImage];
            [container bringSubviewToFront:self.imageView];
        }
    }
    /* 仅在状态快照变化时重绘位图，省电（ObjC property 不能直接取地址，先拷到局部）。
     * 纯 CoreGraphics 位图生成 + 设置 Duo 自己的 imageView.image，不遍历系统视图树，
     * 静默窗口内也安全，故放在静默判断之外。 */
    JBDuoState current = JBDuoStateGet();
    JBDuoState lastDrawn = self.lastDrawn;
    if (memcmp(&current, &lastDrawn, sizeof(current)) != 0) {
        [self refreshImage];
    }
}

@end

/* ------------------------------------------------------------------ */
/* 全局管理器：单例 + 多容器 bar 表 + 一个 1s 定时器                    */
/* ------------------------------------------------------------------ */
@interface JBDuoManager ()

@property (nonatomic, strong) NSHashTable<JBDuoBarView *> *bars;
@property (nonatomic, strong) NSTimer *timer;
@property (nonatomic, strong) NSTimer *adaptTimer;   /* 1.0.48 自适应复检短 timer */
@property (nonatomic, assign) NSUInteger adaptTicksLeft;
@property (nonatomic, assign) BOOL enabled;
@property (nonatomic, assign) JBDuoPrefs prefs;

@end

@implementation JBDuoManager

+ (instancetype)shared {
    /* 所有调用均在主线程（JBApply / JBReload / 定时器），静态初始化即可，
     * 避免 dispatch_once 的 block 字面量。 */
    static JBDuoManager *sharedManager = nil;
    if (!sharedManager) sharedManager = [[JBDuoManager alloc] init];
    return sharedManager;
}

- (instancetype)init {
    if ((self = [super init])) {
        _bars = [NSHashTable weakObjectsHashTable];
        _prefs = JBDuoDefaultPrefs();
    }
    return self;
}

- (UIView *)findStatusBarContainer:(UIView *)anchor {
    if (!anchor) return nil;
    /* 1.0.43#39 真机修复（15pm iOS17.1 ST 体系，现象：开 Duo 后原生信号/WiFi/电池
     * 不消失、与圆环重复，圆环偏右套在电池上）：anchor 本身常是
     * STUIStatusBarStaticBatteryView / STUIStatusBarBatteryView /
     * STUIStatusBarWifiSignalView / STUIStatusBarCellularSignalView 等 glyph，
     * 类名前缀就含 "STUIStatusBar"；旧实现“从 anchor 起第一个类名含 StatusBar
     * 即返回”会把 glyph 自身误当成状态栏容器，导致 imageView 被加进电池视图内部、
     * walk 只遍历电池子树（信号/WiFi 原生图标隐藏不到）、unionFrame 只剩电池框
     * （圆环中心偏到电池上）。改为：优先取沿 superview 链最近的、响应 currentData
     * 的状态栏根（STUIStatusBar，与 JBTweak.m JBDuoDataBarOf 同判据，其下承载全部
     * glyph）；找不到则取链上最顶层的 StatusBar 祖先（兼容旧 _UIStatusBar /
     * UIStatusBar 体系），而不是第一个命中的 glyph。 */
    UIView *dataBar = nil;
    UIView *topBar = nil;
    UIView *v = anchor;
    for (int i = 0; v && i < 24; i++, v = v.superview) {
        const char *name = class_getName(v.class);
        if (name && strstr(name, "StatusBar")) {
            topBar = v; /* 持续覆盖，保留最顶层（状态栏根/其外层容器） */
            if (!dataBar && [v respondsToSelector:JBDSel("currentData")]) {
                dataBar = v; /* 最近的 currentData 响应者，通常即 STUIStatusBar */
            }
        }
    }
    return dataBar ? dataBar : topBar;
}

- (void)ensureTimer {
    if (self.timer) return;
    self.timer = [NSTimer scheduledTimerWithTimeInterval:1.0
                                                  target:self
                                                selector:JBDSel("managerTick:")
                                                userInfo:nil
                                                 repeats:YES];
}

- (void)managerTick:(NSTimer *)timer {
    (void)timer;
    /* 先轮询采集最新状态（glyph 被隐藏后 Apply 可能不再触发），再刷新各 bar */
    if (self.enabled) JBDuoPollCollect();
    for (JBDuoBarView *bar in self.bars.allObjects) {
        @try { [bar tick]; }
        @catch (NSException *e) { JBDuoLog("duo tick exception: %s", e.name.UTF8String ?: "?"); }
    }
}

- (void)setDuoEnabled:(BOOL)on {
    /* 不再因 self.enabled==on 早退：关闭路径必须遍历所有 bar 执行 teardown，
     * 否则会出现"开关已关但 Duo 图标仍在、原生图标未恢复"。 */
    self.enabled = on;
    if (on) {
        [self ensureTimer];
        for (JBDuoBarView *bar in self.bars.allObjects) [bar setEnabled:YES];
        JBDuoLog("manager enabled, bars=%lu", (unsigned long)self.bars.count);
    } else {
        [self.timer invalidate];
        self.timer = nil;
        [self.adaptTimer invalidate];
        self.adaptTimer = nil;
        self.adaptTicksLeft = 0;
        for (JBDuoBarView *bar in self.bars.allObjects) [bar setEnabled:NO];
        JBDuoLog("manager disabled, bars=%lu", (unsigned long)self.bars.count);
    }
}

- (void)applyPrefs:(const JBDuoPrefs *)pf {
    if (pf) self.prefs = *pf;
    for (JBDuoBarView *bar in self.bars.allObjects) {
        bar.prefs = self.prefs;
        if (self.enabled) {
            [bar layoutImage];
            [bar refreshImage];
        }
    }
}

- (void)refreshAllBars {
    /* 切颜色模式 / 自适应后，poll 已更新全局状态快照（含 dark），这里让所有
     * 已挂载且启用的 bar 立即用最新 state+prefs 重绘，不等下一秒 managerTick。 */
    for (JBDuoBarView *bar in self.bars.allObjects) {
        if (bar.enabled) [bar refreshImage];
    }
}

/* 1.0.48 自适应复检：候选 dark 与已提交值不一致时由 JBDuoAdaptPoll 调用，
 * 启动 0.2s 短 timer 连续采样确认（约 1.6s 后自动停止），让切换 App 后的深浅
 * 确认不必干等 1s poll。target-action，SB 侧不用 block；manager 单例不释放，
 * timer target 安全；timer 已存在时不重建、不重置计数，避免高频候选变化导致
 * timer 永不停止。 */
- (void)ensureAdaptTimer {
    if (!self.enabled) return;
    if (self.adaptTimer) return;
    self.adaptTicksLeft = 8;
    self.adaptTimer = [NSTimer scheduledTimerWithTimeInterval:0.2
                                                     target:self
                                                   selector:JBDSel("adaptTick:")
                                                   userInfo:nil
                                                    repeats:YES];
}

- (void)adaptTick:(NSTimer *)timer {
    (void)timer;
    if (self.adaptTicksLeft > 0) self.adaptTicksLeft--;
    @try {
        JBDuoAdaptPoll();
    } @catch (NSException *e) {
        JBDuoLog("duo adapt tick exception: %s", e.name.UTF8String ?: "?");
    }
    if (self.adaptTicksLeft == 0) {
        [self.adaptTimer invalidate];
        self.adaptTimer = nil;
    }
}

- (void)attachWithAnchor:(UIView *)anchor {
    if (!self.enabled || !anchor || !anchor.window) return;
    UIView *container = [self findStatusBarContainer:anchor];
    if (!container) return;
    /* 控制中心场景（1.0.43#44）：只按视图链精确排除控制中心自己的独立状态栏，
     * 不再用全局窗口检测，避免控制中心关闭动画/window 残留期间误挡主屏 bar 重建挂载。 */
    if (JBDuoIsControlCenterView(container)) return;

    JBDuoBarView *bar = objc_getAssociatedObject(container, &JBDuoBarKey);
    if (!bar) {
        bar = [[JBDuoBarView alloc] initWithContainer:container];
        bar.prefs = self.prefs;
        bar.enabled = self.enabled;
        /* container 强持有 bar；manager 的 hash table 仅 weak 引用，
         * container 重建/释放时 bar 自动释放并从表中移除。 */
        objc_setAssociatedObject(container, &JBDuoBarKey, bar,
                                OBJC_ASSOCIATION_RETAIN_NONATOMIC);
        [self.bars addObject:bar];
        JBDuoLog("new bar container=%s bars=%lu",
                 class_getName(container.class), (unsigned long)self.bars.count);
        /* 打印容器到 window 的类名链，真机若仍有漏网的控制中心实例可据此补关键词 */
        JBDuoLogViewChain(container, "duo newbar");
    }
    bar.anchor = anchor;
    [bar attach];
}

@end
