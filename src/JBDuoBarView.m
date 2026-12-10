/*
 * JBDuoBarView.m — iPhone Duo 三合一聚合视图管理器（SpringBoard 侧）
 *
 * 见 JBDuoBarView.h 的职责说明。本文件含两个类：
 *   JBDuoBarView  —— 单个状态栏容器上的聚合视图（imageView + 定位 + 隐藏 + 手势）；
 *   JBDuoManager  —— 单例，管理所有容器的 bar、全局偏好与一个 1s 刷新定时器。
 *
 * 规范：主 dylib 禁 CFString 字面量与 block；本文件所有 NSString/SEL 运行时构造，
 *       手势与 NSTimer 均 target-action，递归用普通 ObjC 方法。
 */
#import "JBDuoBarView.h"
#import <objc/runtime.h>
#import <stdio.h>
#import <stdarg.h>
#import <time.h>
#import <string.h>

/* 运行时字符串 / 选择器（与 JBTweak.m 的 JBStr/JBSel 同规范，本文件独立） */
static NSString *JBDStr(const char *text) {
    return text ? [NSString stringWithUTF8String:text] : nil;
}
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

/* 关联对象 key：container -> 对应 bar；glyph -> 被隐藏前的 hidden 状态 */
static const char JBDuoBarKey = 0;
static const char JBDuoHiddenKey = 0;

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
/* 单个状态栏容器上的 Duo 聚合视图                                      */
/* ------------------------------------------------------------------ */
@interface JBDuoBarView : NSObject

@property (nonatomic, strong) UIImageView *imageView;
@property (nonatomic, weak) UIView *container;
@property (nonatomic, weak) UIView *anchor;
@property (nonatomic, assign) CGRect unionFrame;
@property (nonatomic, assign) JBDuoPrefs prefs;
@property (nonatomic, assign) JBDuoState lastDrawn;
@property (nonatomic, assign) BOOL enabled;
@property (nonatomic, assign) BOOL tapExpand;
@property (nonatomic, assign) BOOL expanded;
@property (nonatomic, assign) NSTimeInterval expandAt;

- (instancetype)initWithContainer:(UIView *)container;
- (void)installImageView;
- (void)attach;
- (void)layoutImage;
- (void)refreshImage;
- (void)tick;
- (void)duoTapped:(UITapGestureRecognizer *)recognizer;
- (void)restoreGlyphs;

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
    UIImageView *view = [[UIImageView alloc] initWithFrame:CGRectZero];
    view.contentMode = UIViewContentModeScaleAspectFit;
    view.backgroundColor = UIColor.clearColor;
    view.userInteractionEnabled = YES;
    view.layer.zPosition = 1000;
    UITapGestureRecognizer *tap = [[UITapGestureRecognizer alloc]
        initWithTarget:self action:JBDSel("duoTapped:")];
    tap.numberOfTapsRequired = 1;
    tap.cancelsTouchesInView = NO;
    [view addGestureRecognizer:tap];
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
 * 并在 hide=YES 时打标记隐藏。一次遍历完成，避免重复走树。 */
- (void)walkGlyphsIn:(UIView *)root container:(UIView *)container hide:(BOOL)hide {
    if (!root) return;
    for (UIView *sub in root.subviews) {
        if (JBDuoIsGlyphClass(sub.class)) {
            CGRect frame = [container convertRect:sub.bounds fromView:sub];
            if (CGRectIsNull(self.unionFrame)) self.unionFrame = frame;
            else self.unionFrame = CGRectUnion(self.unionFrame, frame);
            if (hide && !objc_getAssociatedObject(sub, &JBDuoHiddenKey)) {
                objc_setAssociatedObject(sub, &JBDuoHiddenKey,
                    @(sub.hidden), OBJC_ASSOCIATION_RETAIN_NONATOMIC);
                sub.hidden = YES;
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
        NSNumber *saved = objc_getAssociatedObject(sub, &JBDuoHiddenKey);
        if (saved) {
            sub.hidden = saved.boolValue;
            objc_setAssociatedObject(sub, &JBDuoHiddenKey, nil,
                                    OBJC_ASSOCIATION_RETAIN_NONATOMIC);
        }
        [self restoreWalkIn:sub];
    }
}

- (void)attach {
    if (!self.enabled || !self.container) return;
    [self installImageView];
    if (self.imageView.superview != self.container) {
        [self.imageView removeFromSuperview];
        [self.container addSubview:self.imageView];
    }
    self.unionFrame = CGRectNull;
    [self walkGlyphsIn:self.container container:self.container hide:YES];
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
    prefs.expanded = self.expanded ? 1 : 0;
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
    /* 单击展开 3 秒后自动收缩（在 1s 定时器里判断，避免 dispatch block） */
    if (self.expanded && self.tapExpand && self.expandAt > 0.0) {
        NSTimeInterval now = [NSDate timeIntervalSinceReferenceDate];
        if (now - self.expandAt > 3.0) {
            self.expanded = NO;
            self.expandAt = 0.0;
            [self refreshImage];
        }
    }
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
    }
    /* 仅在状态快照变化时重绘位图，省电（ObjC property 不能直接取地址，先拷到局部） */
    JBDuoState current = JBDuoStateGet();
    JBDuoState lastDrawn = self.lastDrawn;
    if (memcmp(&current, &lastDrawn, sizeof(current)) != 0) {
        [self refreshImage];
    }
}

- (void)duoTapped:(UITapGestureRecognizer *)recognizer {
    (void)recognizer;
    if (!self.enabled || !self.tapExpand) return;
    self.expanded = !self.expanded;
    self.expandAt = self.expanded ? [NSDate timeIntervalSinceReferenceDate] : 0.0;
    [self refreshImage];
    JBDuoLog("tap expanded=%d", (int)self.expanded);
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
    for (JBDuoBarView *bar in self.bars.allObjects) [bar tick];
}

- (void)setDuoEnabled:(BOOL)on {
    if (self.enabled == on) return;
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
            bar.expanded = NO;
            bar.expandAt = 0.0;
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
        [bar installImageView];
        JBDuoLog("new bar container=%s bars=%lu",
                 class_getName(container.class), (unsigned long)self.bars.count);
    }
    bar.anchor = anchor;
    [bar attach];
}

@end
