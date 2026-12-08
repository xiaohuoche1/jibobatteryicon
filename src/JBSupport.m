#import "JBBridge.h"
#include <stdlib.h>

/* 运行时建自定义格子类（类数据不能落进 arm64e 旧 ABI 镜像，否则 readClass SIGBUS） */
extern int JBCellsInstall(void);
void JBSGridHookInstall(void);
void JBSweepCells(id controller);
static void JBSQueueSweep(id controller);

/* Preferences-side bridge.
 * 0.3.0: Preferences does no UIKit / CoreFoundation string work at all. On
 * 0.2.0 the QQ handler crashed inside CFStringGetLength (PAC-style SIGBUS) the
 * moment it handed a string from this dylib to NSURL, so the settings rows now
 * only post plain C-level Darwin notifications. SpringBoard's tweak (already
 * proven to load, hook and draw on this device) picks them up and does the UI.
 */
#import <objc/runtime.h>
#import <objc/message.h>
#import <Foundation/Foundation.h>
#import <CoreFoundation/CoreFoundation.h>
#import <math.h>
#include <notify.h>
#include <stdarg.h>
#include <stdio.h>
#include <time.h>
#include <unistd.h>
#include <string.h>

static const char JBSLogPath[]="/var/mobile/Library/Logs/JiboBatteryIcon.log";
static const char JBSQQNote[]="local.jibo.batteryicon/qq";
static const char JBSSponsorNote[]="local.jibo.batteryicon/sponsor";
static const char JBSChangedNote[]="local.jibo.batteryicon/changed";
static const char JBSDomain[]="local.jibo.batteryicon";

static void JBSLog(const char *format,...) {
 FILE *file=fopen(JBSLogPath,"a");
 if(!file) return;
 time_t now=time(NULL);
 struct tm stamp;
 localtime_r(&now,&stamp);
 fprintf(file,"%04d-%02d-%02d %02d:%02d:%02d [prefs] ",stamp.tm_year+1900,stamp.tm_mon+1,stamp.tm_mday,stamp.tm_hour,stamp.tm_min,stamp.tm_sec);
 va_list args; va_start(args,format); vfprintf(file,format,args); va_end(args);
 fputc('\n',file); fclose(file);
}

static BOOL JBSIsKindOf(Class cls,const char *name) {
 for(Class walk=cls;walk;walk=class_getSuperclass(walk))
  if(strcmp(class_getName(walk),name)==0) return YES;
 return NO;
}

static void JBSPost(const char *note,const char *label) {
 int status=notify_post(note);
 JBSLog("%s tap status=%d",label,status);
}

static void JBSSponsorAction(id target,SEL command,id sender) {
 (void)command;(void)sender;
 JBSLog("sponsor tap target=%s",object_getClassName(target));
 JBSPost(JBSSponsorNote,"sponsor");
}

static void JBSGroupAction(id target,SEL command,id sender) {
 (void)command;(void)sender;
 JBSLog("qq tap target=%s",object_getClassName(target));
 JBSPost(JBSQQNote,"qq");
}


/* ---- 1.0.15 步进微调：设置页自己改偏好值再通知 SpringBoard ---------------
 * 规则不变：这里不建 ObjC 类、不把 ObjC 字符串交给 CoreFoundation，全部走
 * C 字符串 + CFStringCreateWithCString，最后只用 msgSend 调一次 reloadSpecifiers。
 */
