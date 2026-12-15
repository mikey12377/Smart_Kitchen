/**
  * @file    crypto.c
  * @brief   SHA-256 与 HMAC-SHA256 实现
  *
  * 华为云 MQTT 密码算法：password = HMAC-SHA256(key = "yyyyMMddHH", data = device_secret)
  * 注意密钥是时间戳、消息是设备密钥（和常见用法相反）。
  */
#include "crypto.h"
typedef struct {
    uint32_t h[8];
    uint32_t len;
    uint8_t  buf[64];
} Sha256_Ctx;

#define ROR32(x, n) (((x) >> (n)) | ((x) << (32U - (n))))

static const uint32_t SHA256_K[64] = {
    0x428a2f98U,0x71374491U,0xb5c0fbcfU,0xe9b5dba5U,0x3956c25bU,0x59f111f1U,0x923f82a4U,0xab1c5ed5U,
    0xd807aa98U,0x12835b01U,0x243185beU,0x550c7dc3U,0x72be5d74U,0x80deb1feU,0x9bdc06a7U,0xc19bf174U,
    0xe49b69c1U,0xefbe4786U,0x0fc19dc6U,0x240ca1ccU,0x2de92c6fU,0x4a7484aaU,0x5cb0a9dcU,0x76f988daU,
    0x983e5152U,0xa831c66dU,0xb00327c8U,0xbf597fc7U,0xc6e00bf3U,0xd5a79147U,0x06ca6351U,0x14292967U,
    0x27b70a85U,0x2e1b2138U,0x4d2c6dfcU,0x53380d13U,0x650a7354U,0x766a0abbU,0x81c2c92eU,0x92722c85U,
    0xa2bfe8a1U,0xa81a664bU,0xc24b8b70U,0xc76c51a3U,0xd192e819U,0xd6990624U,0xf40e3585U,0x106aa070U,
    0x19a4c116U,0x1e376c08U,0x2748774cU,0x34b0bcb5U,0x391c0cb3U,0x4ed8aa4aU,0x5b9cca4fU,0x682e6ff3U,
    0x748f82eeU,0x78a5636fU,0x84c87814U,0x8cc70208U,0x90befffaU,0xa4506cebU,0xbef9a3f7U,0xc67178f2U
};

/* 处理一个 64 字节的 SHA256 数据块（压缩函数）。 */
static void Sha256_Block(Sha256_Ctx *c, const uint8_t *p)
{
    uint32_t w[64], a, b, cc, d, e, f, g, h, t1, t2;
    int i;

    for (i = 0; i < 16; i++) {
        w[i] = ((uint32_t)p[i * 4] << 24) | ((uint32_t)p[i * 4 + 1] << 16) |
               ((uint32_t)p[i * 4 + 2] << 8) | (uint32_t)p[i * 4 + 3];
    }
    for (i = 16; i < 64; i++) {
        uint32_t s0 = ROR32(w[i - 15], 7) ^ ROR32(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = ROR32(w[i - 2], 17) ^ ROR32(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }

    a = c->h[0]; b = c->h[1]; cc = c->h[2]; d = c->h[3];
    e = c->h[4]; f = c->h[5]; g = c->h[6]; h = c->h[7];

    for (i = 0; i < 64; i++) {
        uint32_t S1 = ROR32(e, 6) ^ ROR32(e, 11) ^ ROR32(e, 25);
        uint32_t ch = (e & f) ^ ((~e) & g);
        uint32_t S0 = ROR32(a, 2) ^ ROR32(a, 13) ^ ROR32(a, 22);
        uint32_t mj = (a & b) ^ (a & cc) ^ (b & cc);

        t1 = h + S1 + ch + SHA256_K[i] + w[i];
        t2 = S0 + mj;
        h = g; g = f; f = e; e = d + t1;
        d = cc; cc = b; b = a; a = t1 + t2;
    }

    c->h[0] += a; c->h[1] += b; c->h[2] += cc; c->h[3] += d;
    c->h[4] += e; c->h[5] += f; c->h[6] += g; c->h[7] += h;
}

/* 初始化 SHA256 上下文（填入标准初始值）。 */
static void Sha256_Init(Sha256_Ctx *c)
{
    c->h[0] = 0x6a09e667U; c->h[1] = 0xbb67ae85U; c->h[2] = 0x3c6ef372U; c->h[3] = 0xa54ff53aU;
    c->h[4] = 0x510e527fU; c->h[5] = 0x9b05688cU; c->h[6] = 0x1f83d9abU; c->h[7] = 0x5be0cd19U;
    c->len = 0;
}

/* 向 SHA256 喂数据，可以分多次调用。 */
static void Sha256_Update(Sha256_Ctx *c, const uint8_t *p, uint32_t n)
{
    uint32_t idx = c->len & 63U;

    c->len += n;
    while (n--) {
        c->buf[idx++] = *p++;
        if (idx == 64U) { Sha256_Block(c, c->buf); idx = 0; }
    }
}

/* 结束计算，输出 32 字节摘要。 */
static void Sha256_Final(Sha256_Ctx *c, uint8_t out[32])
{
    uint32_t idx = c->len & 63U;
    uint64_t bits = (uint64_t)c->len * 8U;
    int i;

    c->buf[idx++] = 0x80U;
    if (idx > 56U) {
        while (idx < 64U) c->buf[idx++] = 0;
        Sha256_Block(c, c->buf);
        idx = 0;
    }
    while (idx < 56U) c->buf[idx++] = 0;
    for (i = 0; i < 8; i++) c->buf[56 + i] = (uint8_t)(bits >> (56 - i * 8));
    Sha256_Block(c, c->buf);

    for (i = 0; i < 8; i++) {
        out[i * 4]     = (uint8_t)(c->h[i] >> 24);
        out[i * 4 + 1] = (uint8_t)(c->h[i] >> 16);
        out[i * 4 + 2] = (uint8_t)(c->h[i] >> 8);
        out[i * 4 + 3] = (uint8_t)(c->h[i]);
    }
}

/* 计算 HMAC-SHA256，华为云 IoT 平台的连接鉴权用这个。 */
void Hmac_Sha256(const uint8_t *key, uint32_t klen,
                        const uint8_t *msg, uint32_t mlen, uint8_t out[32])
{
    Sha256_Ctx c;
    uint8_t k[64], ipad[64], opad[64], inner[32];
    uint32_t i;

    for (i = 0; i < 64U; i++) k[i] = 0;
    if (klen > 64U) {
        Sha256_Init(&c); Sha256_Update(&c, key, klen); Sha256_Final(&c, k);
    } else {
        for (i = 0; i < klen; i++) k[i] = key[i];
    }
    for (i = 0; i < 64U; i++) { ipad[i] = (uint8_t)(k[i] ^ 0x36U); opad[i] = (uint8_t)(k[i] ^ 0x5CU); }

    Sha256_Init(&c); Sha256_Update(&c, ipad, 64); Sha256_Update(&c, msg, mlen); Sha256_Final(&c, inner);
    Sha256_Init(&c); Sha256_Update(&c, opad, 64); Sha256_Update(&c, inner, 32); Sha256_Final(&c, out);
}
