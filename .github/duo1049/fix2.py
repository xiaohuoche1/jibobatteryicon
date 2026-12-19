#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""1.0.49 fix2：修掉 ARC 硬错误。

patch.b64 里 preferredBar 用 `(void *)bar` 把 ObjC 对象指针转成整数做稳定排序，
ARC 下这是编译期错误：
    cast of Objective-C pointer type 'JBDuoBarView *' to C pointer type 'void *'
    requires a bridged cast
改为「创建序号」比较：给 JBDuoBarView 加 NSUInteger seq，init 里自增赋值，
比较器用 a.seq <= b.seq，语义相同（同轮结果确定、不会互抢显示权），且不碰指针。
另外删掉 ARC 下不该手写的 dealloc（_peekStepTimer 会自己 retain target，
容器释放前必然已触发或被 teardown 取消，留着反而是隐患）。
"""
import io, sys, pathlib

ROOT = pathlib.Path(sys.argv[1] if len(sys.argv) > 1 else '.')
p = ROOT / 'src' / 'JBDuoBarView.m'
s = io.open(p, encoding='utf-8').read()

if 'a.seq <= b.seq' in s:
    print('fix2 already applied, skip')
    raise SystemExit(0)


def rep(old, new, count=1):
    global s
    n = s.count(old)
    assert n == count, '期望 %d 次，实际 %d 次：\n%s' % (count, n, old[:120])
    s = s.replace(old, new)


# 1) 属性：加创建序号
rep("""@property (nonatomic, assign) JBDuoState lastDrawn;
@property (nonatomic, assign) BOOL enabled;""",
    """@property (nonatomic, assign) JBDuoState lastDrawn;
@property (nonatomic, assign) BOOL enabled;
/* 1.0.49：创建序号。重叠择一用它排序，避免 ARC 下把对象指针转整数。 */
@property (nonatomic, assign) NSUInteger seq;""")

# 2) init 里赋值
rep("""        _container = container;
        _unionFrame = CGRectNull;""",
    """        static NSUInteger s_duoBarSeq = 0;
        _seq = ++s_duoBarSeq;
        _container = container;
        _unionFrame = CGRectNull;""")

# 3) 比较器：改用序号
rep("""    /* 同轮结果必须确定，否则两个 bar 会每秒互相抢显示权 */
    return ((unsigned long)(void *)a) <= ((unsigned long)(void *)b);""",
    """    /* 同轮结果必须确定，否则两个 bar 会每秒互相抢显示权。
     * 用创建序号排序：ARC 下对象指针不能直接转成整数（需要 __bridge）。 */
    return a.seq <= b.seq;""")

# 4) 删掉手写 dealloc（ARC 下不该手动释放 ivar）
rep("""/* 容器被系统丢弃后兜底停掉串行 timer，避免残留动画操作已移除的视图树 */
- (void)dealloc {
    [self->_peekStepTimer invalidate];
    self->_peekStepTimer = nil;
    [self->_tapRingLayer removeAllAnimations];
}

""", "")

io.open(p, 'w', encoding='utf-8').write(s)
print('fix2 applied:', p, len(s), 'bytes')