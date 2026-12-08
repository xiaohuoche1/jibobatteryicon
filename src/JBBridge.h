#ifndef JB_BRIDGE_H
#define JB_BRIDGE_H

/* Preferences 进程内的桥：由 JBSupport.m 实现，供自定义格子控件读偏好 / 写偏好 / 刷新页面 */
#ifdef __cplusplus
extern "C" {
#endif

int JBBridgeReadInt(const char *key, int fallback);
double JBBridgeReadNumber(const char *key, double fallback);
void JBBridgeWriteInt(const char *key, int value);
void JBBridgeWriteBool(const char *key, int value);
void JBBridgeWriteNumber(const char *key, double value);
void JBBridgeCommit(void);
void JBBridgeSync(void);
void *JBBridgeControllerRaw(void);
void JBBridgeLog(const char *fmt, ...);

#ifdef __cplusplus
}
#endif

#endif
