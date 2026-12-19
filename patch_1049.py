

"""季伯状态栏 1.0.49 — Duo 点击无动画 / 个别 App 重影 修复补丁。

幂等：已应用过（检测到 JBDuoTapProxy）直接跳过。
每处替换断言「期望出现次数 == 实际次数」，源码漂移会立即失败而不是静默半打。
用法：python3 tools/patch_1049_duo_tap.py <repo_root>
"""
import io, sys, pathlib

ROOT = pathlib.Path(sys.argv[1] if len(sys.argv) > 1 else '.')
p = ROOT / 'src' / 'JBDuoBarView.m'
s = io.open(p, encoding='utf-8').read()

if 'JBDuoTapProxy' in s:
    print('1.0.49 patch already applied, skip')
    raise SystemExit(0)

def rep(old, new, count=1):
    global s
    n = s.count(old)
    assert n == count, '期望 %d 次，实际 %d 次：\n%s' % (count, n, old[:120])
    s = s.replace(old, new)

rep("""#import <time.h>
#import <string.h>""",
    """#import <time.h>
#import <string.h>
#import <stdlib.h>
#import <math.h>""")

rep("""    CAShapeLayer *_peekRingLayer;
}""",
    """    CAShapeLayer *_peekRingLayer;
    CAShapeLayer *_tapRingLayer;        /* 轻点脉冲环 */
    __weak UITapGestureRecognizer *_windowTap; /* 窗口级 tap 兜底（系统手势会取消视图 touches） */
    JBDuoTapProxy *_tapProxy;          /* 识别器 target，持 weak 引用避免强持有 bar */
    BOOL _dupHidden;                   /* 同屏重复挂载抑制，防重影 */
}""")

rep("""- (void)playPeekRingOpen;
- (void)playPeekRingClose;""",
    """- (void)playPeekRingOpen;
- (void)playPeekRingClose;
- (void)playTapPulse;
- (void)playTapRing;
- (void)ensureWindowTapRecognizer;
- (void)scheduleStepTimer:(SEL)action after:(NSTimeInterval)delay;
- (CGRect)iconFrameInWindow;
- (double)duoVisibilityScore;
- (void)setDupHidden:(BOOL)hidden;
- (BOOL)isDupHidden;
- (void)collapsePeek;""")

rep("""@implementation JBDuoTapImageView

- (void)touchesBegan:""",
    """@implementation JBDuoTapImageView

/* 44pt 圆环实际可点区域向外扩 8pt（60pt）：手指落在环边时尚应算点中 */
- (BOOL)pointInside:(CGPoint)point withEvent:(UIEvent *)event {
    if (CGRectIsEmpty(self.bounds)) return NO;
    return CGRectContainsPoint(CGRectInset(self.bounds, -8.0, -8.0), point);
}

- (void)touchesBegan:""")

rep("""    [view addGestureRecognizer:tap];
    self.imageView = view;
}""",
    """    [view addGestureRecognizer:tap];
    self.imageView = view;
    /* SpringBoard 状态栏自带「点状态栏回到顶部」等识别器，识别成功时会给我们的视图
     * 发 touchesCancelled，视图内 touchesEnded 永远不回调 —— 这是「点圆环没反应」
     * 的主因。窗口级识别器与系统识别器可同时识别，并按几何位置过滤到圆环范围内。 */
    [self ensureWindowTapRecognizer];
}""")

rep("""- (BOOL)gestureRecognizerShouldBegin:(UIGestureRecognizer *)gestureRecognizer {
    return YES;
}""",
    """- (BOOL)gestureRecognizerShouldBegin:(UIGestureRecognizer *)gestureRecognizer {
    return YES;
}

/* 窗口级识别器覆盖整个状态栏窗口，必须按位置过滤到圆环上 */
- (BOOL)gestureRecognizer:(UIGestureRecognizer *)gestureRecognizer
       shouldReceiveTouch:(UITouch *)touch {
    UITapGestureRecognizer *win = self->_windowTap;
    if (!win || gestureRecognizer != win) return YES;
    if (!self.enabled || self->_dupHidden) return NO;
    if (!self.imageView || self.imageView.hidden) return NO;
    CGPoint pt = [touch locationInView:self.imageView];
    return CGRectContainsPoint(CGRectInset(self.imageView.bounds, -10.0, -10.0), pt);
}""")

