// Pixel format helpers (BT.601, limited range) shared by the app and the media source.
#pragma once
#include <cstdint>
#include <cstring>
#include <vector>

namespace color
{
    struct Adjust
    {
        int brightness = 0;   // -100..100
        int contrast = 100;   // 0..200, 100 = neutral
        int saturation = 100; // 0..200, 100 = neutral
        bool Neutral() const { return brightness == 0 && contrast == 100 && saturation == 100; }
    };

    inline uint8_t Clip(int v) { return static_cast<uint8_t>(v < 0 ? 0 : v > 255 ? 255 : v); }

    // BGRA (top-down, w and h even) -> NV12.
    inline void BgraToNv12(const uint8_t* src, int srcStride, int w, int h,
        uint8_t* dstY, int yPitch, uint8_t* dstUV, int uvPitch, const Adjust& adj = {})
    {
        uint8_t lutY[256], lutC[256];
        bool neutral = adj.Neutral();
        if (!neutral)
        {
            for (int i = 0; i < 256; i++)
            {
                int y = ((i - 126) * adj.contrast) / 100 + 126 + (adj.brightness * 80) / 100;
                lutY[i] = static_cast<uint8_t>(y < 16 ? 16 : y > 235 ? 235 : y);
                int c = ((i - 128) * adj.saturation) / 100 + 128;
                lutC[i] = static_cast<uint8_t>(c < 16 ? 16 : c > 240 ? 240 : c);
            }
        }
        for (int y = 0; y < h; y += 2)
        {
            const uint8_t* r0 = src + static_cast<size_t>(y) * srcStride;
            const uint8_t* r1 = r0 + srcStride;
            uint8_t* y0 = dstY + static_cast<size_t>(y) * yPitch;
            uint8_t* y1 = y0 + yPitch;
            uint8_t* uv = dstUV + static_cast<size_t>(y / 2) * uvPitch;
            for (int x = 0; x < w; x += 2)
            {
                int b[4] = { r0[0], r0[4], r1[0], r1[4] };
                int g[4] = { r0[1], r0[5], r1[1], r1[5] };
                int r[4] = { r0[2], r0[6], r1[2], r1[6] };
                int yy[4];
                for (int i = 0; i < 4; i++)
                    yy[i] = ((66 * r[i] + 129 * g[i] + 25 * b[i] + 128) >> 8) + 16;
                int rs = r[0] + r[1] + r[2] + r[3];
                int gs = g[0] + g[1] + g[2] + g[3];
                int bs = b[0] + b[1] + b[2] + b[3];
                int u = ((-38 * rs - 74 * gs + 112 * bs + 512) >> 10) + 128;
                int v = ((112 * rs - 94 * gs - 18 * bs + 512) >> 10) + 128;
                if (neutral)
                {
                    y0[0] = static_cast<uint8_t>(yy[0]); y0[1] = static_cast<uint8_t>(yy[1]);
                    y1[0] = static_cast<uint8_t>(yy[2]); y1[1] = static_cast<uint8_t>(yy[3]);
                    uv[0] = static_cast<uint8_t>(u); uv[1] = static_cast<uint8_t>(v);
                }
                else
                {
                    y0[0] = lutY[yy[0]]; y0[1] = lutY[yy[1]];
                    y1[0] = lutY[yy[2]]; y1[1] = lutY[yy[3]];
                    uv[0] = lutC[Clip(u)]; uv[1] = lutC[Clip(v)];
                }
                r0 += 8; r1 += 8; y0 += 2; y1 += 2; uv += 2;
            }
        }
    }

    inline void YuvToBgr(int y, int u, int v, uint8_t* out)
    {
        int c = 298 * (y - 16);
        int d = u - 128;
        int e = v - 128;
        out[0] = Clip((c + 516 * d + 128) >> 8);
        out[1] = Clip((c - 100 * d - 208 * e + 128) >> 8);
        out[2] = Clip((c + 409 * e + 128) >> 8);
        out[3] = 255;
    }