static double JBSReadNumber(const char *key,double fallback) {
 CFStringRef k=CFStringCreateWithCString(NULL,key,kCFStringEncodingUTF8);
 CFStringRef domain=CFStringCreateWithCString(NULL,JBSDomain,kCFStringEncodingUTF8);
 double result=fallback;
 if(k && domain) {
  CFPropertyListRef value=CFPreferencesCopyAppValue(k,domain);
  if(value) {
   if(CFGetTypeID(value)==CFStringGetTypeID()) {
    char buffer[40];
    if(CFStringGetCString((CFStringRef)value,buffer,sizeof buffer,kCFStringEncodingUTF8)) {
     char *end=NULL; double parsed=strtod(buffer,&end);
     if(end && *end=='\0' && isfinite(parsed)) result=parsed;
    }
   } else if(CFGetTypeID(value)==CFNumberGetTypeID()) {
    double parsed=0;
    if(CFNumberGetValue((CFNumberRef)value,kCFNumberDoubleType,&parsed) && isfinite(parsed)) result=parsed;
   }
   CFRelease(value);
  }
 }
 if(k) CFRelease(k);
 if(domain) CFRelease(domain);
 return result;
}
static void JBSWriteNumber(const char *key,double number) {
 char text[40];
 snprintf(text,sizeof text,"%.2f",number);
 size_t len=strlen(text);
 while(len>1 && text[len-1]=='0') text[--len]='\0';
 if(len>1 && text[len-1]=='.') text[--len]='\0';
 CFStringRef k=CFStringCreateWithCString(NULL,key,kCFStringEncodingUTF8);
 CFStringRef domain=CFStringCreateWithCString(NULL,JBSDomain,kCFStringEncodingUTF8);
 CFStringRef value=CFStringCreateWithCString(NULL,text,kCFStringEncodingUTF8);
 if(k && domain && value) {
  CFPreferencesSetAppValue(k,value,domain);
  CFPreferencesAppSynchronize(domain);
 }
 if(value) CFRelease(value);
 if(k) CFRelease(k);
 if(domain) CFRelease(domain);
 JBSLog("write %s=%s",key,text);
}
/* 只声明，不实现：拿到 reloadSpecifiers 的方法签名，避免函数指针强转 */
@interface NSObject (JBSReloadRows)
- (void)reloadSpecifiers;
@end
/* 同理只声明不实现：拿到 title / UTF8String 的签名，避免函数指针强转 */
@interface NSObject (JBSTitleBits)
- (id)title;
- (const char *)UTF8String;
@end
static void JBSReloadRows(id target) {
 SEL reload=sel_registerName("reloadSpecifiers");
 if(!target || !reload) return;
 if([target respondsToSelector:reload]) [target reloadSpecifiers];
}
static void JBSWriteInt(const char *key,int value) {
 CFStringRef k=CFStringCreateWithCString(NULL,key,kCFStringEncodingUTF8);
 CFStringRef domain=CFStringCreateWithCString(NULL,JBSDomain,kCFStringEncodingUTF8);
 if(k && domain) {
  int raw=value;
  CFNumberRef number=CFNumberCreate(NULL,kCFNumberIntType,&raw);
  if(number) {
   CFPreferencesSetAppValue(k,number,domain);
   CFPreferencesAppSynchronize(domain);
   CFRelease(number);
  }
 }
 if(k) CFRelease(k);
 if(domain) CFRelease(domain);
 JBSLog("write %s=%d",key,value);
}
static void JBSAdjust(const char *key,double delta,double low,double high,double fallback) {
 double current=JBSReadNumber(key,fallback);
 double next=current+delta;
 if(next<low) next=low;
 if(next>high) next=high;
 if(fabs(next-current)<0.0005) return;
 JBSWriteNumber(key,next);
}

static void JBSStepAction(id target,SEL command,id sender) {
 (void)sender;
 const char *name=sel_getName(command);
 if(strcmp(name,"jbBattery014Left:")==0) JBSAdjust("OffsetX",-0.1,-40.0,40.0,0.0);
 else if(strcmp(name,"jbBattery014Right:")==0) JBSAdjust("OffsetX",0.1,-40.0,40.0,0.0);
 else if(strcmp(name,"jbBattery014Up:")==0) JBSAdjust("OffsetY",0.1,-40.0,40.0,4.3);
 else if(strcmp(name,"jbBattery014Down:")==0) JBSAdjust("OffsetY",-0.1,-40.0,40.0,4.3);
 else if(strcmp(name,"jbBattery014FontMinus:")==0) JBSAdjust("FontCap",-0.2,7.5,9.5,8.9);
 else if(strcmp(name,"jbBattery014FontPlus:")==0) JBSAdjust("FontCap",0.2,7.5,9.5,8.9);
 JBSLog("step %s",name);
 notify_post(JBSChangedNote);
 JBSReloadRows(target);
}