rep("""    self->_peekStepTimer = [NSTimer scheduledTimerWithTimeInterval:0.20
                                                            target:self
                                                          selector:JBDSel("jbPeekOpenStep2")
                                                          userInfo:nil
                                                           repeats:NO];""",
    """    [self scheduleStepTimer:JBDSel("jbPeekOpenStep2") after:0.20];""")

rep("""        self->_peekStepTimer = [NSTimer scheduledTimerWithTimeInterval:0.18
                                                                target:self
                                                              selector:JBDSel("jbPeekCloseStep2")
                                                              userInfo:nil
                                                               repeats:NO];""",
    """        [self scheduleStepTimer:JBDSel("jbPeekCloseStep2") after:0.18];""")

rep("""- (void)cancelPeekStepTimer {""",
    """- (void)scheduleStepTimer:(SEL)action after:(NSTimeInterval)delay {
    [self cancelPeekStepTimer];
    if (!action || !(delay > 0.0) || !isfinite((double)delay)) return;
    NSTimer *timer = [NSTimer timerWithTimeInterval:delay
                                            target:self
                                          selector:action
                                          userInfo:nil
                                           repeats:NO];
    if (!timer) return;
    [[NSRunLoop mainRunLoop] addTimer:timer forMode:NSRunLoopCommonModes];
    self->_peekStepTimer = timer;
}

- (void)cancelPeekStepTimer {""")

rep("""    self->_lastTapAt = now;""",
    """    self->_lastTapAt = now;
    /* 点击反馈无条件先执行（缩放脉冲 + 扩散环 + 触感），与 peek 是否找到可恢复的
     * glyph 无关，保证任何机型 / 任何 App 下点圆环都有明确动画。 */
    [self playTapPulse];""")

rep("""    self.imageView.frame = CGRectMake(centerX - diameter / 2.0,
                                       centerY - diameter / 2.0,
                                       diameter, diameter);
    self.imageView.hidden = NO;
}""",
    """    self.imageView.frame = CGRectMake(centerX - diameter / 2.0,
                                       centerY - diameter / 2.0,
                                       diameter, diameter);
    /* 同屏重复挂载的 bar 只隐藏位图，仍继续隐藏自己容器内的原生 glyph */
    self.imageView.hidden = self->_dupHidden;
}

/* 位图在【屏幕坐标】中的矩形：重复的 bar 可能位于不同 UIWindow，窗口坐标不同源 */
- (CGRect)iconFrameInWindow {
    if (!self.imageView || !self.imageView.superview) return CGRectNull;
    UIWindow *win = self.imageView.window;
    if (!win) return CGRectNull;
    /* 已隐藏 / 已淡出的窗口（锁屏切回主屏的过渡期）不参与重叠判定，
     * 否则会把正在显示的那一份误判成重复 */
    if (win.hidden || win.alpha < 0.02) return CGRectNull;
    CGRect inWin = [self.imageView convertRect:self.imageView.bounds toView:win];
    return [win convertRect:inWin toWindow:nil];
}

/* 可见度 = 位图面积 × 祖先链 alpha 乘积：重影那一份通常是半透明过渡/快照状态栏 */
- (double)duoVisibilityScore {
    if (!self.imageView || !self.imageView.window) return 0.0;
    double alpha = 1.0;
    UIView *v = self.imageView;
    for (int i = 0; v && i < 24; i++, v = v.superview) {
        double a = (double)v.alpha;
        if (!(a >= 0.0)) a = 0.0;
        if (a > 1.0) a = 1.0;
        alpha *= a;
    }
    CGRect f = [self iconFrameInWindow];
    if (CGRectIsNull(f)) return 0.0;
    double area = (double)f.size.width * (double)f.size.height;
    if (!(area > 0.0) || !isfinite(area)) return 0.0;
    return alpha * area;
}

- (BOOL)isDupHidden {
    return self->_dupHidden;
}

/* 容器被系统丢弃后兜底停掉串行 timer，避免残留动画操作已移除的视图树 */
- (void)dealloc {
    [self->_peekStepTimer invalidate];
    self->_peekStepTimer = nil;
    [self->_tapRingLayer removeAllAnimations];
}

- (void)setDupHidden:(BOOL)hidden {
    if (self->_dupHidden == hidden) return;
    /* 正处于 peek（原生正在显示）时切换显示态，先收回，避免整块空白 */
    if (hidden && (self->_peekNative || self->_peekClosing)) [self collapsePeek];
    self->_dupHidden = hidden;
    if (self.imageView) self.imageView.hidden = hidden;
    if (hidden) return;
    if (self->_peekNative || self->_peekClosing) return;
    [self layoutImage];
    [self refreshImage];
}""")

