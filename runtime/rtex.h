// rtex.h: reading Dreamcast style textures (16 bit formats, VQ compressed) into ARGB8888. Our own code. Shared by the software
// rasteriser and the GPU texture uploader.
#pragma once
#include <cstdint>
#include <cstring>
#include <vector>
#include <map>
#include <array>

struct RTex {                      // a texture as seen by the rasteriser
    const uint8_t* p = nullptr; int w = 0, h = 0, pitch = 0, bpp = 16;
    uint32_t mask[4] = {};         // R G B A masks
    int shift[4] = {}, bits[4] = {};
    bool has_alpha = false;
    const uint32_t* lut = nullptr;   // 16 bit texel -> ARGB8888, shared per pixel format
    bool vq = false;               // Dreamcast VQ texture: 2048 byte codebook of 2x2 blocks, then one twiddled index byte per block
    static inline uint32_t spread(uint32_t v) { v &= 0xffff; v = (v | (v << 8)) & 0x00ff00ff; v = (v | (v << 4)) & 0x0f0f0f0f; v = (v | (v << 2)) & 0x33333333; v = (v | (v << 1)) & 0x55555555; return v; }
    void setup(const uint32_t* pf) {   // pf = DDPIXELFORMAT words: size, flags, fourcc, bpp, R, G, B, A
        bpp = pf[3] ? (int)pf[3] : 16;
        vq = (pf[1] & 0x80) != 0 && bpp == 16;      // DDPF_COMPRESSED
        uint32_t m[4] = { pf[4], pf[5], pf[6], pf[7] };
        has_alpha = (pf[1] & 1) && pf[7];
        for (int i = 0; i < 4; i++) {
            mask[i] = m[i]; shift[i] = 0; bits[i] = 0;
            if (!m[i]) continue;
            while (!((m[i] >> shift[i]) & 1)) shift[i]++;
            uint32_t v = m[i] >> shift[i]; while (v & 1) { bits[i]++; v >>= 1; }
        }
        lut = nullptr;
        if (bpp == 16) {                                  // one conversion table per pixel format, built once
            static std::map<std::array<uint32_t, 4>, std::vector<uint32_t>> cache;
            std::array<uint32_t, 4> key = { m[0], m[1], m[2], m[3] };
            auto it = cache.find(key);
            if (it == cache.end()) {
                std::vector<uint32_t> t(65536);
                for (uint32_t val = 0; val < 65536; val++) {
                    uint32_t ch[4];
                    for (int i = 0; i < 4; i++) {
                        if (!mask[i]) { ch[i] = 255; continue; }
                        uint32_t x2 = (val & mask[i]) >> shift[i], mx = (1u << bits[i]) - 1;
                        ch[i] = mx ? x2 * 255 / mx : 0;
                    }
                    t[val] = (ch[3] << 24) | (ch[0] << 16) | (ch[1] << 8) | ch[2];
                }
                it = cache.emplace(key, std::move(t)).first;
            }
            lut = it->second.data();
        }
    }
    inline uint32_t fetch(int x, int y) const {   // -> ARGB8888
        const uint8_t* q = p + y * pitch + x * (bpp / 8);
        if (vq) { uint32_t m = (spread((uint32_t)x >> 1) << 1) | spread((uint32_t)y >> 1); q = p + (uint32_t)p[2048 + m] * 8 + (((x & 1) << 1) | (y & 1)) * 2; }
        if (lut) return lut[q[0] | (q[1] << 8)];
        uint32_t v = bpp == 16 ? (uint32_t)(q[0] | (q[1] << 8)) : (uint32_t)(q[0] | (q[1] << 8) | (q[2] << 16) | (q[3] << 24));
        uint32_t ch[4];
        for (int i = 0; i < 4; i++) {
            if (!mask[i]) { ch[i] = 255; continue; }
            uint32_t x2 = (v & mask[i]) >> shift[i], mx = (1u << bits[i]) - 1;
            ch[i] = mx ? x2 * 255 / mx : 0;
        }
        return (ch[3] << 24) | (ch[0] << 16) | (ch[1] << 8) | ch[2];
    }
};