static void JBSResetAction(id target,SEL command,id sender) {
 (void)command;(void)sender;
 JBSWriteNumber("OffsetX",0.0);
 JBSWriteNumber("OffsetY",4.3);
 JBSWriteNumber("FontCap",8.9);
 JBSWriteNumber("BatteryScale",1.0);
 JBSWriteNumber("SignalScale",1.0);
 JBSWriteNumber("AnimSpeed",1.0);
 JBSWriteInt("IconShape",0);
 JBSWriteInt("Theme",0);
 JBSWriteInt("StrokeWeight",1);
 JBSWriteInt("SignalShape",0);
 JBSWriteInt("SignalMode",-1);
 notify_post(JBSChangedNote);
 JBSReloadRows(target);
}

/* 选项子页（PSListItemsController）写完值不一定发通知，这里在「我们自己的页面」
 * 重新出现时补发一次。标题用 C 字符串比较，避免把 ObjC 字面量交给 CoreFoundation。 */
static IMP JBSOrigWillAppear;
/* 1.0.30 自定义格子控件要拿它弹输入框 / 刷新页面；assign，不持有 */
static __unsafe_unretained id JBSController;
static BOOL JBSIsOurPage(id self) {
 if(![self respondsToSelector:sel_registerName("title")]) return NO;
 id title=[self title];
 Class stringClass=objc_getClass("NSString");
 if(!stringClass || ![title isKindOfClass:stringClass]) return NO;
 const char *text=[title UTF8String];
 if(!text) return NO;
 static const char *titles[]={"季伯电池图标","图标形状","填充颜色","描边粗细","弹窗停留时长"};
 for(unsigned i=0;i<sizeof(titles)/sizeof(titles[0]);i++)
  if(strcmp(text,titles[i])==0) return YES;
 return NO;
}
static void JBSWillAppear(id self,SEL command,BOOL animated) {
 /* 保险：万一原始 IMP 被记成了自己，绝不再调一次，否则无限递归直到爆栈 */
 if(JBSOrigWillAppear && JBSOrigWillAppear!=(IMP)JBSWillAppear)
  ((void(*)(id,SEL,BOOL))JBSOrigWillAppear)(self,command,animated);
 if(JBSIsOurPage(self)) {
  JBSController=self;
  notify_post(JBSChangedNote);
  /* 从选项页返回时刷新一次，让链接行右边的当前值跟着更新 */
  JBSReloadRows(self);
  JBSQueueSweep(self);
  JBSLog("page appear -> notify+reload");
 }
}
static void JBSInstallSwizzle(Class cls) {
 /* 1.0.17：这里只装一次。构造器 + 1/3/8 秒三次重试都会调 JBSInstall，
  * 第二次进来时方法已经是 JBSWillAppear，再"保存原始实现"就把自己存成了
  * 原始实现，点开设置页立刻无限递归爆栈（Preferences-2026-12-04-215828 那条崩）。 */
 static BOOL installed=NO;
 if(installed) return;
 SEL sel=sel_registerName("viewWillAppear:");
 Method method=class_getInstanceMethod(cls,sel);
 if(!method) {JBSLog("swizzle: viewWillAppear missing");return;}
 IMP original=method_getImplementation(method);
 if(original==(IMP)JBSWillAppear) {installed=YES;JBSLog("swizzle: already ours, skip");return;}
 if(class_addMethod(cls,sel,(IMP)JBSWillAppear,method_getTypeEncoding(method))) {
  JBSOrigWillAppear=original;
 } else {
  IMP previous=method_setImplementation(method,(IMP)JBSWillAppear);
  if(!previous||previous==(IMP)JBSWillAppear) {
   method_setImplementation(method,original);
   JBSLog("swizzle: refused, original unknown");
   return;
  }
  JBSOrigWillAppear=previous;
 }
 installed=YES;
 JBSLog("swizzle: viewWillAppear installed once");
}
/* ---- 1.0.18 选项子页：一行一个值，点完写偏好、发通知、自动返回 -------------
 * 原先用 PSListItemsController，在这台机器的 Preferences 上整页渲染成空白，
 * 改成普通 PSButtonCell（赞助按钮同款，确定能显示），每个按钮绑一个选择器。
 */
