/*
 * JBDuoDraw.h — 季伯状态栏 · iPhone Duo 三合一圆形图标绘制层
 *
 * 视觉权威：Duo图标/duo_render.py（官方线稿最小二乘拟合，IoU 0.90）
 *           Duo图标/duo_enhance_preview.py（原装骨架 + 增强形态，16 态预览）
 *
 * 组成（原装骨架，与 iPhone Duo 外屏右上角一致）：
 *   - C 形电量环（底部开口、圆头端点），电量按比例填充；
 *   - 居中 WiFi 三弧 + 水滴（按真实 WiFi 格数从内向外点亮）；
 *   - 底部 4 个信号圆点（从左到右按格数点亮）。
 * 可选增强（全部可开关，默认保持原装极简）：
 *   - 电量数字：关闭 / 环顶缺口 / 环内居中；
 *   - 充电闪电 + 状态配色（充电绿 / 省电黄 / 低电红）；
 *   - 无 WiFi 时显示网络制式（5G/4G/LTE）；
 *   - 点击展开详细布局（expanded，由视图层在 3 秒自动收缩期间置 1）。
 *
 * 纯 C + CoreGraphics + CoreText，SpringBoard dylib 与 PreferenceBundles dylib
 * 共同编译（与 JBWifiDraw / JBCellularDraw 同构），可在 GHA macOS runner 上
 * 用 tools/render_duo_native.c 直接渲染 PNG 自检（Linux 本地无 CoreGraphics）。
 *
 * 安全规范：所有半径/尺寸经 finite 与正值校验，圆角统一 clamp，防真机
 *           _CGHandleAssert -> SIGABRT（与 JBWifiDraw 同一规范）。
 */
#ifndef JBDuoDraw_h
#define JBDuoDraw_h

#include <CoreGraphics/CoreGraphics.h>

