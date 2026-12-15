/**
  * @file    keys.h
  * @brief   按键任务
  */
#ifndef __KEYS_H__
#define __KEYS_H__

void Key_Calibrate_Task(void);   /* KEY2：短按校准基线 */
void Key_Test_Reset_Task(void);  /* KEY3：长按恢复出厂设置 */

#endif /* __KEYS_H__ */