rep("""        UIImage *uiImage = [UIImage imageWithCGImage:image];""",
    """        /* 位图按 screen scale 生成却用 scale=1 的 UIImage 承接，等于每帧做一次
         * 三倍降采样：细笔画与信号点边缘发虚，看起来像多了一层半透明轮廓。 */
        UIImage *uiImage = [UIImage imageWithCGImage:image
                                               scale:scale
                                         orientation:UIImageOrientationUp];""")

rep("""    [self ensureTouchableChain];""",
    """    [self ensureTouchableChain];
    [self ensureWindowTapRecognizer];""")

rep("""    if (on) {
        self->_peekNative = NO;
        self->_peekAt = 0.0;
        self.imageView.hidden = NO;
        [self attach];""",
    """    if (on) {
        self->_peekNative = NO;
        self->_peekAt = 0.0;
        self->_dupHidden = NO;
        self.imageView.hidden = NO;
        [self attach];""")

rep("""    [self layoutImage];
    self.imageView.hidden = NO;
    [self refreshImage];
    [self playPeekInAnimation];""",
    """    [self layoutImage];
    self.imageView.hidden = self->_dupHidden;
    [self refreshImage];
    if (!self->_dupHidden) [self playPeekInAnimation];""")

rep("""    self.wifiGlyphImage = nil;
    self->_lastWifiCaptureAt = 0.0;
    self->_lastFullAttachAt = 0.0;
    self.unionFrame = CGRectNull;
}""",
    """    self.wifiGlyphImage = nil;
    self->_lastWifiCaptureAt = 0.0;
    self->_lastFullAttachAt = 0.0;
    self.unionFrame = CGRectNull;
    self->_dupHidden = NO;
    /* 拆干净窗口级识别器与脉冲环，避免关闭 Duo 后残留只响应空白区域的识别器 */
    if (self->_windowTap) {
        UIView *tapView = self->_windowTap.view;
        if (tapView) [tapView removeGestureRecognizer:self->_windowTap];
        self->_windowTap = nil;
    }
    if (self->_tapRingLayer) {
        [self->_tapRingLayer removeAllAnimations];
        [self->_tapRingLayer removeFromSuperlayer];
        self->_tapRingLayer = nil;
    }
}""")