typedef struct { const char *selector; const char *key; int value; } JBSChoice;
static const JBSChoice JBSChoices[] = {
 {"jbBattery014Shape0:","IconShape",0}, {"jbBattery014Shape1:","IconShape",1},
 {"jbBattery014Shape2:","IconShape",2}, {"jbBattery014Shape3:","IconShape",3},
 {"jbBattery014Shape4:","IconShape",4},
 {"jbBattery014Shape5:","IconShape",5}, {"jbBattery014Shape6:","IconShape",6},
 {"jbBattery014Shape7:","IconShape",7},
 {"jbBattery014Shape8:","IconShape",8}, {"jbBattery014Shape9:","IconShape",9},
 {"jbBattery014Theme0:","Theme",0}, {"jbBattery014Theme1:","Theme",1},
 {"jbBattery014Theme2:","Theme",2}, {"jbBattery014Theme3:","Theme",3},
 {"jbBattery014Theme4:","Theme",4},
 {"jbBattery014Theme5:","Theme",5},
 {"jbBattery014Stroke0:","StrokeWeight",0}, {"jbBattery014Stroke1:","StrokeWeight",1},
 {"jbBattery014Stroke2:","StrokeWeight",2},
};
static void JBSSetChoiceAction(id target,SEL command,id sender) {
 (void)sender;
 const char *name=sel_getName(command);
 for(unsigned i=0;i<sizeof(JBSChoices)/sizeof(JBSChoices[0]);i++) {
  if(strcmp(name,JBSChoices[i].selector)!=0) continue;
  JBSWriteInt(JBSChoices[i].key,JBSChoices[i].value);
  notify_post(JBSChangedNote);
  JBSLog("choice %s=%d",JBSChoices[i].key,JBSChoices[i].value);
  JBSReloadRows(target);
  return;
 }
 JBSLog("choice: unknown selector %s",name);
}

static void JBSInstall(void) {
 Class cls=objc_getClass("PSListController");
 if(!cls || !JBSIsKindOf(cls,"UIViewController")) {JBSLog("install: PSListController missing");return;}
 BOOL sponsor=class_addMethod(cls,sel_registerName("jbBattery014Sponsor:"),(IMP)JBSSponsorAction,"v@:@");
 BOOL group=class_addMethod(cls,sel_registerName("jbBattery014QQ:"),(IMP)JBSGroupAction,"v@:@");
 const char *steps[]={"jbBattery014Left:","jbBattery014Right:","jbBattery014Up:","jbBattery014Down:",
                      "jbBattery014FontMinus:","jbBattery014FontPlus:"};
 int added=0;
 for(unsigned i=0;i<sizeof(steps)/sizeof(steps[0]);i++)
  if(class_addMethod(cls,sel_registerName(steps[i]),(IMP)JBSStepAction,"v@:@")) added++;
 BOOL reset=class_addMethod(cls,sel_registerName("jbBattery014Reset:"),(IMP)JBSResetAction,"v@:@");
 int choices=0;
 for(unsigned i=0;i<sizeof(JBSChoices)/sizeof(JBSChoices[0]);i++)
  if(class_addMethod(cls,sel_registerName(JBSChoices[i].selector),(IMP)JBSSetChoiceAction,"v@:@")) choices++;
 int cells=JBCellsInstall();
 JBSGridHookInstall();
 JBSLog("install: cells=%d",cells);
 JBSLog("install: sponsor=%d qq=%d steps=%d reset=%d choices=%d",(int)sponsor,(int)group,added,(int)reset,choices);
 JBSInstallSwizzle(cls);
}

static void JBSSweep(void *context) {
 id controller=(__bridge id)context;
 @autoreleasepool { JBSweepCells(controller); }
}
static void JBSQueueSweep(id controller) {
 if(!controller) return;
 const int64_t delays[]={0,150,600};
 for(unsigned i=0;i<sizeof(delays)/sizeof(delays[0]);i++)
  dispatch_after_f(dispatch_time(DISPATCH_TIME_NOW,delays[i]*NSEC_PER_MSEC),
                   dispatch_get_main_queue(),(void *)CFBridgingRetain(controller),JBSSweep);
}
static void JBSInstallRetry(void *context) {
 (void)context;
 @autoreleasepool { JBSInstall(); }
}

static void JBSupportInitializeOnMain(void *context) {
 (void)context;
 @autoreleasepool {
  JBSInstall();
  const int delays[]={1,3,8};
  for(unsigned i=0;i<sizeof(delays)/sizeof(delays[0]);i++)
   dispatch_after_f(dispatch_time(DISPATCH_TIME_NOW,(int64_t)delays[i]*NSEC_PER_SEC),dispatch_get_main_queue(),NULL,JBSInstallRetry);
 }
}