    // Nearest-neighbour column/row maps for scaling sw -> dw.
    inline void BuildMap(std::vector<int>& map, int src, int dst)
    {
        map.resize(dst);
        for (int i = 0; i < dst; i++)
        {
            int v = static_cast<int>((static_cast<int64_t>(i) * 2 + 1) * src / (2 * static_cast<int64_t>(dst)));
            map[i] = v < src ? v : src - 1;
        }
    }

    // NV12 (sw x sh) -> NV12 (dw x dh), nearest neighbour.
    inline void Nv12Scale(const uint8_t* sy, int syPitch, const uint8_t* suv, int suvPitch, int sw, int sh,
        uint8_t* dy, int dyPitch, uint8_t* duv, int duvPitch, int dw, int dh)
    {
        if (sw == dw && sh == dh)
        {
            for (int y = 0; y < dh; y++)
                memcpy(dy + static_cast<size_t>(y) * dyPitch, sy + static_cast<size_t>(y) * syPitch, dw);
            for (int y = 0; y < dh / 2; y++)
                memcpy(duv + static_cast<size_t>(y) * duvPitch, suv + static_cast<size_t>(y) * suvPitch, dw);
            return;
        }
        std::vector<int> mx, my;
        BuildMap(mx, sw, dw);
        BuildMap(my, sh, dh);
        for (int y = 0; y < dh; y++)
        {
            const uint8_t* s = sy + static_cast<size_t>(my[y]) * syPitch;
            uint8_t* d = dy + static_cast<size_t>(y) * dyPitch;
            for (int x = 0; x < dw; x++)
                d[x] = s[mx[x]];
        }
        for (int y = 0; y < dh / 2; y++)
        {
            const uint8_t* s = suv + static_cast<size_t>(my[y * 2] / 2) * suvPitch;
            uint8_t* d = duv + static_cast<size_t>(y) * duvPitch;
            for (int x = 0; x < dw; x += 2)
            {
                int sx = mx[x] & ~1;
                d[x] = s[sx];
                d[x + 1] = s[sx + 1];
            }
        }
    }

    // NV12 (sw x sh) -> BGRA (dw x dh), nearest neighbour. dst rows may use a negative pitch.
    inline void Nv12ToBgra(const uint8_t* sy, int syPitch, const uint8_t* suv, int suvPitch, int sw, int sh,
        uint8_t* dst, long dstPitch, int dw, int dh)
    {
        std::vector<int> mx, my;
        BuildMap(mx, sw, dw);
        BuildMap(my, sh, dh);
        for (int y = 0; y < dh; y++)
        {
            int syy = my[y];
            const uint8_t* ys = sy + static_cast<size_t>(syy) * syPitch;
            const uint8_t* uvs = suv + static_cast<size_t>(syy / 2) * suvPitch;
            uint8_t* d = dst + static_cast<ptrdiff_t>(y) * dstPitch;
            for (int x = 0; x < dw; x++)
            {
                int sx = mx[x];
                int c = sx & ~1;
                YuvToBgr(ys[sx], uvs[c], uvs[c + 1], d + x * 4);
            }
        }
    }

    // NV12 (sw x sh) -> YUY2 (dw x dh), nearest neighbour.
    inline void Nv12ToYuy2(const uint8_t* sy, int syPitch, const uint8_t* suv, int suvPitch, int sw, int sh,
        uint8_t* dst, long dstPitch, int dw, int dh)
    {
        std::vector<int> mx, my;
        BuildMap(mx, sw, dw);
        BuildMap(my, sh, dh);
        for (int y = 0; y < dh; y++)
        {
            int syy = my[y];
            const uint8_t* ys = sy + static_cast<size_t>(syy) * syPitch;
            const uint8_t* uvs = suv + static_cast<size_t>(syy / 2) * suvPitch;
            uint8_t* d = dst + static_cast<ptrdiff_t>(y) * dstPitch;
            for (int x = 0; x < dw; x += 2)
            {
                int c = mx[x] & ~1;
                d[0] = ys[mx[x]];
                d[1] = uvs[c];
                d[2] = ys[mx[x + 1]];
                d[3] = uvs[c + 1];
                d += 4;
            }
        }
    }
}