rep("""/* 从 collectRestoredGlyphsIn 收集到的""",
    """/* ------------------------------------------------------------------ */
/* 1.0.49 点击反馈：脉冲缩放 + 扩散环 + 触感（与 peek 解耦，必现）        */
/* ------------------------------------------------------------------ */

/* 窗口级 tap：系统识别器会取消视图 touches，只有窗口层的识别器能在
 * 「点状态栏回到顶部」同时识别时仍然回调；覆盖整个窗口，因此按几何位置过滤。 */
- (void)ensureWindowTapRecognizer {
    UIView *container = self.container;
    UIWindow *win = container ? container.window : nil;
    if (!win) return;
    if (self->_windowTap && self->_windowTap.view == win) return;
    if (self->_windowTap) {
        UIView *old = self->_windowTap.view;
        if (old) [old removeGestureRecognizer:self->_windowTap];
        self->_windowTap = nil;
    }
    if (!self->_tapProxy) {
        JBDuoTapProxy *proxy = [[JBDuoTapProxy alloc] init];
        proxy.bar = self;
        self->_tapProxy = proxy;
    }
    UITapGestureRecognizer *tap = [[UITapGestureRecognizer alloc]
                                   initWithTarget:self->_tapProxy
                                           action:JBDSel("jbDuoTap:")];
    tap.delegate = self;
    tap.cancelsTouchesInView = NO;
    tap.delaysTouchesBegan = NO;
    tap.delaysTouchesEnded = NO;
    [win addGestureRecognizer:tap];
    self->_windowTap = tap;
    JBDuoLog("duo window tap installed on %s", class_getName(win.class));
}

/* 轻点反馈：0.30s 缩放脉冲（1 → 0.86 → 1.06 → 1）+ 绿色扩散环 + 轻触感。
 * 只动 layer presentation，不改 model，动画结束自动回原状（无需 completion block）。 */
- (void)playTapPulse {
    if (!self.imageView) return;
    CALayer *layer = self.imageView.layer;
    if (!layer) return;
    [layer removeAnimationForKey:@"jbTapPulse"];
    CAKeyframeAnimation *pulse = [CAKeyframeAnimation animationWithKeyPath:@"transform.scale"];
    pulse.values = @[@1.0, @0.86, @1.06, @1.0];
    pulse.keyTimes = @[@0.0, @0.32, @0.68, @1.0];
    pulse.duration = 0.30;
    pulse.timingFunctions = @[
        [CAMediaTimingFunction functionWithName:kCAMediaTimingFunctionEaseOut],
        [CAMediaTimingFunction functionWithName:kCAMediaTimingFunctionEaseInEaseOut],
        [CAMediaTimingFunction functionWithName:kCAMediaTimingFunctionEaseOut]
    ];
    pulse.removedOnCompletion = YES;
    [layer addAnimation:pulse forKey:@"jbTapPulse"];
    [self playTapRing];
    @try {
        UIImpactFeedbackGenerator *gen = [[UIImpactFeedbackGenerator alloc]
                                          initWithStyle:UIImpactFeedbackStyleLight];
        [gen prepare];
        [gen impactOccurred];
    } @catch (__unused NSException *e) {
        /* 无 Taptic 的机型不影响动画 */
    }
}

/* 脉冲环：以图标中心为圆心，从环半径扩到 1.7 倍并淡出 0.30s */
- (void)playTapRing {
    UIView *container = self.container;
    if (!container || !self.imageView) return;
    CGFloat r0 = [self peekRingR0];
    if (!(r0 > 0.0) || !isfinite((double)r0)) return;
    CGFloat r1 = r0 * 1.7;
    CAShapeLayer *ring = self->_tapRingLayer;
    if (!ring) {
        ring = [CAShapeLayer layer];
        ring.fillColor = UIColor.clearColor.CGColor;
        ring.strokeColor = [UIColor colorWithRed:0.20 green:0.78 blue:0.35 alpha:1.0].CGColor;
        ring.lineWidth = 2.0;
        ring.zPosition = 998;
        ring.hidden = YES;
        self->_tapRingLayer = ring;
    }
    if (ring.superlayer != container.layer) {
        [ring removeFromSuperlayer];
        [container.layer addSublayer:ring];
    }
    CGPoint c = [self peekRingCenter];
    if (!isfinite((double)c.x) || !isfinite((double)c.y)) return;
    [ring removeAllAnimations];
    ring.transform = CATransform3DIdentity;
    ring.opacity = 0.0;
    ring.hidden = NO;
    ring.frame = CGRectMake(c.x - r1, c.y - r1, r1 * 2.0, r1 * 2.0);
    CGPathRef path = CGPathCreateWithEllipseInRect(
        CGRectMake(0.0, 0.0, r1 * 2.0, r1 * 2.0), NULL);
    if (!path) { ring.hidden = YES; return; }
    ring.path = path;
    CGPathRelease(path);
    CABasicAnimation *scale = [CABasicAnimation animationWithKeyPath:@"transform.scale"];
    scale.fromValue = @(r0 / r1);
    scale.toValue = @1.0;
    scale.duration = 0.30;
    scale.timingFunction = [CAMediaTimingFunction functionWithName:kCAMediaTimingFunctionEaseOut];
    scale.fillMode = kCAFillModeBackwards;
    scale.removedOnCompletion = YES;
    CABasicAnimation *fade = [CABasicAnimation animationWithKeyPath:@"opacity"];
    fade.fromValue = @0.55;
    fade.toValue = @0.0;
    fade.duration = 0.30;
    fade.timingFunction = [CAMediaTimingFunction functionWithName:kCAMediaTimingFunctionEaseOut];
    fade.fillMode = kCAFillModeBackwards;
    fade.removedOnCompletion = YES;
    [ring addAnimation:scale forKey:@"jbTapRingScale"];
    [ring addAnimation:fade forKey:@"jbTapRingFade"];
}

/* 从 collectRestoredGlyphsIn 收集到的""")

