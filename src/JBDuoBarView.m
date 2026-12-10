/*
 * JBDuoBarView.m — iPhone Duo 三合一聚合视图管理器（SpringBoard 侧）
 *
 * 见 JBDuoBarView.h 的职责说明。本文件含三个类：
 *   JBDuoTapImageView —— 接收点击的 UIImageView 子类（touchesEnded 直接回调，
 *                         不依赖 UITapGestureRecognizer，避免被状态栏系统手势竞争）；
 *   JBDuoBarView       —— 单个状态栏容器上的聚合视图（imageView + 定位 + 隐藏 + 点击）；
 *   JBDuoManager       —— 单例，管理所有容器的 bar、全局偏好与一个 1s 刷新定时器。
 *
 * 1.0.43 修复真机反馈：
 *   - 关闭 Duo / 关总开关后图标不消失、原生图标不恢复：重写 setEnabled:，NO 时
 *     restoreGlyphs + 移除 imageView；manager 不再因状态相同而早退，幂等同步所有 bar；
 *   - 点击无法恢复原始状态栏：点击改为「临时展开原始图标」——恢复原生 glyph、隐藏
 *     Duo 圆图，3 秒后自动重新隐藏 glyph 并显示 Duo（再点一次立即收回）；
 *   - 隐藏 glyph 改用 layer.hidden（不污染 UIView.hidden），采集 WiFi/蜂窝时读到的
 *     host.hidden 仍是系统真实显隐，修掉"自己隐藏自己导致 WiFi 被误判关闭"；
 *   - 定时器每秒先 JBDuoPollCollect() 轮询各 host 表，再刷新 bar（glyph 被隐藏后
 *     系统可能不再回调 layoutSubviews，仅靠 Apply 采集会停在旧值/空值）。
 *
 * 规范：主 dylib 禁 CFString 字面量与 block；本文件所有 NSString/SEL 运行时构造，
 *       手势与 NSTimer 均 target-action，递归用普通 ObjC 方法。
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

/* 关联对象 key：container -> 对应 bar；glyph -> 被我们 layer.hidden 隐藏的标记；
 * 祖先视图 -> 被我们临时打开 userInteractionEnabled 前的原始值（NSNumber BOOL）。 */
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
           (strstr(name, "AirplaneMode") != NULL);
}

/* ------------------------------------------------------------------ */
/* 可点击的 Duo 图像视图：直接在 touchesEnded 判定 tap 并 target-action */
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
    if (t) self.jbStart = [t locationInView:self];
}