#ifdef __cplusplus
extern "C" {
#endif

/* 电量数字位置 */
#define JB_DUO_NUM_OFF     0   /* 不显示数字（原装极简，默认） */
#define JB_DUO_NUM_RING    1   /* 环顶缺口内（最接近竞品截图 / 电池环上） */
#define JB_DUO_NUM_CENTER  2   /* 环内居中（WiFi 缩小上移，大数字居中） */

/* 外观风格（JBDuoPrefs.style）：0=经典原装圆环（默认），1=液态玻璃（半透明玻璃
 * 圆盘 + 顶部高光 + 青绿渐变电量弧 + 纤细环宽/信号点；CoreGraphics 质感模拟，
 * 非系统级实时背景模糊）。 */
#define JB_DUO_STYLE_CLASSIC   0
#define JB_DUO_STYLE_GLASS     1
#define JB_DUO_STYLE_MINIMAL   2   /* 极简细线：细环/细WiFi/小点，单色留白 */
#define JB_DUO_STYLE_SEGMENT   3   /* 分段电量格：电量弧分 14 个短块按格点亮 */
#define JB_DUO_STYLE_CANDY     4   /* 糖果渐变：粉-紫-蓝多色渐变弧 */
#define JB_DUO_STYLE_ENERGY    5   /* 能量光效：深色辉光 + 多层发光 */
#define JB_DUO_STYLE_DASHBOARD 6   /* 精密仪表盘：刻度外环 + 多层细环 */

/* 运行时状态快照：由 JBTweak.m 的电池/WiFi/信号/蜂窝 hook 采集后写入，
 * 绘制层只读。字段全部为值类型，主线程读写，结构体整体赋值即可。 */
typedef struct {
    int valid;          /* 1=已采集到至少一次真实状态 */
    int batteryPct;     /* 电量 0..100 */
    int charging;       /* 1=充电中 */
    int lowPower;       /* 1=低电量模式 */
    int wifiOn;         /* 1=WiFi 开启（含已连接） */
    int wifiBars;       /* WiFi 格数 0..3 */
    int cellBars;       /* 主卡（数据卡）蜂窝信号格数 0..4（已点亮） */
    int cellTotal;      /* 信号点总数（默认 4） */
    int cellBars2;      /* 副卡信号格数 0..4；dualSim=1 时即使为 0 也画 8 点（副卡未点亮） */
    int dualSim;        /* 1=双卡机（STStatusBarData.secondaryCellularEntry 启用），底部画 8 点；0=单卡画 4 点 */
    char netType[16];   /* 主卡制式 UTF-8："5G"/"4G"/"LTE"/""（空=不显示） */
    char netType2[16];  /* 副卡制式（预留，首版不绘制） */
    int airplane;       /* 1=飞行模式（airplaneModeEntry 启用），环心画飞机剪影 */
    int dark;           /* 1=深色背景用白图标；0=浅色背景用黑图标 */
    int vpn;            /* 1=VPN 连接中（vpnEntry 启用/状态栏 VPN 视图可见），WiFi 与 5G 染系统蓝 */
} JBDuoState;

/* 绘制偏好：由 JBTweak.m 读偏好域 local.jibo.batteryicon 后填充。
 * 绘制层不直接读 CFPreferences，保证可在命令行自检器 / Prefs 预览复用。 */
typedef struct {
    double scale;       /* 整体缩放倍率 0.5..1.5（默认 1.0） */
    double offX;       /* 整体水平偏移（pt，正=向右，默认 0） */
    double offY;        /* 整体垂直偏移（pt，正=向下，默认 0） */
    double centerX;     /* 中心图标（WiFi/数字/闪电/制式）水平偏移 pt */
    double centerY;     /* 中心图标垂直偏移 pt（正=向下） */
    int numPos;         /* JB_DUO_NUM_*（默认 OFF，原装极简） */
    double fontScale;   /* 数字字号倍率 0.7..1.5（默认 1.0） */
    int bolt;           /* 1=充电时显示闪电（默认 0） */
    int stateColor;     /* 1=环/闪电按状态着色（绿/黄/红，默认 0=统一前景色） */
    int netType;        /* 1=无 WiFi 时显示制式（默认 0） */
    int expanded;       /* 预留：强制居中大数字布局（命令行自检器使用）；SB 视图层恒置 0 */
    int adaptive;       /* 旧字段：1=跟随深浅自适应（保留兼容迁移）；0=固定近黑 */
    int colorMode;      /* 颜色模式：0=自适应(跟随 dark) 1=固定白 2=固定黑（旧值3自定义已下线，读取侧归并0） */
    int airplane;       /* 1=飞行模式时环心显示飞机剪影（默认 1） */
    int style;          /* JB_DUO_STYLE_*：0经典 1玻璃 2极简 3分段 4糖果 5能量 6仪表 */
    /* ---- 1.0.47 同号追加：细节增强（默认全 0，老用户外观零变化） ---- */
    int dotShape;       /* 信号点形态：0 圆点（默认）/1 竖条 /2 菱形 /3 竖线 */
    int dotColor;       /* 1=信号点按信号强度变色（满格绿/中黄/弱红） */
    int boltBadge;      /* 1=充电闪电外加圆形徽章底 */
    int wifiThin;       /* 1=WiFi 用细线（线宽 27→20） */
    int wifiColor;      /* 1=WiFi 按格数变色（1格红/2格黄/3格绿） */
    int numColor;       /* 1=电量数字按电量变色（≤20红/≤30黄/其余前景色） */
    int numPct;         /* 1=环顶/环内数字追加百分号 */
    int gapSize;        /* 环顶缺口档位：0 小 /1 默认(232..308) /2 大（仅 RING 模式） */
    /* ---- 1.0.50 同号追加 ---- */
    double sweepPhase;  /* 充电扫光相位 0..1（视图层按时间推进；0 表示不画） */
    int chargeSweep;    /* 1=充电时绘制环上扫光（默认 1） */
} JBDuoPrefs;

/* 全局状态快照（JBTweak 写，绘制读）。 */
void JBDuoStateUpdate(const JBDuoState *s);
JBDuoState JBDuoStateGet(void);

/* 1.0.46 飞行模式切换静默窗口：air 0↔1 变化时由采集层设置截止时间（CFAbsoluteTime
 * 秒）。窗口内视图层暂停 walk/attach 等对系统状态栏视图树的遍历与修改，避开
 * STUIStatusBar item（Airplane/WiFi/Cellular）增删重建的竞态——真机反馈"控制中心
 * 快速点飞行模式数次会自动注销/进安全模式"的核心缓解。窗口外自动恢复。 */
void JBDuoSetAirQuiet(double untilAbs);
int  JBDuoAirQuiet(void);

/* 一份默认偏好（原装极简：无数字/闪电/配色/制式，整体 100%）。 */
JBDuoPrefs JBDuoDefaultPrefs(void);

/* 在给定 rect 内等比居中绘制（调用方负责 CTM；内部自行 save/restore）。
 * st/pf 传 NULL 时分别使用全局快照 / 默认偏好。 */
void JBDuoDraw(CGContextRef ctx, CGRect rect,
               const JBDuoState *st, const JBDuoPrefs *pf);

/* 渲染成 RGBA 位图（SB UIImageView / 设置页预览共用）。
 * wPt/hPt 为 pt 尺寸，scale 通常取 [UIScreen scale]（SB 侧 JBPixelScale）。
 * 返回的 CGImage 由调用方 CGImageRelease。 */
CGImageRef JBDuoCreateImage(double wPt, double hPt, double scale,
                             const JBDuoState *st, const JBDuoPrefs *pf);

/* 1.0.47 检测 WiFi 快照是否为「透明背景 + 笔画形状」的可蒙版图标。
 * 无 alpha 通道、或像素几乎全不透明（第三方插件的不透明方形图标/黑底块、误捕到
 * 不透明容器）时返回 0，调用方应回退内置矢量 WiFi，避免 ClipToMask 把整个矩形
 * 染成实心黑块。可选输出 opaque/transparent 像素占比与 CGImageAlphaInfo（供日志）。
 * 检测上下文创建失败时保守返回 1（不误杀正常快照）。 */
int JBDuoWifiSnapshotValid(CGImageRef img, double *opaqueRatio,
                           double *transparentRatio, int *alphaInfo);

/* 1.0.46：带第三方 WiFi 图标快照的渲染。wifiGlyph 为系统 WiFi glyph 在被隐藏前
 * 捕获的快照 CGImage（取其 alpha 作蒙版），非 NULL 时环心 WiFi 用它按 Duo 主题色
 * 染色绘制（形状跟随任意第三方 WiFi 图标插件：替换 image / layer.contents /
 * drawRect / 子视图均生效）；NULL 时回退内置矢量 WiFi。调用方持有 CGImage，
 * 本函数同步绘制期间有效，不做跨调用持有。 */
CGImageRef JBDuoCreateImageWithWifi(double wPt, double hPt, double scale,
                                    const JBDuoState *st, const JBDuoPrefs *pf,
                                    CGImageRef wifiGlyph);

#ifdef __cplusplus
}
#endif

#endif /* JBDuoDraw_h */
