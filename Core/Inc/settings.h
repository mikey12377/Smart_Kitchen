/**
 * @file    settings.h
 * @brief   掉电不丢的用户设置（目前只有气体基线）
 *
 * 存哪：Flash Sector 10（0x080C0000，128 KB），在报警日志区（Sector 11）下面，
 *       两块互不影响。程序本体只用到 0x0802E000 左右，这块区域是空的。
 */
#ifndef __SETTINGS_H__
#define __SETTINGS_H__

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief 开机时读回保存的设置（baseline 等）。读不到或校验失败就保持默认值。
 * @note  必须在任何用到 gas_safe_baseline 的任务启动之前调用。
 */
void Settings_Load(void);

/**
 * @brief 保存气体基线（会擦除一个 128KB 扇区，约 1~2 秒，期间关中断）
 * @param baseline 校准后的基线值
 */
void Settings_SaveBaseline(uint32_t baseline);

/**
 * @brief 恢复出厂：把基线设回默认值并写 Flash
 */
void Settings_ResetBaseline(void);

#ifdef __cplusplus
}
#endif

#endif /* __SETTINGS_H__ */
