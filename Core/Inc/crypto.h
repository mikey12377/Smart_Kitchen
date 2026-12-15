/**
  * @file    crypto.h
  * @brief   SHA-256 / HMAC-SHA256（华为云 MQTT 密码要用）
  */
#ifndef __CRYPTO_H__
#define __CRYPTO_H__

#include <stdint.h>

/**
  * @brief  计算 HMAC-SHA256
  * @param  key   密钥
  * @param  klen  密钥长度
  * @param  msg   消息
  * @param  mlen  消息长度
  * @param  out   32 字节输出
  */
void Hmac_Sha256(const uint8_t *key, uint32_t klen,
                 const uint8_t *msg, uint32_t mlen, uint8_t out[32]);

#endif /* __CRYPTO_H__ */