rep("""/* ------------------------------------------------------------------ */
/* 可点击的 Duo 图像视图：touchesEnded 判定 tap 走 target-action；       */""",
    """/* 窗口级 tap 的转发代理。UIGestureRecognizer 会强引用 target，若直接把 bar 当
 * target，窗口上的识别器会永久强持有 bar（状态栏实例被丢弃后既不释放也无法再匹配
 * 容器）。这里用一个持 weak 引用的小代理，识别器只强持有代理。 */
@interface JBDuoTapProxy : NSObject
@property (nonatomic, weak) id bar;
@end

@implementation JBDuoTapProxy
- (void)jbDuoTap:(id)sender {
    (void)sender;
    id bar = self.bar;
    if (!bar) return;
    SEL action = JBDSel("duoTapped");
    if (![bar respondsToSelector:action]) return;
    ((void (*)(id, SEL))objc_msgSend)(bar, action);
}
@end

/* ------------------------------------------------------------------ */
/* 可点击的 Duo 图像视图：touchesEnded 判定 tap 走 target-action；       */""")

rep("""- (BOOL)isDupHidden {
    return self->_dupHidden;
}""",
    """- (BOOL)isDupHidden {
    return self->_dupHidden;
}""")

rep("""- (void)duoTapped {
    if (!self.enabled || !self.imageView) return;""",
    """- (void)duoTapped {
    /* 重复挂载的 bar 位图已隐藏，不参与 peek，否则会单独露出另一路原生图标 */
    if (self->_dupHidden) return;
    if (!self.enabled || !self.imageView) return;""")

rep("""@interface JBDuoManager ()

@property (nonatomic, strong) NSHashTable<JBDuoBarView *> *bars;""",
    """@interface JBDuoManager ()

- (void)dedupeBars;
- (BOOL)preferredBar:(JBDuoBarView *)a over:(JBDuoBarView *)b;

@property (nonatomic, strong) NSHashTable<JBDuoBarView *> *bars;""")

rep("""    if (self.enabled) JBDuoPollCollect();
    for (JBDuoBarView *bar in self.bars.allObjects) {""",
    """    if (self.enabled) JBDuoPollCollect();
    @try { [self dedupeBars]; }
    @catch (NSException *e) { JBDuoLog("duo dedupe exception: %s", e.name.UTF8String ?: "?"); }
    for (JBDuoBarView *bar in self.bars.allObjects) {""")

