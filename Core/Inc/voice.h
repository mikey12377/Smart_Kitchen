/**
  * @file    voice.h
  * @brief   语音模块接口
  */
#ifndef __VOICE_H__
#define __VOICE_H__

/** @brief 启动语音串口接收（上电调用一次） */
void Voice_Rx_Arm(void);

/** @brief 语音任务：解析命令、执行动作（主循环调用） */
void Voice_Task(void);

/** @brief 回复空气状态给语音模块（收到 'Q' 时调用） */
void Voice_SendAirStatus(void);

#endif /* __VOICE_H__ */