- (void)touchesEnded:(NSSet<UITouch *> *)touches withEvent:(UIEvent *)event {
    [super touchesEnded:touches withEvent:event];
    UITouch *t = touches.anyObject;
    if (!t || !self.tapTarget || !self.tapAction) return;
    CGPoint end = [t locationInView:self];
    CGFloat dx = end.x - self.jbStart.x;
    CGFloat dy = end.y - self.jbStart.y;
    /* 移动 <=10pt 视为单击（避免滑动/拖拽误触） */
    if (dx * dx + dy * dy <= 100.0) {
        if ([self.tapTarget respondsToSelector:self.tapAction]) {
            ((void (*)(id, SEL))objc_msgSend)(self.tapTarget, self.tapAction);
        }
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
@interface JBDuoBarView : NSObject

@property (nonatomic, strong) JBDuoTapImageView *imageView;
@property (nonatomic, weak) UIView *container;
@property (nonatomic, weak) UIView *anchor;
@property (nonatomic, assign) CGRect unionFrame;
@property (nonatomic, assign) JBDuoPrefs prefs;
@property (nonatomic, assign) JBDuoState lastDrawn;
@property (nonatomic, assign) BOOL enabled;
@property (nonatomic, assign) BOOL tapExpand;
@property (nonatomic, assign) BOOL peek;        /* 临时展开原始图标态 */
@property (nonatomic, assign) NSTimeInterval peekAt;
@property (nonatomic, assign) BOOL touchLogged;

- (instancetype)initWithContainer:(UIView *)container;
- (void)installImageView;
- (void)attach;
- (void)layoutImage;
- (void)refreshImage;
- (void)tick;
- (void)duoTapped;
- (void)collapsePeek;
- (void)restoreGlyphs;
- (void)teardown;
- (void)logTouchChain;
- (void)ensureTouchableChain;
- (void)restoreTouchChain;

@end

@implementation JBDuoBarView

- (instancetype)initWithContainer:(UIView *)container {
    if ((self = [super init])) {
        _container = container;
        _unionFrame = CGRectNull;
        _prefs = JBDuoDefaultPrefs();
        _tapExpand = YES;
    }
    return self;
}

- (void)installImageView {
    if (self.imageView) return;
    JBDuoTapImageView *view = [[JBDuoTapImageView alloc] initWithFrame:CGRectZero];
    view.contentMode = UIViewContentModeScaleAspectFit;
    view.backgroundColor = UIColor.clearColor;
    view.userInteractionEnabled = YES;
    view.layer.zPosition = 1000;
    view.tapTarget = self;
    view.tapAction = JBDSel("duoTapped");
    self.imageView = view;
}

/* 从 anchor 沿 superview 链找最近的含 "StatusBar" 的容器（通常是
 * STUIStatusBarForegroundView / _UIStatusBar 等直接承载 glyph 的视图）。 */
- (UIView *)findStatusBarContainer:(UIView *)anchor {
    UIView *v = anchor;
    while (v) {
        const char *name = class_getName(v.class);
        if (name && strstr(name, "StatusBar")) return v;
        v = v.superview;
    }
    return nil;
}

/* 递归遍历 container 子树：收集所有 glyph 在 container 坐标系的联合 frame，
 * 并在 hide=YES 时用 layer.hidden 隐藏（不修改 UIView.hidden，保证采集可读系统值）。 */
- (void)walkGlyphsIn:(UIView *)root container:(UIView *)container hide:(BOOL)hide {
    if (!root) return;
    for (UIView *sub in root.subviews) {
        if (JBDuoIsGlyphClass(sub.class)) {
            CGRect frame = [container convertRect:sub.bounds fromView:sub];
            if (CGRectIsNull(self.unionFrame)) self.unionFrame = frame;
            else self.unionFrame = CGRectUnion(self.unionFrame, frame);
            if (hide) {
                if (!objc_getAssociatedObject(sub, &JBDuoHiddenKey)) {
                    objc_setAssociatedObject(sub, &JBDuoHiddenKey,
                        @YES, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
                }
                sub.layer.hidden = YES;
            }
        }
        [self walkGlyphsIn:sub container:container hide:hide];
    }
}

- (void)restoreGlyphs {
    if (!self.container) return;
    [self restoreWalkIn:self.container];
}

- (void)restoreWalkIn:(UIView *)root {
    if (!root) return;
    for (UIView *sub in root.subviews) {
        if (objc_getAssociatedObject(sub, &JBDuoHiddenKey)) {
            /* 我们只改过 layer.hidden，UIView.hidden 始终是系统设置值；
             * 恢复时让 layer 与系统 UIView.hidden 同步即可。 */
            sub.layer.hidden = sub.hidden;
            objc_setAssociatedObject(sub, &JBDuoHiddenKey, nil,
                                    OBJC_ASSOCIATION_RETAIN_NONATOMIC);
        }
        [self restoreWalkIn:sub];
    }
}

/* 诊断：打印 imageView 父链的交互/显隐状态，定位"点不动"是哪一层拦截。 */
- (void)logTouchChain {
    if (self.touchLogged) return;
    self.touchLogged = YES;
    UIView *iv = self.imageView;
    JBDuoLog("touch chain iv=%s uiEnabled=%d hidden=%d alpha=%.2f window=%d",
             class_getName(iv.class), iv.userInteractionEnabled, iv.hidden, iv.alpha,
             iv.window != nil);
    UIView *p = iv.superview;
    int depth = 0;
    while (p && depth < 12) {
        JBDuoLog("  chain[%d] %s uiEnabled=%d hidden=%d alpha=%.2f",
                 depth, class_getName(p.class), p.userInteractionEnabled, p.hidden, p.alpha);
        p = p.superview;
        depth++;
    }
}

/* UIKit hit-test 要求从 window 到 imageView 路径上所有视图 userInteractionEnabled=YES，
 * 否则 imageView 收不到触摸。状态栏某层容器可能默认 NO（纯展示），这里临时打开并把原值
 * 存到关联对象，teardown 时恢复，避免污染系统视图状态。若整条链本来就可交互则什么都不改。 */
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

- (void)setEnabled:(BOOL)on {
    if (_enabled == on) {
        /* 状态相同也要保证关闭路径幂等清理（manager 每次 reload 都会同步） */
        if (!on) [self teardown];
        return;
    }
    _enabled = on;
    if (on) {
        self.peek = NO;
        self.peekAt = 0.0;
        self.imageView.hidden = NO;
        [self attach];
    } else {
        [self teardown];
    }
}

/* 关闭 / 总开关关闭：恢复全部原生 glyph、移除聚合视图、清空定位。 */
- (void)teardown {
    self.peek = NO;
    self.peekAt = 0.0;
    [self restoreTouchChain];
    [self restoreGlyphs];
    if (self.imageView) {
        [self.imageView removeFromSuperview];
        self.imageView.hidden = YES;
    }
    self.unionFrame = CGRectNull;
}

- (void)attach {
    if (!self.enabled || !self.container) return;
    [self installImageView];
    if (self.imageView.superview != self.container) {
        [self.imageView removeFromSuperview];
        [self.container addSubview:self.imageView];
    }
    [self.container bringSubviewToFront:self.imageView];
    [self ensureTouchableChain];
    self.unionFrame = CGRectNull;
    [self walkGlyphsIn:self.container container:self.container hide:YES];
    [self layoutImage];
    [self refreshImage];
    [self logTouchChain];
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
    prefs.expanded = 0;   /* 点击改为 peek 原始图标，不再用展开态改绘制 */
    CGFloat diameter = 44.0 * (CGFloat)prefs.scale;
    if (!(diameter > 0.0) || !isfinite((double)diameter)) diameter = 44.0;
    CGFloat scale = [UIScreen mainScreen].scale;
    if (!(scale > 0.0) || !isfinite((double)scale)) scale = 3.0;
    CGImageRef image = JBDuoCreateImage(diameter, diameter, scale, &state, &prefs);
    if (image) {
        UIImage *uiImage = [UIImage imageWithCGImage:image];
        self.imageView.image = uiImage;
        CGImageRelease(image);
    }
}

- (void)tick {
    if (!self.enabled) return;

    /* peek（临时展开原始图标）3 秒后自动收回 */
    if (self.peek && self.tapExpand && self.peekAt > 0.0) {
        NSTimeInterval now = [NSDate timeIntervalSinceReferenceDate];
        if (now - self.peekAt > 3.0) [self collapsePeek];
    }
    /* peek 期间原始 glyph 可见、Duo 圆图隐藏：不做 walkHide/layout/重绘 */
    if (self.peek) return;

    /* 自愈：容器重建 / imageView 被系统移除时重新挂载 */
    if (self.anchor.window &&
        (!self.imageView.superview || self.container.window == nil)) {
        [self attach];
        return;
    }
    /* 周期跟随：隐藏容器重建后新出现的原生 glyph、重算 cluster 定位
     * （旋转 / 控制中心 / App 切换导致的布局变化）。状态栏子树很小，每秒一次。 */
    if (self.container) {
        self.unionFrame = CGRectNull;
        [self walkGlyphsIn:self.container container:self.container hide:YES];
        [self layoutImage];
        [self.container bringSubviewToFront:self.imageView];
    }
    /* 仅在状态快照变化时重绘位图，省电（ObjC property 不能直接取地址，先拷到局部） */
    JBDuoState current = JBDuoStateGet();
    JBDuoState lastDrawn = self.lastDrawn;
    if (memcmp(&current, &lastDrawn, sizeof(current)) != 0) {
        [self refreshImage];
    }
}

/* 点击 Duo 圆图：在「显示 Duo」与「临时恢复原始状态栏图标」之间切换。 */
- (void)duoTapped {
    if (!self.enabled || !self.tapExpand) return;
    if (self.peek) {
        [self collapsePeek];
        return;
    }
    self.peek = YES;
    self.peekAt = [NSDate timeIntervalSinceReferenceDate];
    /* 恢复原生/插件 glyph，隐藏 Duo 圆图，露出常规状态栏 */
    [self restoreGlyphs];
    self.imageView.hidden = YES;
    JBDuoLog("tap peek open container=%s", class_getName(self.container.class));
}

- (void)collapsePeek {
    if (!self.peek) return;
    self.peek = NO;
    self.peekAt = 0.0;
    if (self.enabled && self.container) {
        self.unionFrame = CGRectNull;
        [self walkGlyphsIn:self.container container:self.container hide:YES];
        [self layoutImage];
        self.imageView.hidden = NO;
        [self refreshImage];
    }
    JBDuoLog("tap peek close");
}

@end

/* ------------------------------------------------------------------ */
/* 全局管理器：单例 + 多容器 bar 表 + 一个 1s 定时器                    */
/* ------------------------------------------------------------------ */
@interface JBDuoManager ()

@property (nonatomic, strong) NSHashTable<JBDuoBarView *> *bars;
@property (nonatomic, strong) NSTimer *timer;
@property (nonatomic, assign) BOOL enabled;
@property (nonatomic, assign) BOOL tapExpand;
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
        _tapExpand = YES;
    }
    return self;
}

- (UIView *)findStatusBarContainer:(UIView *)anchor {
    UIView *v = anchor;
    while (v) {
        const char *name = class_getName(v.class);
        if (name && strstr(name, "StatusBar")) return v;
        v = v.superview;
    }
    return nil;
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
    for (JBDuoBarView *bar in self.bars.allObjects) [bar tick];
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
        for (JBDuoBarView *bar in self.bars.allObjects) [bar setEnabled:NO];
        JBDuoLog("manager disabled, bars=%lu", (unsigned long)self.bars.count);
    }
}