rep("""- (void)setDuoEnabled:(BOOL)on {""",
    """/* 1.0.49 重影修复。真机现象：个别 App（系统分享面板 / 相册 / 部分弹层）里圆环会
 * 叠出半透明、错位几点的「第二个图标」，百分比 / WiFi / 信号点都成对出现。成因不是
 * 一个图标被画两次，而是此刻同时存在两个状态栏实例（SpringBoard 为卡片/过渡再建
 * 一个 STUIStatusBar，个别 App 还保留过渡快照状态栏），两个 bar 各自把 Duo 位图放在
 * 几乎重合的位置。这里按【屏幕坐标重叠面积】判定：重叠超过较小者的 20% 只留一个，
 * 另一个仅隐藏位图（继续隐藏它自己容器内的原生 glyph）。层级优先 key window →
 * windowLevel → 可见度（面积×alpha）。弹层关闭只剩一个状态栏时自动恢复。 */
- (void)dedupeBars {
    NSArray *bars = self.bars.allObjects;
    NSUInteger count = bars.count;
    if (count < 2) return;
    CGRect *frames = (CGRect *)calloc(count, sizeof(CGRect));
    unsigned char *hide = (unsigned char *)calloc(count, sizeof(unsigned char));
    if (!frames || !hide) { free(frames); free(hide); return; }

    for (NSUInteger i = 0; i < count; i++) {
        JBDuoBarView *bar = bars[i];
        frames[i] = CGRectNull;
        hide[i] = 0;
        @try {
            if (bar.enabled && bar.imageView && bar.imageView.superview)
                frames[i] = [bar iconFrameInWindow];
        } @catch (__unused NSException *e) { frames[i] = CGRectNull; }
    }

    for (NSUInteger i = 0; i < count; i++) {
        CGRect a = frames[i];
        if (CGRectIsNull(a) || a.size.width <= 1.0 || a.size.height <= 1.0) continue;
        for (NSUInteger j = i + 1; j < count; j++) {
            CGRect b = frames[j];
            if (CGRectIsNull(b) || b.size.width <= 1.0 || b.size.height <= 1.0) continue;
            if (!CGRectIntersectsRect(a, b)) continue;
            CGRect inter = CGRectIntersection(a, b);
            double ia = (double)inter.size.width * (double)inter.size.height;
            double minArea = fmin((double)a.size.width * (double)a.size.height,
                                  (double)b.size.width * (double)b.size.height);
            if (!(minArea > 0.0) || ia / minArea < 0.20) continue;
            JBDuoBarView *a2 = bars[i], *b2 = bars[j];
            BOOL aWins = [self preferredBar:a2 over:b2];
            hide[aWins ? j : i] = 1;
            static int s_dedupeLogged = 0;
            if (s_dedupeLogged < 24) {
                s_dedupeLogged++;
                UIView *lost = aWins ? b2.container : a2.container;
                UIView *keep = aWins ? a2.container : b2.container;
                JBDuoLog("duo dedupe overlap=%.0f%% hide=%s keep=%s",
                         ia / minArea * 100.0,
                         lost ? class_getName(lost.class) : "(nil)",
                         keep ? class_getName(keep.class) : "(nil)");
            }
        }
    }

    for (NSUInteger i = 0; i < count; i++) {
        JBDuoBarView *bar = bars[i];
        @try {
            BOOL want = hide[i] ? YES : NO;
            /* 被判定重复的 bar 只隐藏位图，它继续隐藏自己容器内的原生 glyph，
             * 否则那一路原生电池/WiFi 会从 Duo 底下冒出来。 */
            if ([bar isDupHidden] != want) [bar setDupHidden:want];
        } @catch (__unused NSException *e) {}
    }
    free(frames);
    free(hide);
}

/* 重叠时决定谁显示：先比可见度，再比 windows */
- (BOOL)preferredBar:(JBDuoBarView *)a over:(JBDuoBarView *)b {
    double va = [a duoVisibilityScore], vb = [b duoVisibilityScore];
    if (fabs(va - vb) > 1.0) return va > vb;
    UIWindow *wa = a.container ? a.container.window : nil;
    UIWindow *wb = b.container ? b.container.window : nil;
    if (wa && !wb) return YES;
    if (!wa && wb) return NO;
    if (wa && wb) {
        if (wa.isKeyWindow != wb.isKeyWindow) return wa.isKeyWindow;
        if (wa.windowLevel != wb.windowLevel) return wa.windowLevel > wb.windowLevel;
    }
    /* 同轮结果必须确定，否则两个 bar 会每秒互相抢显示权 */
    return ((unsigned long)(void *)a) <= ((unsigned long)(void *)b);
}

- (void)setDuoEnabled:(BOOL)on {""")