__attribute__((constructor)) static void JBSupportLoad(void) {
 /* C-only dispatch here: no ObjC messaging, strings, blocks or app queries. */
 JBSLog("prefs dylib constructor pid=%d",(int)getpid());
 /* 同步建类：plist 里的 cell 名要能在页面加载前解析到 */
 JBSLog("cells install sync=%d",JBCellsInstall());
 dispatch_async_f(dispatch_get_main_queue(),NULL,JBSupportInitializeOnMain);
}

/* ---- 1.0.30 自定义格子控件的桥 ---- */
void JBBridgeLog(const char *fmt, ...) {
 char buffer[512];
 va_list ap;
 va_start(ap,fmt);
 vsnprintf(buffer,sizeof buffer,fmt,ap);
 va_end(ap);
 JBSLog("%s",buffer);
}

void *JBBridgeControllerRaw(void) { return (__bridge void *)JBSController; }

int JBBridgeReadInt(const char *key, int fallback) {
 if(!key || !*key) return fallback;
 CFStringRef k=CFStringCreateWithCString(NULL,key,kCFStringEncodingUTF8);
 CFStringRef domain=CFStringCreateWithCString(NULL,JBSDomain,kCFStringEncodingUTF8);
 int result=fallback;
 if(k && domain) {
  CFPropertyListRef value=CFPreferencesCopyAppValue(k,domain);
  if(value) {
   if(CFGetTypeID(value)==CFNumberGetTypeID()) {
    int parsed=fallback;
    if(CFNumberGetValue((CFNumberRef)value,kCFNumberIntType,&parsed)) result=parsed;
   } else if(CFGetTypeID(value)==CFStringGetTypeID()) {
    char buffer[40];
    if(CFStringGetCString((CFStringRef)value,buffer,sizeof buffer,kCFStringEncodingUTF8))
     result=atoi(buffer);
   } else if(CFGetTypeID(value)==CFBooleanGetTypeID()) {
    result=CFBooleanGetValue((CFBooleanRef)value)?1:0;
   }
   CFRelease(value);
  }
 }
 if(k) CFRelease(k);
 if(domain) CFRelease(domain);
 return result;
}

double JBBridgeReadNumber(const char *key, double fallback) {
 return JBSReadNumber(key,fallback);
}

void JBBridgeWriteInt(const char *key, int value) {
 JBSWriteInt(key,value);
}

/* 写真正的 CFBoolean：PSSwitchCell 与 SB 侧 JBBoolPref 都按布尔类型读取，
 * 不能用 WriteInt 写整数 1（CFNumber 会被 JBBoolPref 当成非布尔而回退 NO）。 */
void JBBridgeWriteBool(const char *key, int value) {
 CFStringRef k=CFStringCreateWithCString(NULL,key,kCFStringEncodingUTF8);
 CFStringRef domain=CFStringCreateWithCString(NULL,JBSDomain,kCFStringEncodingUTF8);
 if(k && domain) {
  CFBooleanRef b=value?kCFBooleanTrue:kCFBooleanFalse;
  CFPreferencesSetAppValue(k,b,domain);
  CFPreferencesAppSynchronize(domain);
 }
 if(k) CFRelease(k);
 if(domain) CFRelease(domain);
 JBSLog("write %s=%s",key,value?"true":"false");
}

void JBBridgeWriteNumber(const char *key, double value) {
 JBSWriteNumber(key,value);
}

void JBBridgeCommit(void) {
 notify_post(JBSChangedNote);
 JBSReloadRows(JBSController);
}

/* 强制从 cfprefsd / 磁盘刷新本域偏好：设置页首次决定「单卡/双卡」默认值前，
 * 要读到 SpringBoard 侧刚写入的 DeviceDualSIM（跨进程 CFPreferences 缓存）。 */
void JBBridgeSync(void) {
 CFStringRef domain=CFStringCreateWithCString(NULL,JBSDomain,kCFStringEncodingUTF8);
 if(domain) {
  CFPreferencesAppSynchronize(domain);
  CFRelease(domain);
 }
}