- (void)applyPrefs:(const JBDuoPrefs *)pf tapExpand:(BOOL)tapExpand {
    if (pf) self.prefs = *pf;
    self.tapExpand = tapExpand;
    for (JBDuoBarView *bar in self.bars.allObjects) {
        bar.prefs = self.prefs;
        bar.tapExpand = tapExpand;
        if (!tapExpand) {
            bar.peek = NO;
            bar.peekAt = 0.0;
        }
        if (self.enabled) {
            [bar layoutImage];
            [bar refreshImage];
        }
    }
}

- (void)attachWithAnchor:(UIView *)anchor {
    if (!self.enabled || !anchor || !anchor.window) return;
    UIView *container = [self findStatusBarContainer:anchor];
    if (!container) return;

    JBDuoBarView *bar = objc_getAssociatedObject(container, &JBDuoBarKey);
    if (!bar) {
        bar = [[JBDuoBarView alloc] initWithContainer:container];
        bar.prefs = self.prefs;
        bar.tapExpand = self.tapExpand;
        bar.enabled = self.enabled;
        /* container 强持有 bar；manager 的 hash table 仅 weak 引用，
         * container 重建/释放时 bar 自动释放并从表中移除。 */
        objc_setAssociatedObject(container, &JBDuoBarKey, bar,
                                OBJC_ASSOCIATION_RETAIN_NONATOMIC);
        [self.bars addObject:bar];
        JBDuoLog("new bar container=%s bars=%lu",
                 class_getName(container.class), (unsigned long)self.bars.count);
    }
    bar.anchor = anchor;
    [bar attach];
}

@end