rep("""    JBDuoBarView *bar = objc_getAssociatedObject(container, &JBDuoBarKey);
    if (!bar) {""",
    """    /* 1.0.49：状态栏容器可能嵌套（STUIStatusBar 根 + 内部同类子容器）。旧实现按每个
     * 容器各建一个 bar，两个 bar 遍历同一棵子树、位图放在几乎同一位置 → 重影。
     * 这里先在已有 bar 里按祖先关系合并，避免再建第二个。 */
    for (JBDuoBarView *existing in self.bars.allObjects) {
        UIView *ec = existing.container;
        if (!ec || ec == container || !existing.enabled) continue;
        UIView *v = container.superview;
        BOOL containerInside = NO;
        for (int i = 0; v && i < 32; i++, v = v.superview) {
            if (v == ec) { containerInside = YES; break; }
        }
        if (containerInside) {
            existing.anchor = anchor;
            [existing attach];
            JBDuoLog("duo nested anchor skipped container=%s by bar=%s",
                     class_getName(container.class), class_getName(ec.class));
            return;
        }
        /* 反向：新容器是已有 bar 容器的祖先 → 把已有 bar 迁到外层（内层先 teardown
         * 才能精确恢复它隐藏过的原生 glyph），避免内外两个 bar 位图错位叠加 */
        UIView *w = ec.superview;
        BOOL barInside = NO;
        for (int i = 0; w && i < 32; i++, w = w.superview) {
            if (w == container) { barInside = YES; break; }
        }
        if (barInside) {
            JBDuoLog("duo migrate bar %s -> %s",
                     class_getName(ec.class), class_getName(container.class));
            @try { [existing teardown]; }
            @catch (__unused NSException *e) {}
            objc_setAssociatedObject(ec, &JBDuoBarKey, nil, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
            existing.container = container;
            existing.anchor = anchor;
            objc_setAssociatedObject(container, &JBDuoBarKey, existing,
                                    OBJC_ASSOCIATION_RETAIN_NONATOMIC);
            [existing attach];
            return;
        }
    }

    JBDuoBarView *bar = objc_getAssociatedObject(container, &JBDuoBarKey);
    if (!bar) {""")

rep("""    bar.anchor = anchor;
    [bar attach];
}""",
    """    bar.anchor = anchor;
    [bar attach];
    /* 新 bar 可能与其他窗口的状态栏实例重叠，立即判一次，避免肉眼可见的 1 秒双图标 */
    @try { [self dedupeBars]; }
    @catch (__unused NSException *e) {}
}""")

io.open(p, 'w', encoding='utf-8').write(s)
print('patched', p, len(s), 'bytes')

def bump_text(rel, old, new, count=1):
    fp = ROOT / rel
    t = io.open(fp, encoding='utf-8').read()
    assert t.count(old) == count, '版本串缺失：%s' % rel
    io.open(fp, 'w', encoding='utf-8').write(t.replace(old, new))

bump_text('control', 'Version: 1.0.48', 'Version: 1.0.49')
bump_text('layout/Library/PreferenceBundles/JiboBatteryIcon.bundle/Info.plist',
          '<string>1.0.48</string>', '<string>1.0.49</string>', 2)
bump_text('src/JBTweak.m', 'ver=1.0.48 ====', 'ver=1.0.49 ====')
bump_text('src/JBTweak.m', '季伯状态栏 1.0.48 已注入 SpringBoard',
          '季伯状态栏 1.0.49 已注入 SpringBoard')

import plistlib
rp = ROOT / 'layout/Library/PreferenceBundles/JiboBatteryIcon.bundle/Root.plist'
with open(rp, 'rb') as fh:
    obj = plistlib.load(fh)
hits = 0
for item in obj.get('items', []):
    for key in ('label', 'title'):
        v = item.get(key)
        if isinstance(v, str) and '1.0.48' in v:
            item[key] = v.replace('1.0.48', '1.0.49')
            hits += 1
assert hits >= 1, 'Root.plist 组头版本串缺失'
with open(rp, 'wb') as fh:
    plistlib.dump(obj, fh, fmt=plistlib.FMT_BINARY)

print('version bumped to 1.0.49')