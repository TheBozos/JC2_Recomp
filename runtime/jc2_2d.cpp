// Jade Cocoon 2's 2D pictures (title, menus, backgrounds), drawn natively from the game's own resources.
//
// The game draws a picture with 0x161D50(object): object +0 resource id, +4 part, +8/+0xC screen x/y, +0x10/+0x14 target
// size (-1: the part's own; 0: nothing), +0x18 colour 0xRRGGBBAA (0x80 = 1.0, the alpha is the fade), +0x1C mip shift,
// +0x20 palette index, +0x24 layer (smaller is nearer: Z 0xF42400 + (0x1F - layer) * 4), +0x28 flips (bit 0 x, bit 1 y),
// +0x2C rotation (degrees about the part's centre). The resource is a node of the list whose head is at 0x6C47D4
// (*(gp - 0x749C)): +0 id, +4 parts, +8 part descriptors (0x1C bytes), +0xC the loaded file (a TIM2 0x20 bytes in),
// +0x10 the pictures' 0x60-byte GS records, +0x20 bit 0 uploaded, +0x24 next. A part: +0 first picture, +4 sub-quads,
// +8 16-byte records (x, y, w, h in the part), +0xC 0x60-byte records (+0x10 u16 U, V, W, H texels), +0x10/+0x14 size.
// On the console the pictures are uploaded once to GS memory (0x161380) and each sub-quad is a GIF strip in packet
// buffer 1, linked by layer into the GIF ordering table (0x13DE70). Here the TIM2 picture is decoded from EE RAM and the
// quad drawn by the renderer: no GS upload, no packet. The node is still marked uploaded (+0x20 bit 0) by the game's own
// 0x161380 (it fills the 0x60-byte records the quads read), until that routine's GS transfer is replaced as well.
#include "jc2_ui.h"
#include "bozo/libs/cd.h"
#include "bozo/port.h"
#include "jc2_call.h"
#include "bozo/render/renderer.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <memory>
#include <tuple>
#include <vector>

namespace jc2
{
    bool widescreen(); // jc2_draw.cpp: the picture is 16:9 this frame

    // 4-bit pixels uploaded to the GS as PSMCT16 (width / 2 x height / 2 halfwords at `pixels`, row-major) and read
    // back as PSMT4: the width x height indices the GS sees (TIM2 format 0x10 pictures, the forest map's arrow).
    void ct16AsT4(const uint8_t *pixels, uint32_t width, uint32_t height, std::vector<uint8_t> &indices4)
    {
        // The GS memory the upload writes (pages of 8 KB, as many across as the picture needs).
        const uint32_t across = (width + 127u) / 128u, down = (height + 127u) / 128u;
        std::vector<uint8_t> gs(size_t(across) * down * 8192u, 0);
        static constexpr uint8_t block16[8][4] = {{0, 2, 8, 10},     {1, 3, 9, 11},     {4, 6, 12, 14},
                                                  {5, 7, 13, 15},    {16, 18, 24, 26},  {17, 19, 25, 27},
                                                  {20, 22, 28, 30},  {21, 23, 29, 31}};
        static constexpr uint8_t column16[2][16] = {{0, 2, 8, 10, 16, 18, 24, 26, 1, 3, 9, 11, 17, 19, 25, 27},
                                                    {4, 6, 12, 14, 20, 22, 28, 30, 5, 7, 13, 15, 21, 23, 29, 31}};
        const uint32_t w16 = width / 2u, h16 = height / 2u;
        for (uint32_t y = 0; y < h16; ++y)
            for (uint32_t x = 0; x < w16; ++x)
            {
                const size_t at = (size_t((y >> 6) * across + (x >> 6)) << 13) +
                                  block16[(y >> 3) & 7u][(x >> 4) & 3u] * 256u + ((y >> 1) & 3u) * 64u +
                                  column16[y & 1u][x & 15u] * 2u;
                std::memcpy(&gs[at], pixels + (size_t(y) * w16 + x) * 2u, 2);
            }
        // Read as PSMT4: blocks of 32 x 16 pixels, columns of 32 x 4 (nibble addresses).
        static constexpr uint8_t block4[8][4] = {{0, 2, 8, 10},    {1, 3, 9, 11},    {4, 6, 12, 14},
                                                 {5, 7, 13, 15},   {16, 18, 24, 26}, {17, 19, 25, 27},
                                                 {20, 22, 28, 30}, {21, 23, 29, 31}};
        auto column4 = [](uint32_t x, uint32_t y) {
            // The GS's PSMT4 column table (16 x 32 nibble addresses) from its pattern: four columns of 32 x 4
            // in a block, the odd columns' word halves swapped (checked against the full table).
            const uint32_t col = (y >> 2) & 3u, r = y & 3u;
            static const uint32_t wordA[8] = {0, 1, 4, 5, 8, 9, 12, 13}, wordB[8] = {2, 3, 6, 7, 10, 11, 14, 15};
            const bool lowHalf = ((r >> 1) ^ (col & 1u)) == 0; // rows 0-1 (even columns) use words 0-7 first
            const uint32_t group = x & 7u, half = (x >> 3) & 3u;
            const uint32_t w = (r & 1u ? wordB : wordA)[group] ^ (lowHalf ? 0u : 8u);
            const uint32_t nibble = half * 2u + (r >> 1);
            return col * 128u + w * 8u + nibble;
        };
        indices4.resize(size_t(width) * height);
        for (uint32_t y = 0; y < height; ++y)
            for (uint32_t x = 0; x < width; ++x)
            {
                const size_t n = (size_t((y >> 7) * across + (x >> 7)) << 14) +
                                 block4[(y >> 4) & 7u][(x >> 5) & 3u] * 512u + column4(x & 31u, y & 15u);
                indices4[size_t(y) * width + x] = (gs[n >> 1] >> ((n & 1u) * 4u)) & 15u;
            }
    }

    // jc2_meshes.cpp: a texture page as the game uploaded it (TEX0, TEXA), null when its transfers are not known.
    std::shared_ptr<const bozo::render::Texture> gsPage(const uint8_t *ram, uint64_t tex0, uint64_t texa);

    namespace
    {
        uint64_t g_textFrame = 1; // 2D frames flushed (JC2_TRACE_TEXT: a string not drawn in the last one is new)
        const uint8_t *g_ram = nullptr; // EE memory, from the game's first 2D draw (the port's own draws read through it)
        ui::Filter g_filter;            // the port's screens: what the game draws, changed or dropped
        constexpr uint32_t kDrawPicture = 0x00161D50u;
        constexpr uint32_t kResourceList = 0x006C47D4u;
        constexpr float kOriginX = 2048.0f - 320.0f, kOriginY = 2048.0f - 224.0f;

        uint32_t r32(const uint8_t *ram, uint32_t a)
        {
            uint32_t v;
            std::memcpy(&v, ram + (a & 0x1FFFFFFu), 4);
            return v;
        }
        uint16_t r16(const uint8_t *ram, uint32_t a)
        {
            uint16_t v;
            std::memcpy(&v, ram + (a & 0x1FFFFFFu), 2);
            return v;
        }

        // One TIM2 picture decoded (RGBA, alpha to 255), kept while its bytes are unchanged.
        struct Picture
        {
            uint64_t check = 0;
            std::shared_ptr<const bozo::render::Texture> texture;
        };
        std::map<std::pair<uint64_t, uint32_t>, Picture> pictures; // by key (EE address, or font id) and palette
        uint64_t pictureVersion = 0;

        uint64_t fnv(const uint8_t *p, size_t n, uint64_t h = 1469598103934665603ull)
        {
            for (size_t i = 0; i < n; ++i)
                h = (h ^ p[i]) * 1099511628211ull;
            return h;
        }

        // The TIM2 picture at EE address p (its header: total, CLUT and image sizes, header size, colours, CLUT type,
        // image type, width, height). Image type 5: 8-bit indices; 4: 4-bit (low nibble first). CLUT type & 0x1F: 1
        // CT16 (A1B5G5R5, alpha from bit 15 as TEXA's TA1 0x80), else CT32 (alpha 0x80 = 1.0); a 256-colour CLUT without
        // bit 7 is in CSM1 order (index bits 3 and 4 swapped). A CLUT may hold several palettes (16 colours each for 4-bit
        // pictures, 256 for 8-bit): the object's palette index (+0x20, an offset of the GS CLUT address) picks one.
        uint32_t get32(const uint8_t *p) { uint32_t v; std::memcpy(&v, p, 4); return v; }
        uint16_t get16(const uint8_t *p) { uint16_t v; std::memcpy(&v, p, 2); return v; }

        // A TIM2 picture decoded from its header at `h` (in EE RAM or in a file read from the disc), cached by `key`.
        std::shared_ptr<const bozo::render::Texture> decodePicture(const uint8_t *h, uint32_t paletteIndex, uint64_t key)
        {
            static const bool traceMemory = std::getenv("JC2_TRACE_MEMORY") != nullptr;
            static unsigned shownKeys = 0;
            if (traceMemory && pictures.size() > 3000 && shownKeys < 40 && !pictures.count({key, paletteIndex}))
            {
                ++shownKeys;
                std::printf("[jc2:memory] new picture key %#llx palette %u from %p\n", (unsigned long long)key, paletteIndex,
                            __builtin_return_address(0));
            }
            const uint32_t imageBytes = get32(h + 8);
            const uint16_t header = get16(h + 12), colours = get16(h + 14);
            const uint8_t clutType = h[18], imageType = h[19];
            const uint16_t width = get16(h + 20), height = get16(h + 22);
            if (!width || !height || width > 2048 || height > 2048 || imageType < 1 || imageType > 5)
                return nullptr;
            const uint8_t *pixels = h + header, *clut = pixels + imageBytes;
            if (static const bool traceTim2 = std::getenv("JC2_TRACE_TIM2") != nullptr; traceTim2)
            {
                static std::set<uint64_t> seen;
                if (seen.insert(key).second)
                    std::fprintf(stderr, "[jc2:tim2] key %#llx: %ux%u image type %u, clut type %#x, %u colours, format %#x, GS TEX0 %016llx\n",
                                 (unsigned long long)key, width, height, imageType, clutType, colours, h[16],
                                 (unsigned long long)(uint64_t(get32(h + 0x18)) | uint64_t(get32(h + 0x1C)) << 32));
            }
            // Direct colour (no CLUT): type 1 16-bit (A1B5G5R5), 2 24-bit, 3 32-bit (alpha 0x80 = 1.0).
            if (imageType <= 3)
            {
                const uint64_t check = fnv(pixels, imageBytes);
                Picture &cached = pictures[{key, 0u}];
                if (cached.texture && cached.check == check)
                    return cached.texture;
                auto texture = std::make_shared<bozo::render::Texture>();
                texture->width = width;
                texture->height = height;
                texture->rgba.resize(size_t(width) * height);
                const uint32_t bytes = imageType == 1 ? 2u : imageType == 2 ? 3u : 4u;
                if (size_t(width) * height * bytes > imageBytes)
                    return nullptr;
                for (size_t i = 0; i < texture->rgba.size(); ++i)
                {
                    const uint8_t *p = pixels + i * bytes;
                    uint32_t c;
                    if (imageType == 1)
                    {
                        const uint16_t v = get16(p);
                        c = (v & 31) << 3 | (v >> 5 & 31) << 11 | (v >> 10 & 31) << 19 |
                            (v & 0x8000u ? 0x80000000u : 0u);
                    }
                    else if (imageType == 2)
                        c = p[0] | p[1] << 8 | p[2] << 16 | 0x80000000u;
                    else
                        c = p[0] | p[1] << 8 | p[2] << 16 | uint32_t(p[3]) << 24;
                    texture->rgba[i] = c;
                }
                texture->key = 0x4A43320000000000ull ^ key;
                texture->version = ++pictureVersion;
                cached.texture = texture;
                cached.check = check;
                return texture;
            }
            // Picture format 0x30 (a room's pictures): 8-bit pixels in the GS's own order, 16 x 16 blocks.
            const bool swizzled = (h[16] & 0x30u) == 0x30u && width % 16 == 0 && height % 16 == 0;
            // Picture format 0x10 with 4-bit pixels (effects' sparkles and glows): uploaded to the GS as PSMCT16 at half
            // the width and half the height, then read as PSMT4, so the bytes are the 16-bit picture's GS order.
            const bool swizzled4 = imageType == 4 && (h[16] & 0x30u) == 0x10u && width % 32 == 0 && height % 16 == 0 &&
                                   imageBytes >= uint32_t(width) * height / 2u;
            const size_t clutBytes = (clutType & 0x1F) == 1 ? colours * 2u : (clutType & 0x1F) == 2 ? colours * 3u : colours * 4u;
            const uint64_t check = fnv(pixels, imageBytes, fnv(clut, clutBytes));
            Picture &cached = pictures[{key, paletteIndex}];
            if (cached.texture && cached.check == check)
                return cached.texture;
            const uint32_t size = imageType == 5 ? 256u : 16u;
            const uint32_t start = paletteIndex * size < colours ? paletteIndex * size : 0u;
            const uint32_t used = std::min<uint32_t>(size, colours - start);
            std::vector<uint32_t> palette(size, 0);
            for (uint32_t i = 0; i < used; ++i)
            {
                if ((clutType & 0x1F) == 1)
                {
                    const uint16_t c = get16(clut + 2 * (start + i));
                    const uint32_t r = (c & 31) << 3, g = (c >> 5 & 31) << 3, b = (c >> 10 & 31) << 3; // the GS widens 5 bits by << 3
                    palette[i] = r | g << 8 | b << 16 | (c & 0x8000u ? 0x80000000u : 0u);
                }
                else if ((clutType & 0x1F) == 2)
                {
                    // CT24: three bytes a colour, opaque (TEXA's TA0, 0x80).
                    const uint8_t *c = clut + 3 * (start + i);
                    palette[i] = c[0] | c[1] << 8 | c[2] << 16 | 0x80000000u;
                }
                else
                {
                    const uint32_t c = get32(clut + 4 * (start + i)), a = c >> 24;
                    palette[i] = (c & 0xFFFFFFu) | a << 24;
                }
            }
            if (size == 256 && !(clutType & 0x80))
            {
                std::vector<uint32_t> linear(256);
                for (uint32_t i = 0; i < 256; ++i)
                    linear[i] = palette[(i & 0xE7u) | ((i & 8u) << 1) | ((i & 0x10u) >> 1)];
                palette.swap(linear);
            }
            std::vector<uint8_t> indices4;
            if (swizzled4)
                ct16AsT4(pixels, width, height, indices4);
            auto texture = std::make_shared<bozo::render::Texture>();
            texture->width = width;
            texture->height = height;
            texture->rgba.resize(size_t(width) * height);
            for (uint32_t y = 0; y < height; ++y)
                for (uint32_t x = 0; x < width; ++x)
                {
                    const size_t i = size_t(y) * width + x;
                    uint32_t index;
                    if (imageType == 5 && swizzled)
                    {
                        // The GS's PSMT8 layout (blocks of 16 x 16, columns of 16 x 4 in four 32-bit lanes), as the
                        // pictures with format 0x30 keep their pixels (uploaded as PSMCT32 words).
                        const size_t block = size_t(y & ~0xFu) * width + size_t(x & ~0xFu) * 2;
                        const uint32_t swap = (((y + 2) >> 2) & 1u) * 4u;
                        const uint32_t row = ((((y & ~3u) >> 1) + (y & 1u)) & 7u);
                        const size_t column = size_t(row) * width * 2 + ((x + swap) & 7u) * 4u;
                        const uint32_t byte = ((y >> 1) & 1u) + ((x >> 2) & 2u);
                        index = pixels[block + column + byte];
                    }
                    else
                        index = imageType == 5 ? pixels[i] : swizzled4 ? indices4[i] : (pixels[i / 2] >> (4 * (x & 1))) & 15u;
                    texture->rgba[i] = index < palette.size() ? palette[index] : 0u;
                }
            texture->key = 0x4A43320000000000ull ^ key ^ uint64_t(paletteIndex & 0xFFu) << 40;
            texture->version = ++pictureVersion;
            texture->asset = true;
            cached = {check, texture};
            return texture;
        }

        std::shared_ptr<const bozo::render::Texture> picture(const uint8_t *ram, uint32_t p, uint32_t paletteIndex)
        {
            return decodePicture(ram + (p & 0x1FFFFFFu), paletteIndex, p);
        }

        // A quad of this frame, drawn at the frame's end in the game's layer order.
        struct Quad
        {
            uint32_t layer, serial; // layer: the game's layer x 2 (+1: a box fill, just behind its frame)
            uint32_t object;        // the drawing call it came from (a picture, a text, a box, a packet)
            uint32_t picture = 0;   // the picture's resource id (0: not a picture)
            uint32_t part = 0;      // and its part
            bozo::render::Vertex v[6];
            std::shared_ptr<const bozo::render::Texture> texture;
        };
        std::vector<Quad> quads;
        uint32_t serial = 0;
        uint32_t g_objects = 0, g_object = 0;
        // The GS packets' object (gifPacket2D), 0 until the frame's first: the packets go to buffer 1 as they are
        // committed and the GS draws them in that order, so they share one object (serials in commit order).
        uint32_t g_packetObject = 0;

        // The resource node of a picture id (the list at 0x6C47D4), 0 when not loaded.
        uint32_t resourceNode(const uint8_t *ram, uint32_t id)
        {
            uint32_t node = r32(ram, kResourceList);
            for (unsigned guard = 0; node && r32(ram, node) != id && guard < 4096; ++guard)
                node = r32(ram, node + 0x24);
            return node;
        }

        // A picture part's quads (the drawer's arguments, from its object or from the port's own UI).
        void pictureQuads(const uint8_t *ram, uint32_t node, const ui::Picture &a)
        {
            g_object = ++g_objects;
            const uint32_t descriptor = r32(ram, node + 8) + a.part * 0x1Cu;
            const uint32_t first = r32(ram, descriptor), count = r32(ram, descriptor + 4);
            const uint32_t tiles = r32(ram, descriptor + 8), records = r32(ram, descriptor + 0xC);
            const float partW = static_cast<float>(r32(ram, descriptor + 0x10)),
                        partH = static_cast<float>(r32(ram, descriptor + 0x14));
            const float sx = a.w < 0 || partW <= 0 ? 1.0f : a.w / partW;
            const float sy = a.h < 0 || partH <= 0 ? 1.0f : a.h / partH;
            const float ox = static_cast<float>(a.x), oy = static_cast<float>(a.y);
            const uint32_t colour = a.colour, flips = a.flips;
            const uint32_t rgba = (colour >> 24) | ((colour >> 16) & 0xFFu) << 8 | ((colour >> 8) & 0xFFu) << 16 |
                                  (colour & 0xFFu) << 24;
            // The TIM2 file: 0x20 bytes into the loaded file.
            const uint32_t tim = r32(ram, node + 0xC) + 0x20;
            // The TIM2's pictures, each its total size; format id 1 (byte 5) aligns them on 128 bytes (the battle's HUD).
            std::vector<uint32_t> starts;
            {
                const uint8_t *file = ram + (tim & 0x1FFFFFFu);
                uint32_t at = tim + (file[5] == 1 ? 0x80u : 0x10u);
                for (uint16_t k = 0, total = get16(file + 6); k < total && k < 1024; ++k)
                {
                    starts.push_back(at);
                    at += r32(ram, at);
                }
            }
            for (uint32_t j = 0; j < count; ++j)
            {
                const uint32_t index = first + j;
                if (index >= starts.size())
                    break;
                auto texture = picture(ram, starts[index], a.palette);
                if (!texture)
                    continue;
                const uint32_t tile = tiles + 16 * j, record = records + 0x60 * j;
                const float qx = static_cast<float>(static_cast<int32_t>(r32(ram, tile))),
                            qy = static_cast<float>(static_cast<int32_t>(r32(ram, tile + 4)));
                // U, V place the picture in GS memory (pictures packed side by side); here each tile samples its own
                // picture from its origin.
                const float w = r16(ram, record + 0x14), h = r16(ram, record + 0x16);
                float x0 = ox + qx * sx, y0 = oy + qy * sy, x1 = x0 + w * sx, y1 = y0 + h * sy;
                if (flips & 1u)
                {
                    x0 = ox + (partW - qx - w) * sx;
                    x1 = x0 + w * sx;
                }
                if (flips & 2u)
                {
                    y0 = oy + (partH - qy - h) * sy;
                    y1 = y0 + h * sy;
                }
                float u0 = 0.0f, u1 = w / texture->width;
                float v0 = 0.0f, v1 = h / texture->height;
                if (flips & 1u)
                    std::swap(u0, u1);
                if (flips & 2u)
                    std::swap(v0, v1);
                Quad q;
                q.layer = a.layer * 2;
                q.serial = serial++, q.object = g_object, q.picture = a.id, q.part = a.part;
                q.texture = std::move(texture);
                auto vertex = [&](float x, float y, float s, float t) {
                    bozo::render::Vertex p;
                    p.x = kOriginX + x;
                    p.y = kOriginY + y;
                    p.u = s;
                    p.v = t;
                    p.rgba = rgba;
                    return p;
                };
                const bozo::render::Vertex va = vertex(x0, y0, u0, v0), vb = vertex(x1, y0, u1, v0),
                                           vc = vertex(x0, y1, u0, v1), vd = vertex(x1, y1, u1, v1);
                q.v[0] = va, q.v[1] = vb, q.v[2] = vc, q.v[3] = vb, q.v[4] = vd, q.v[5] = vc;
                quads.push_back(std::move(q));
            }
        }

        // 0x161D50(object), natively.
        void drawPicture(uint8_t *ram, R5900Context *ctx, Runtime *rt)
        {
            g_ram = ram;
            const uint32_t object = ctx->r[4].uw[0], ra = ctx->r[31].uw[0];
            ui::Picture a;
            a.id = r32(ram, object), a.part = r32(ram, object + 4);
            a.x = int32_t(r32(ram, object + 8)), a.y = int32_t(r32(ram, object + 0xC));
            a.w = int32_t(r32(ram, object + 0x10)), a.h = int32_t(r32(ram, object + 0x14));
            a.colour = r32(ram, object + 0x18), a.palette = r32(ram, object + 0x20), a.layer = r32(ram, object + 0x24);
            a.flips = r32(ram, object + 0x28);
            const uint32_t node = resourceNode(ram, a.id);
            if (!node || !r32(ram, node + 0xC) || a.part >= r32(ram, node + 4) || !a.w || !a.h)
            {
                ctx->pc = ra;
                return;
            }
            if (!(r32(ram, node + 0x20) & 1u))
            {
                // Not uploaded yet: the game's own drawer this once, as a tail call (its upload fills the GS records the
                // quads read, marks the node and may wait: a stop there resumes inside the game's code). Drawn natively
                // from the next frame on.
                if (static const bool tracePictures = std::getenv("JC2_TRACE_PICTURES") != nullptr; tracePictures)
                    std::printf("[jc2:picture] frame %llu: 0x%x part %u at (%d, %d) not uploaded (node %#x +0x20 %#x) from 0x%x\n",
                                (unsigned long long)g_textFrame, a.id, a.part, a.x, a.y, node, r32(ram, node + 0x20), ra);
                // Some nodes never get the uploaded bit (the speakers' portraits beside the dialogue boxes, resource
                // 0xC6C in the arena lesson): the game's drawer uploads and packs them again every frame, and its
                // packet (PATH3 GIF strips in buffer 1) is not drawn here. When the call returned and the bit is still
                // clear, the picture is drawn natively from its records, which that call filled.
                rt->functions.generated(kDrawPicture)(ram, ctx, rt);
                if (static const bool tracePictures = std::getenv("JC2_TRACE_PICTURES") != nullptr; tracePictures)
                    std::printf("[jc2:picture]   after the game's drawer: +0x20 %#x, pc %#x\n", r32(ram, node + 0x20), ctx->pc);
                // Stopped before its end (it goes on in the game's code, and may wait: not one to call whole), it has
                // not filled the records again: those of the frame before, if it was drawn then, or the portrait would
                // be missing for a frame.
                static std::map<uint32_t, std::pair<uint32_t, uint32_t>> drawn; // node -> resource, its data
                const std::pair<uint32_t, uint32_t> key{a.id, r32(ram, node + 0xC)};
                const bool whole = ctx->pc == ra;
                const auto before = drawn.find(node);
                if (r32(ram, node + 0x20) & 1u)
                    drawn.erase(node);
                else if (whole || (before != drawn.end() && before->second == key))
                {
                    drawn[node] = key;
                    if (!g_filter.picture || g_filter.picture(a))
                        pictureQuads(ram, node, a);
                }
                return;
            }
            static bool warned = false;
            if (!warned && (r32(ram, object + 0x2C) || r32(ram, object + 0x1C)))
            {
                warned = true;
                std::fprintf(stderr, "[jc2:2d] picture 0x%x part %u with palette %u, rotation %d, mip %u: not drawn yet\n",
                             a.id, a.part, a.palette, static_cast<int32_t>(r32(ram, object + 0x2C)), r32(ram, object + 0x1C));
            }
            if (static const bool tracePictures = std::getenv("JC2_TRACE_PICTURES") != nullptr; tracePictures)
                std::printf("[jc2:picture] frame %llu: 0x%x part %u at (%d, %d) size (%d, %d) colour %08x palette %u layer %u "
                            "flips %u from 0x%x\n",
                            (unsigned long long)g_textFrame, a.id, a.part, a.x, a.y, a.w, a.h, a.colour, a.palette, a.layer,
                            a.flips, ra);
            ctx->pc = ra;
            if (g_filter.picture && !g_filter.picture(a))
                return;
            pictureQuads(ram, node, a);
        }

        // ---- Text: 0x1636E0(text), a string in a grid bitmap font ----
        // text (0x60 bytes): +0 the string (ASCII, up to 0x40 bytes; 0xB1-0xB9 switch the colour), +0x40 font slot,
        // +0x44/+0x48 x/y, +0x4C layer, +0x50 alpha, +0x54 colour index, +0x58 alignment (0 left, 1 right, 2 centred, on
        // the visible characters' count x cell width), +0x5C extra advance. Font slots: 6 x 0xA0 bytes at 0x86A900:
        // +0x68/+0x6C cell width/height, +0x74 the charset string (a glyph is its character's position there; a missing
        // one is '0'), +0x7C/+0x80 columns/rows. Colours: 9 x 8 bytes at 0x4E7FA0 (+0 code, +1..3 RGB, +4 palette). The
        // game loads each font (resources 0x625-0x62A, bare TIM2 files in CDDATA) into GS memory and frees it: here the
        // font is read from the disc's CDDATA.000 (CDDATA.LOC: 16-byte entries by resource id, +4 sector, +8 size).
        constexpr uint32_t kDrawText = 0x001636E0u;
        constexpr uint32_t kFontSlots = 0x0086A900u;
        constexpr uint32_t kTextColours = 0x004E7FA0u;
        // Slot n holds font kind n (0x164A80(kind) loads kind n into slot n through 0x163430): 3 is the numbers font
        // (16x16 cells, 4x4, "0123456789MP/Lv ": levels, HP/MP, the battle's experience), 4 and 5 two more.
        constexpr uint32_t kFontResources[6] = {0x625u, 0x626u, 0x627u, 0x628u, 0x629u, 0x62Au};

        // A 64-bit seek (CDDATA.000 is past 2 GB): _fseeki64 on Windows, fseeko elsewhere.
        int seek64(FILE *file, int64_t offset)
        {
#ifdef _WIN32
            return _fseeki64(file, offset, SEEK_SET);
#else
            return fseeko(file, static_cast<off_t>(offset), SEEK_SET);
#endif
        }

        std::map<uint32_t, std::vector<uint8_t>> fonts; // resource id -> its TIM2 file

        // The resource from the extracted disc files (a developer's game/, JC2_GAME_DIR), else from the disc image the game
        // plays (a release's game folder has only disc.iso: setDiscImage).
        bool readFromFiles(uint32_t id, std::vector<uint8_t> &out)
        {
            const std::string dir = JC2_GAME_DIR;
            uint8_t entry[16] = {};
            bool read = false;
            if (FILE *loc = std::fopen((dir + "/CDDATA.LOC").c_str(), "rb"))
            {
                if (std::fseek(loc, static_cast<long>(id) * 16, SEEK_SET) == 0 && std::fread(entry, 1, 16, loc) == 16)
                {
                    const uint32_t sector = get32(entry + 4), bytes = get32(entry + 8);
                    if (FILE *data = std::fopen((dir + "/CDDATA.000").c_str(), "rb"))
                    {
                        if (bytes && bytes < 0x1000000u && seek64(data, int64_t(sector) * 2048) == 0)
                        {
                            out.resize(bytes);
                            read = std::fread(out.data(), 1, bytes, data) == bytes;
                        }
                        std::fclose(data);
                    }
                }
                std::fclose(loc);
            }
            return read;
        }

        std::string g_discImage;

        bool readFromImage(uint32_t id, std::vector<uint8_t> &out)
        {
            bozo::libs::DiscImage disc;
            std::string error;
            uint32_t locLbn = 0, locBytes = 0, dataLbn = 0, dataBytes = 0;
            if (g_discImage.empty() || !disc.open(g_discImage, error) || !disc.findFile("CDDATA.LOC", locLbn, locBytes) ||
                !disc.findFile("CDDATA.000", dataLbn, dataBytes) || (id + 1) * 16 > locBytes)
                return false;
            std::vector<uint8_t> sector(2048);
            if (!disc.read(locLbn + id * 16 / 2048, 1, sector.data()))
                return false;
            const uint8_t *entry = sector.data() + id * 16 % 2048;
            const uint32_t first = get32(entry + 4), bytes = get32(entry + 8);
            if (!bytes || bytes >= 0x1000000u)
                return false;
            out.resize((bytes + 2047) / 2048 * 2048);
            if (!disc.read(dataLbn + first, uint32_t(out.size() / 2048), out.data()))
                return false;
            out.resize(bytes);
            return true;
        }

        const std::vector<uint8_t> &diskResource(uint32_t id)
        {
            auto found = fonts.find(id);
            if (found != fonts.end())
                return found->second;
            std::vector<uint8_t> &out = fonts[id];
            if (!readFromFiles(id, out) && !readFromImage(id, out))
                out.clear();
            if (out.size() < 0x40 || std::memcmp(out.data(), "TIM2", 4) != 0)
            {
                std::fprintf(stderr, "[jc2:2d] resource 0x%x: no TIM2 read from %s/CDDATA.000 or the disc image %s\n", id,
                             JC2_GAME_DIR, g_discImage.c_str());
                out.clear();
            }
            return out;
        }

        // A string's quads (the drawer's arguments, from its text object or from the port's own UI).
        void textQuads(const uint8_t *ram, const ui::Text &a)
        {
            g_object = ++g_objects;
            const uint32_t slot = a.slot;
            if (slot >= 6)
            {
                static bool warned = false;
                if (!warned)
                {
                    std::fprintf(stderr, "[jc2:2d] text in font slot %u: not drawn yet\n", slot);
                    warned = true;
                }
                return;
            }
            const std::vector<uint8_t> &file = diskResource(kFontResources[slot]);
            if (file.empty())
                return;
            const uint32_t font = kFontSlots + slot * 0xA0u;
            const uint32_t cw = r32(ram, font + 0x68), ch = r32(ram, font + 0x6C), charset = r32(ram, font + 0x74);
            const uint32_t cols = r32(ram, font + 0x7C), rows = r32(ram, font + 0x80);
            if (!cw || !ch || !cols || !rows || cw > 64 || ch > 64)
                return;
            std::string chars;
            for (uint32_t k = 0; k < 512; ++k)
            {
                const char c = static_cast<char>(ram[(charset + k) & 0x1FFFFFFu]);
                if (!c)
                    break;
                chars += c;
            }
            const std::string &str = a.str;
            auto isCode = [](uint8_t c) { return c >= 0xB1 && c <= 0xB9; };
            uint32_t visible = 0;
            for (char c : str)
                visible += isCode(static_cast<uint8_t>(c)) ? 0u : 1u;
            float x = static_cast<float>(a.x);
            const float y = static_cast<float>(a.y);
            if (a.align == 1)
                x -= static_cast<float>(visible * cw);
            else if (a.align == 2)
                x -= static_cast<float>(visible * cw / 2);
            const float advance = static_cast<float>(static_cast<int32_t>(cw) + a.extra);
            const uint32_t layer = a.layer, alpha = a.alpha & 0xFFu;
            uint32_t colourEntry = std::min<uint32_t>(a.colour, 8u);
            const uint8_t *picture0 = file.data() + 0x10; // the TIM2's first picture
            for (char c : str)
            {
                const uint8_t code = static_cast<uint8_t>(c);
                if (isCode(code))
                {
                    for (uint32_t e = 0; e < 9; ++e)
                        if (ram[(kTextColours + 8 * e) & 0x1FFFFFFu] == code)
                            colourEntry = e;
                    continue;
                }
                size_t glyph = chars.find(c);
                if (glyph == std::string::npos)
                    glyph = chars.find('0');
                if (glyph == std::string::npos)
                {
                    x += advance;
                    continue;
                }
                const uint32_t perPage = cols * rows, page = static_cast<uint32_t>(glyph) / perPage;
                const uint8_t *entry = ram + ((kTextColours + 8 * colourEntry) & 0x1FFFFFFu);
                const uint32_t palette = entry[4] + page;
                auto texture = decodePicture(picture0, palette, 0x80000000ull | kFontResources[slot]);
                if (texture)
                {
                    const uint32_t cell = static_cast<uint32_t>(glyph) % perPage;
                    // From the cell's first texel centre to its last: the glyphs sit side by side in the font, so a
                    // filtered sample at the cell's very edge took in the next glyph (a faint line at each cell's edge,
                    // through the box behind). The sprite is cw - 1 pixels wide: one texel a pixel, as on the GS.
                    const float u0 = (static_cast<float>((cell % cols) * cw) + 0.5f) / texture->width;
                    const float v0 = (static_cast<float>((cell / cols) * ch) + 0.5f) / texture->height;
                    const float u1 = u0 + static_cast<float>(cw - 1) / texture->width;
                    const float v1 = v0 + static_cast<float>(ch - 1) / texture->height;
                    const uint32_t rgba = entry[1] | entry[2] << 8 | entry[3] << 16 | alpha << 24;
                    // The GS sprite: XYZ2 (x, y) to (x + cw - 1, y + ch - 1), the cell's whole UV range.
                    const float x0 = kOriginX + x, y0 = kOriginY + y, x1 = x0 + cw - 1, y1 = y0 + ch - 1;
                    Quad q;
                    q.layer = layer * 2;
                    q.serial = serial++, q.object = g_object;
                    q.texture = std::move(texture);
                    auto vtx = [&](float px, float py, float s, float t) {
                        bozo::render::Vertex p;
                        p.x = px;
                        p.y = py;
                        p.u = s;
                        p.v = t;
                        p.rgba = rgba;
                        return p;
                    };
                    const auto va = vtx(x0, y0, u0, v0), vb = vtx(x1, y0, u1, v0), vc = vtx(x0, y1, u0, v1),
                               vd = vtx(x1, y1, u1, v1);
                    q.v[0] = va, q.v[1] = vb, q.v[2] = vc, q.v[3] = vb, q.v[4] = vd, q.v[5] = vc;
                    quads.push_back(std::move(q));
                }
                x += advance;
            }
        }

        void drawText(uint8_t *ram, R5900Context *ctx, Runtime *)
        {
            g_ram = ram;
            const uint32_t text = ctx->r[4].uw[0];
            ctx->pc = ctx->r[31].uw[0];
            ui::Text a;
            for (uint32_t k = 0; k < 0x40; ++k)
            {
                const char c = static_cast<char>(ram[(text + k) & 0x1FFFFFFu]);
                if (!c)
                    break;
                a.str += c;
            }
            a.slot = r32(ram, text + 0x40);
            a.x = int32_t(r32(ram, text + 0x44)), a.y = int32_t(r32(ram, text + 0x48));
            // The GS keeps 12 integer bits of a coordinate (16 with the 4 fraction bits): the game's (origin + x) x 16
            // drops the rest. The save list's lines come with 0x808080 in their y's high bytes (y 0x80808010 for the
            // first "Unregistered") and land on their rows on the PS2 all the same: wrap the same way.
            a.x = ((a.x + 1728) & 0xFFF) - 1728, a.y = ((a.y + 1824) & 0xFFF) - 1824;
            a.layer = r32(ram, text + 0x4C), a.alpha = r32(ram, text + 0x50), a.colour = r32(ram, text + 0x54);
            a.align = r32(ram, text + 0x58), a.extra = int32_t(r32(ram, text + 0x5C));
            if (static const bool tracePictures = std::getenv("JC2_TRACE_PICTURES") != nullptr; tracePictures)
                std::printf("[jc2:textobj] frame %llu: slot %u at (%d, %d) layer %u alpha %u colour %u align %u extra %d \"%s\"\n",
                            (unsigned long long)g_textFrame, a.slot, a.x, a.y, a.layer, a.alpha, a.colour, a.align, a.extra,
                            a.str.c_str());
            // JC2_TRACE_TEXT=1: each string drawn, again each time it comes back after a frame without it (what a box
            // shows, or would; a line said twice is logged twice).
            static const bool traceText = std::getenv("JC2_TRACE_TEXT") != nullptr;
            if (traceText)
            {
                static std::map<std::string, uint64_t> lastDrawn; // the 2D frame it was last drawn in
                uint64_t &last = lastDrawn[a.str];
                const bool shown = last != 0 && last + 1 >= g_textFrame;
                last = g_textFrame;
                if (!shown)
                    std::printf("[jc2:text] slot %u at (%d, %d): \"%s\"\n", a.slot, a.x, a.y, a.str.c_str());
            }
            if (g_filter.text && !g_filter.text(a))
                return;
            textQuads(ram, a);
        }

        // ---- Numbers: 0x163770(number), a value drawn as text ----
        // number: +0x10 a text record (above; so its font slot is at number +0x50, its layer at +0x5C). When the font
        // slot is loaded, 0x1647E0(number + 0x10, number) writes the value's digits into the record; the original then
        // draws the record as 0x1636E0 does (0x163800). Levels, HP/MP, the battle's experience, reputation and money
        // all come this way, mostly in the numbers font (slot 3).
        constexpr uint32_t kDrawNumber = 0x00163770u;
        constexpr uint32_t kFormatNumber = 0x001647E0u;

        void drawNumber(uint8_t *ram, R5900Context *ctx, Runtime *rt)
        {
            const uint32_t number = ctx->r[4].uw[0], ra = ctx->r[31].uw[0];
            const uint32_t slot = r32(ram, number + 0x50);
            if (slot < 6 && r32(ram, kFontSlots + slot * 0xA0u) == 1)
            {
                // Whole (jc2_call.h): stopped in the middle, its context was taken for its caller's, and the game crashed.
                ctx->r[4].uw[0] = number + 0x10;
                ctx->r[5].uw[0] = number;
                ctx->r[31].uw[0] = ra;
                callWhole(kFormatNumber, ram, ctx, rt);
            }
            ctx->r[4].uw[0] = number + 0x10;
            ctx->r[31].uw[0] = ra;
            drawText(ram, ctx, rt); // returns to ra
        }

        // ---- Box fill: 0x167270(box), a framed box's gradient interior ----
        // box: +0 style, +4/+8 x/y, +0xC/+0x10 w/h, +0x18..+0x24 corner colours 0xRRGGBBAA (top left, bottom left, top
        // right, bottom right), +0x28 modulating colour, +0x2C layer, +0x30/+0x34 animation size (-1: none). Style:
        // 0xB4-byte entries at 0x4E80D0, +0xA4..+0xB0 the fill's insets l/t/r/b (-1: no fill). Each channel is
        // c x mod >> 7; the fill sits just behind its own frame (Z one less).
        constexpr uint32_t kDrawBoxFill = 0x00167270u;
        constexpr uint32_t kBoxStyles = 0x004E80D0u;

        // A box fill's quad (the drawer's arguments, from its box object or from the port's own UI).
        void boxQuads(const uint8_t *ram, const ui::Box &a)
        {
            g_object = ++g_objects;
            const uint32_t style = kBoxStyles + a.style * 0xB4u;
            const int32_t l = static_cast<int32_t>(r32(ram, style + 0xA4)), t = static_cast<int32_t>(r32(ram, style + 0xA8)),
                          r = static_cast<int32_t>(r32(ram, style + 0xAC)), b = static_cast<int32_t>(r32(ram, style + 0xB0));
            if (l < 0)
                return;
            // While the box opens or closes (+0x30/+0x34 not -1) the fill is scaled as its frame is: the inset and
            // the far side each times the animated size over the full one, truncated (0x167270, 0x13D428).
            int32_t fl = l, ft = t, fw = a.w - l - r, fh = a.h - t - b;
            if (a.animW != -1 && a.w)
            {
                const float k = float(a.animW) / float(a.w);
                const int32_t far = int32_t(float(l + fw) * k);
                fl = int32_t(float(l) * k), fw = far - fl;
            }
            if (a.animH != -1 && a.h)
            {
                const float k = float(a.animH) / float(a.h);
                const int32_t far = int32_t(float(t + fh) * k);
                ft = int32_t(float(t) * k), fh = far - ft;
            }
            const float x0 = static_cast<float>(a.x + fl), y0 = static_cast<float>(a.y + ft);
            const float x1 = x0 + static_cast<float>(fw), y1 = y0 + static_cast<float>(fh);
            const uint32_t mod = a.mod;
            auto colour = [&](uint32_t c) {
                uint32_t out = 0;
                for (int k = 0; k < 4; ++k)
                {
                    uint32_t channel = std::min((((c >> (24 - 8 * k)) & 0xFFu) * ((mod >> (24 - 8 * k)) & 0xFFu)) >> 7, 255u);
                    // An untextured fill's colour is the GS's output as is; the overlay reads vertex colours as
                    // modulation (0x80 = 1.0), so the colour goes to that scale (alpha already is).
                    if (k < 3)
                        channel = (channel * 128u + 64u) / 255u;
                    out |= channel << (8 * k);
                }
                return out;
            };
            auto vtx = [&](float px, float py, uint32_t c) {
                bozo::render::Vertex p;
                p.x = kOriginX + px;
                p.y = kOriginY + py;
                p.rgba = colour(c);
                return p;
            };
            const auto tl = vtx(x0, y0, a.colours[0]), bl = vtx(x0, y1, a.colours[1]), tr = vtx(x1, y0, a.colours[2]),
                       br = vtx(x1, y1, a.colours[3]);
            Quad q;
            q.layer = a.layer * 2 + 1;
            q.serial = serial++, q.object = g_object;
            q.v[0] = tl, q.v[1] = tr, q.v[2] = bl, q.v[3] = tr, q.v[4] = br, q.v[5] = bl;
            quads.push_back(std::move(q));
        }

        void drawBoxFill(uint8_t *ram, R5900Context *ctx, Runtime *)
        {
            g_ram = ram;
            const uint32_t box = ctx->r[4].uw[0];
            ctx->pc = ctx->r[31].uw[0];
            ui::Box a;
            a.style = r32(ram, box), a.x = int32_t(r32(ram, box + 4)), a.y = int32_t(r32(ram, box + 8));
            a.w = int32_t(r32(ram, box + 0xC)), a.h = int32_t(r32(ram, box + 0x10));
            for (int k = 0; k < 4; ++k)
                a.colours[k] = r32(ram, box + 0x18 + 4 * k);
            a.mod = r32(ram, box + 0x28), a.layer = r32(ram, box + 0x2C);
            a.animW = int32_t(r32(ram, box + 0x30)), a.animH = int32_t(r32(ram, box + 0x34));
            if (static const bool tracePictures = std::getenv("JC2_TRACE_PICTURES") != nullptr; tracePictures)
                std::printf("[jc2:box] frame %llu: style %u at (%d, %d) size (%d, %d) animated (%d, %d) colours %08x %08x %08x "
                            "%08x mod %08x layer %u\n",
                            (unsigned long long)g_textFrame, a.style, a.x, a.y, a.w, a.h, a.animW, a.animH, a.colours[0],
                            a.colours[1], a.colours[2], a.colours[3], a.mod, a.layer);
            if (g_filter.box && !g_filter.box(a))
                return;
            boxQuads(ram, a);
        }

    } // namespace

    namespace ui
    {
        void setFilter(const Filter &filter) { g_filter = filter; }

        bool picture(const Picture &a)
        {
            if (!g_ram)
                return false;
            const uint32_t node = resourceNode(g_ram, a.id);
            if (!node || !r32(g_ram, node + 0xC) || a.part >= r32(g_ram, node + 4) || !(r32(g_ram, node + 0x20) & 1u))
                return false;
            pictureQuads(g_ram, node, a);
            return true;
        }

        void text(const Text &a)
        {
            if (g_ram)
                textQuads(g_ram, a);
        }

        void box(const Box &a)
        {
            if (g_ram)
                boxQuads(g_ram, a);
        }

        // As the game's menus build a framed box (traced on the Options page): the style 2 fill, and picture 0x631's
        // corners (parts 16, 18 top, 15, 17 bottom: 32 x 32), top and bottom edges (14, 11: 32 high) and sides (12, 13:
        // 32 wide). A selected button's fill is lit from the left.
        void panel(int32_t x, int32_t y, int32_t w, int32_t h, bool selected, uint32_t layer)
        {
            Box fill;
            fill.x = x, fill.y = y, fill.w = w, fill.h = h, fill.layer = layer;
            if (selected)
            {
                fill.colours[0] = fill.colours[1] = 0x47396080u;
                fill.colours[2] = fill.colours[3] = 0x18131F80u;
            }
            box(fill);
            auto part = [&](uint32_t p, int32_t px, int32_t py, int32_t pw, int32_t ph) {
                Picture a;
                a.id = 0x631, a.part = p, a.x = px, a.y = py, a.w = pw, a.h = ph, a.layer = layer;
                picture(a);
            };
            part(16, x, y, 32, 32);
            part(18, x + w - 32, y, 32, 32);
            part(15, x, y + h - 32, 32, 32);
            part(17, x + w - 32, y + h - 32, 32, 32);
            if (w > 64)
            {
                part(14, x + 32, y, w - 64, 32);
                part(11, x + 32, y + h - 32, w - 64, 32);
            }
            if (h > 64)
            {
                part(12, x, y + 32, 32, h - 64);
                part(13, x + w - 32, y + 32, 32, h - 64);
            }
        }

        int32_t textWidth(uint32_t slot, const std::string &str)
        {
            if (!g_ram || slot >= 6)
                return 0;
            return int32_t(str.size() * r32(g_ram, kFontSlots + slot * 0xA0u + 0x68));
        }
    } // namespace ui

    // Widescreen (16:9): the game's 640 x 448 2D sits in the middle of a picture 853 wide. An untextured box across the
    // whole 640 (a fade, a menu's dimming, a cutscene's bars) spans the wider picture and is left out of the rest. The
    // HUD goes to the edges: the quads are grouped by touching (a panel's frame, its fill, its text and icons: one
    // group), and each group moves by up to 107 px toward its side, by an amount that changes smoothly with where it is
    // and how wide (so a panel sliding in or out moves smoothly, never jumps). A frame showing a full-width picture
    // (a menu's backdrop, the title, a cutscene) keeps all of its 2D centred, as one picture.
    void widen2D()
    {
        constexpr float kSide = 320.0f * 4.0f / 3.0f - 320.0f; // 106.67: the space added at each side
        struct Box
        {
            float x0, y0, x1, y1;
        };
        std::vector<Box> boxes(quads.size());
        bool fullScreen = false;
        for (size_t i = 0; i < quads.size(); ++i)
        {
            Box b{1e9f, 1e9f, -1e9f, -1e9f};
            for (const auto &p : quads[i].v)
                b.x0 = std::min(b.x0, p.x - kOriginX), b.x1 = std::max(b.x1, p.x - kOriginX),
                b.y0 = std::min(b.y0, p.y - kOriginY), b.y1 = std::max(b.y1, p.y - kOriginY);
            boxes[i] = b;
            if (b.x1 - b.x0 >= 600.0f && quads[i].texture)
            {
                fullScreen = true;
                static const bool traceFull = std::getenv("JC2_TRACE_WIDE_FULL") != nullptr;
                if (traceFull)
                    std::fprintf(stderr, "[jc2:wide] full-width quad x %.0f..%.0f y %.0f..%.0f textured %d rgba %08x layer %u\n",
                                 b.x0, b.x1, b.y0, b.y1, quads[i].texture != nullptr, quads[i].v[0].rgba, quads[i].layer);
            }
        }
        // The full-width boxes to the picture's edges, and out of the groups (a fade would join the whole HUD in one).
        std::vector<bool> wide(quads.size(), false);
        for (size_t i = 0; i < quads.size(); ++i)
            if (!quads[i].texture && boxes[i].x0 <= 1.0f && boxes[i].x1 >= 639.0f)
            {
                wide[i] = true;
                for (auto &p : quads[i].v)
                    p.x = p.x <= kOriginX + 1.0f ? kOriginX - kSide : p.x >= kOriginX + 639.0f ? kOriginX + 640.0f + kSide : p.x;
            }
        static const bool anchorOff = [] {
            const char *v = std::getenv("JC2_WIDE_HUD");
            return v && v[0] == '0';
        }();
        // What each drawing call (a picture, a text, a box) was given last frame, to follow it into this one (below).
        struct Given
        {
            Box box;
            float shift;
        };
        using Key = std::tuple<uint32_t, uint32_t, uint32_t, const void *>; // picture, part, layer, texture
        static std::multimap<Key, Given> previous;
        static const bool traceQuads = [] {
            const char *v = std::getenv("JC2_TRACE_WIDE_HUD");
            return v && v[0] == 'q';
        }();
        static uint32_t quadFrame = 0;
        ++quadFrame;
        // JC2_TRACE_WIDE_HUD=q: every picture's place and shift, every frame (a shift that jumps shows as a glitch).
        auto traceQuad = [&](size_t i, float shift) {
            if (traceQuads && quads[i].picture)
                std::fprintf(stderr, "[jc2:wideq] %u %x %u %.0f %.0f %.0f\n", quadFrame, quads[i].picture, quads[i].part,
                             boxes[i].x0, boxes[i].y0, shift);
        };
        if (fullScreen || anchorOff)
        {
            previous.clear();
            for (size_t i = 0; i < quads.size(); ++i)
                traceQuad(i, 0.0f);
            return;
        }
        // The speakers' portraits (one picture about 256 x 256 against a side of the screen: 0xC79 at (0, 160)) belong to
        // their side: -1 left, 1 right. They stay out of the groups, and the speech bubble (picture 0x694) with its text
        // goes with the portrait it touches. Grouped like the rest, the portrait stood at the picture's edge alone and
        // came 107 px in once its bubble had opened (656 px wide together: too wide for an edge), at every line.
        constexpr uint32_t kBubble = 0x694;
        std::map<uint32_t, Box> pictures;
        for (size_t i = 0; i < quads.size(); ++i)
            if (quads[i].picture)
            {
                auto [it, fresh] = pictures.try_emplace(quads[i].object, boxes[i]);
                Box &g = it->second;
                g.x0 = std::min(g.x0, boxes[i].x0), g.x1 = std::max(g.x1, boxes[i].x1);
                g.y0 = std::min(g.y0, boxes[i].y0), g.y1 = std::max(g.y1, boxes[i].y1);
            }
        std::vector<std::pair<Box, int>> portraits;
        std::vector<int> portrait(quads.size(), 0);
        for (const auto &[object, g] : pictures)
        {
            const float w = g.x1 - g.x0, h = g.y1 - g.y0;
            const int side = w < 200.0f || w > 300.0f || h < 200.0f ? 0 : g.x0 <= 1.0f ? -1 : g.x1 >= 639.0f ? 1 : 0;
            if (!side)
                continue;
            // A picture another one carries on is a piece of a backdrop, not a portrait (the title is two halves, 320 wide
            // each: taken for portraits, they stood 213 px apart).
            const float inner = side < 0 ? g.x1 : g.x0;
            bool piece = false;
            for (const auto &[other, o] : pictures)
                if (other != object && std::fabs((side < 0 ? o.x0 : o.x1) - inner) <= 2.0f &&
                    std::min(o.y1, g.y1) - std::max(o.y0, g.y0) > h / 2.0f)
                    piece = true;
            if (piece)
                continue;
            portraits.emplace_back(g, side);
            for (size_t i = 0; i < quads.size(); ++i)
                if (quads[i].picture && quads[i].object == object)
                    portrait[i] = side;
        }
        // The battle's action gauges (picture 0x6DE part 16, and what is drawn inside them) are the party's: right, out of
        // the groups too. They reach under the enemy's panel, so the two panels (16..248 and 408..640) and the gauges
        // made one group, 632 px wide, in the middle: both panels slid in at the edges and jumped 107 px in as the last
        // gauge arrived, and out again when the gauges went.
        constexpr uint32_t kBattle = 0x6DE, kGauge = 16;
        std::vector<Box> gauges;
        for (size_t i = 0; i < quads.size(); ++i)
            if (quads[i].picture == kBattle && quads[i].part == kGauge)
                gauges.push_back(pictures[quads[i].object]);
        if (!gauges.empty())
            for (size_t i = 0; i < quads.size(); ++i)
                for (const Box &g : gauges)
                    if (!wide[i] && boxes[i].x0 >= g.x0 - 1.0f && boxes[i].x1 <= g.x1 + 1.0f && boxes[i].y0 >= g.y0 - 1.0f &&
                        boxes[i].y1 <= g.y1 + 1.0f)
                        portrait[i] = 1;
        // Groups: quads whose boxes touch (within 6 px).
        std::vector<size_t> parent(quads.size());
        for (size_t i = 0; i < parent.size(); ++i)
            parent[i] = i;
        auto root = [&](size_t i) {
            while (parent[i] != i)
                i = parent[i] = parent[parent[i]];
            return i;
        };
        // Within 16 px side by side (a menu's list and the panel beside it: the Options page's list ends at 224, its
        // description and pages start at 240), within 6 px one above the other.
        constexpr float kTouch = 6.0f, kBeside = 16.0f;
        for (size_t i = 0; i < quads.size(); ++i)
            for (size_t j = i + 1; j < quads.size(); ++j)
            {
                if (wide[i] || wide[j] || portrait[i] || portrait[j])
                    continue;
                const Box &a = boxes[i], &b = boxes[j];
                if (a.x0 <= b.x1 + kBeside && b.x0 <= a.x1 + kBeside && a.y0 <= b.y1 + kTouch && b.y0 <= a.y1 + kTouch)
                    parent[root(i)] = root(j);
            }
        std::map<size_t, Box> groups;
        std::map<size_t, bool> bubbles;
        for (size_t i = 0; i < quads.size(); ++i)
        {
            if (wide[i] || portrait[i])
                continue;
            if (quads[i].picture == kBubble)
                bubbles[root(i)] = true;
            auto [it, fresh] = groups.try_emplace(root(i), boxes[i]);
            if (!fresh)
            {
                Box &g = it->second;
                g.x0 = std::min(g.x0, boxes[i].x0), g.x1 = std::max(g.x1, boxes[i].x1);
                g.y0 = std::min(g.y0, boxes[i].y0), g.y1 = std::max(g.y1, boxes[i].y1);
            }
        }
        static const bool traceGroups = std::getenv("JC2_TRACE_WIDE_HUD") != nullptr;
        static uint32_t traceFrame = 0;
        if (traceGroups && traceFrame++ % (std::getenv("JC2_TRACE_WIDE_HUD")[0] == 'a' ? 1u : 300u) == 0u)
            for (const auto &[r, g] : groups)
                std::fprintf(stderr, "[jc2:wide] frame %u group x %.0f..%.0f y %.0f..%.0f\n", traceFrame - 1, g.x0, g.x1,
                             g.y0, g.y1);
        // A group's shift, from -1 (107 px left) to 1 (as much right), continuous in its position and width:
        // - near an edge (its left side from 64 to 32 px in, its right side from 576 to 608): toward that edge, fully
        //   up to 440 wide, not at all from 470 (the battle's party panel 217..648, 431 wide, goes right; the Options
        //   page's list and description 0..560 and the title's Load box 80..568 stay); near both (a dialogue box, the
        //   field menu's top) the two cancel. The width is what shows of it (the battle's "Command" label joins the
        //   party's panel while it still slides in from beyond the right side);
        // - elsewhere: by its centre's third (from 234 to 194 px: left, from 406 to 446: right), fully up to 380 wide,
        //   not at all from 420.
        auto ramp = [](float v, float from, float to) { return std::clamp((v - from) / (to - from), 0.0f, 1.0f); };
        std::map<size_t, float> shifts;
        for (const auto &[r, g] : groups)
        {
            const float width = g.x1 - g.x0, centre = (g.x0 + g.x1) / 2.0f;
            const float nearL = ramp(g.x0, 64.0f, 32.0f), nearR = ramp(g.x1, 576.0f, 608.0f);
            const float shown = std::min(g.x1, 640.0f) - std::max(g.x0, 0.0f);
            const float edge = (nearR - nearL) * ramp(shown, 470.0f, 440.0f);
            const float third = (ramp(centre, 406.0f, 446.0f) - ramp(centre, 234.0f, 194.0f)) * ramp(width, 420.0f, 380.0f);
            shifts[r] = std::clamp(edge + (1.0f - std::max(nearL, nearR)) * third, -1.0f, 1.0f) * kSide;
            if (!bubbles.count(r))
                continue;
            // A bubble between two portraits goes with the one it leans away from (it opens toward the middle).
            bool left = false, right = false;
            for (const auto &[b, side] : portraits)
                if (g.x0 <= b.x1 + kBeside && b.x0 <= g.x1 + kBeside && g.y0 <= b.y1 + kTouch && b.y0 <= g.y1 + kTouch)
                    (side < 0 ? left : right) = true;
            if (left || right)
                shifts[r] = left && (!right || centre >= 320.0f) ? -kSide : kSide;
        }
        // A group that changes changes its shift: the field menu's top panels slide in from both sides, each at its edge,
        // and are one group across the screen from the frame they meet. What was there last frame then glides to its new
        // place, 14 px a frame, instead of jumping. Followed by drawing call (its picture or texture); one
        // that is new goes with what it touches in its group, or else has its place at once.
        constexpr float kGlide = 14.0f;
        struct Call
        {
            Box box;
            Key key;
            size_t group;
            float target, shift;
            bool followed;
        };
        std::map<std::pair<uint32_t, size_t>, Call> calls; // by drawing call and group (a packet may draw several panels)
        auto callOf = [&](size_t i) { return std::pair(quads[i].object, portrait[i] ? quads.size() : root(i)); };
        for (size_t i = 0; i < quads.size(); ++i)
        {
            if (wide[i])
                continue;
            const Quad &q = quads[i];
            const float target = portrait[i] ? portrait[i] * kSide : shifts[root(i)];
            auto [it, fresh] = calls.try_emplace(
                callOf(i), Call{boxes[i], Key{q.picture, q.part, q.layer, q.picture ? nullptr : q.texture.get()},
                               callOf(i).second, target, target, false});
            if (fresh)
                continue;
            Box &g = it->second.box;
            g.x0 = std::min(g.x0, boxes[i].x0), g.x1 = std::max(g.x1, boxes[i].x1);
            g.y0 = std::min(g.y0, boxes[i].y0), g.y1 = std::max(g.y1, boxes[i].y1);
        }
        // Which of last frame's calls each one is: the pieces of a panel move alike, so of the places it may come from, the
        // one most calls agree on (two panels that meet, or pass each other, keep their own), then the nearest.
        auto step = [](const Given &from, const Box &to) {
            return std::pair(std::lround(to.x0 - from.box.x0), std::lround(to.y0 - from.box.y0));
        };
        auto within = [](const std::pair<long, long> &d) { return std::labs(d.first) <= 80 && std::labs(d.second) <= 96; };
        std::map<std::pair<long, long>, int> moves;
        for (const auto &[id, c] : calls)
            for (auto [it, end] = previous.equal_range(c.key); it != end; ++it)
                if (const auto d = step(it->second, c.box); within(d))
                    ++moves[d];
        for (auto &[id, c] : calls)
        {
            int most = 0;
            long nearest = 0;
            for (auto [it, end] = previous.equal_range(c.key); it != end; ++it)
            {
                const auto d = step(it->second, c.box);
                if (!within(d))
                    continue;
                const int votes = moves[d];
                const long far = std::labs(d.first) + std::labs(d.second);
                if (votes > most || (votes == most && far < nearest))
                    most = votes, nearest = far, c.shift = it->second.shift;
            }
            if ((c.followed = most > 0))
                c.shift += std::clamp(c.target - c.shift, -kGlide, kGlide);
        }
        for (auto &[id, c] : calls)
            if (!c.followed)
                for (const auto &[other, o] : calls)
                    if (o.followed && o.group == c.group && o.box.x0 <= c.box.x1 + 1.0f && c.box.x0 <= o.box.x1 + 1.0f &&
                        o.box.y0 <= c.box.y1 + 1.0f && c.box.y0 <= o.box.y1 + 1.0f)
                    {
                        c.shift = o.shift;
                        break;
                    }
        previous.clear();
        for (const auto &[object, c] : calls)
            previous.emplace(c.key, Given{c.box, c.shift});
        for (size_t i = 0; i < quads.size(); ++i)
        {
            if (wide[i])
                continue;
            const float shift = calls.at(callOf(i)).shift;
            traceQuad(i, shift);
            if (shift != 0.0f)
                for (auto &p : quads[i].v)
                    p.x += shift;
        }
    }

    // A quad's triangles cut at the picture's sides (the scissor the GS would have): the renderer draws the 2D over the
    // whole window, so a panel sliding off the picture showed in the black bars beside it. The cut triangles go to `out`.
    void clipToPicture(const Quad &q, float side, std::vector<bozo::render::Vertex> &out)
    {
        using bozo::render::Vertex;
        const float lowX = kOriginX - side, highX = kOriginX + 640.0f + side, lowY = kOriginY, highY = kOriginY + 448.0f;
        std::vector<Vertex> poly, next;
        // Keeps the part of the polygon on the side of `edge` where sign * (coordinate - edge) >= 0.
        auto cut = [&](float Vertex::*axis, float edge, float sign) {
            next.clear();
            for (size_t i = 0; i < poly.size(); ++i)
            {
                const Vertex &a = poly[i], &b = poly[(i + 1) % poly.size()];
                const float da = sign * (a.*axis - edge), db = sign * (b.*axis - edge);
                if (da >= 0.0f)
                    next.push_back(a);
                if ((da >= 0.0f) != (db >= 0.0f))
                {
                    const float t = da / (da - db);
                    Vertex m = a;
                    m.x += (b.x - a.x) * t, m.y += (b.y - a.y) * t, m.u += (b.u - a.u) * t, m.v += (b.v - a.v) * t;
                    m.*axis = edge;
                    m.rgba = 0;
                    for (int k = 0; k < 32; k += 8)
                    {
                        const float ca = float((a.rgba >> k) & 0xFFu), cb = float((b.rgba >> k) & 0xFFu);
                        m.rgba |= uint32_t(std::lround(ca + (cb - ca) * t)) << k;
                    }
                    next.push_back(m);
                }
            }
            poly.swap(next);
        };
        for (size_t t = 0; t < 6; t += 3)
        {
            poly.assign({q.v[t], q.v[t + 1], q.v[t + 2]});
            cut(&Vertex::x, lowX, 1.0f), cut(&Vertex::x, highX, -1.0f);
            cut(&Vertex::y, lowY, 1.0f), cut(&Vertex::y, highY, -1.0f);
            for (size_t i = 1; i + 1 < poly.size(); ++i)
                out.insert(out.end(), {poly[0], poly[i], poly[i + 1]});
        }
    }

    // The frame's pictures to the renderer: far layers first (a larger layer is farther). Within a layer the game
    // puts each drawing call's packet at the head of the layer's list, so the GS draws the last call first, each call's
    // own primitives in order (a PCSX2 dump of the shop's Buy list: the "Items Bag:" label, submitted after the
    // clerk's speech bubble on layer 11, goes to the GS before it and is covered, at the same Z 0xF42450; layer 29's
    // panels likewise, the last submitted first). The GS's Z is 0xF42400 + 4 x (31 - layer), ZTST GEQUAL.
    void flush2D()
    {
        ++g_textFrame;
        std::stable_sort(quads.begin(), quads.end(), [](const Quad &a, const Quad &b) {
            return std::tie(b.layer, b.object, a.serial) < std::tie(a.layer, a.object, b.serial);
        });
        bozo::render::Material material;
        material.blend = bozo::render::Material::Blend::Alpha;
        material.depthTest = false;
        material.depthWrite = false;
        material.clampU = material.clampV = true;
        if (widescreen())
            widen2D();
        const float side = widescreen() ? 320.0f * 4.0f / 3.0f - 320.0f : 0.0f; // as widen2D's kSide
        std::vector<bozo::render::Vertex> clipped;
        for (const Quad &q : quads)
        {
            material.textured = q.texture != nullptr;
            material.tex0 = q.texture ? q.texture->key : 0;
            const bool inside = std::all_of(std::begin(q.v), std::end(q.v), [&](const bozo::render::Vertex &p) {
                return p.x >= kOriginX - side && p.x <= kOriginX + 640.0f + side && p.y >= kOriginY && p.y <= kOriginY + 448.0f;
            });
            if (inside)
            {
                bozo::render::Renderer::instance().drawOverlay(material, q.v, 6, q.texture);
                continue;
            }
            clipped.clear();
            clipToPicture(q, side, clipped);
            if (!clipped.empty())
                bozo::render::Renderer::instance().drawOverlay(material, clipped.data(), uint32_t(clipped.size()), q.texture);
        }
        quads.clear();
        serial = 0, g_objects = 0, g_packetObject = 0;
    }

    // ---- GS packets drawn as they are: the forest map ----
    // The forest map in the lower left (Options' Auto-map, the word at 0x879FA8; built by 0x2461F0 through 0x248728
    // and 0x249A40, which commit to packet buffer 1 from 0x248E20 and 0x249B64) is plain GS packets: DMA tags with VIF
    // DIRECT, then GIF PACKED A+D writes. FRAME is the 640 x 224 field (y doubles here), XYOFFSET, SCISSOR (the map's
    // box), ALPHA (Cs - Cd) As + Cd, TEXA, TEX0 (8-bit pages with CT16 CLUTs), PRIM, RGBAQ, ST or UV, XYZ2: a dark
    // sprite behind, the room pieces (strips, UV), the frame (strips, untextured) and Nico's arrow (a strip, ST).
    // Sprites, triangles, strips and fans become the overlay's triangles, clipped to the scissor; textures are the
    // pages as uploaded (jc2_meshes.cpp keeps where each transfer's pixels are).
    // behind: the triangles go there instead (untextured, the GS's own colours), to be drawn under the frame's 3D (the
    // battle results' backdrop).
    void gifPacket2D(const uint8_t *ram, uint32_t at, uint32_t qwords, uint32_t layer, std::vector<bozo::render::Vertex> *behind)
    {
        if (!g_packetObject)
            g_packetObject = ++g_objects;
        g_object = g_packetObject;
        struct V
        {
            float x, y, u, v;
            uint32_t rgba;
        };
        uint64_t prim = 0, rgbaq = 0x3F80000000000000ull, st = 0, uvReg = 0, tex0 = 0, texa = 0x0000008000000000ull;
        float q = 1.0f, ox = 0, oy = 0, yScale = 2.0f;
        float cx0 = 0, cy0 = 0, cx1 = 640, cy1 = 448; // the scissor, in the 640 x 448 frame
        V queue[3];
        unsigned queued = 0, kicks = 0;
        std::shared_ptr<const bozo::render::Texture> texture;
        uint64_t textureTex0 = ~0ull, textureTexa = ~0ull;
        auto word = [&](uint32_t a) { return r32(ram, a); };
        auto asFloat = [](uint32_t w) {
            float f;
            std::memcpy(&f, &w, 4);
            return f;
        };

        // A triangle, clipped to the scissor (Sutherland-Hodgman), as the overlay's triangles.
        auto triangle = [&](const V &a, const V &b, const V &c, const std::shared_ptr<const bozo::render::Texture> &tex) {
            std::vector<V> poly{a, b, c}, next;
            auto clip = [&](auto inside, auto cut) {
                next.clear();
                for (size_t i = 0; i < poly.size(); ++i)
                {
                    const V &p = poly[i], &n = poly[(i + 1) % poly.size()];
                    const bool pin = inside(p), nin = inside(n);
                    if (pin)
                        next.push_back(p);
                    if (pin != nin)
                    {
                        const float t = cut(p, n);
                        V m;
                        m.x = p.x + (n.x - p.x) * t, m.y = p.y + (n.y - p.y) * t;
                        m.u = p.u + (n.u - p.u) * t, m.v = p.v + (n.v - p.v) * t;
                        m.rgba = 0;
                        for (int k = 0; k < 32; k += 8)
                        {
                            const float cp = float((p.rgba >> k) & 0xFFu), cn = float((n.rgba >> k) & 0xFFu);
                            m.rgba |= uint32_t(std::lround(cp + (cn - cp) * t)) << k;
                        }
                        next.push_back(m);
                    }
                }
                poly.swap(next);
            };
            clip([&](const V &p) { return p.x >= cx0; }, [&](const V &p, const V &n) { return (cx0 - p.x) / (n.x - p.x); });
            clip([&](const V &p) { return p.x <= cx1; }, [&](const V &p, const V &n) { return (cx1 - p.x) / (n.x - p.x); });
            clip([&](const V &p) { return p.y >= cy0; }, [&](const V &p, const V &n) { return (cy0 - p.y) / (n.y - p.y); });
            clip([&](const V &p) { return p.y <= cy1; }, [&](const V &p, const V &n) { return (cy1 - p.y) / (n.y - p.y); });
            auto vertex = [&](const V &p) {
                bozo::render::Vertex o;
                o.x = kOriginX + p.x, o.y = kOriginY + p.y, o.u = p.u, o.v = p.v, o.rgba = p.rgba;
                return o;
            };
            if (behind)
            {
                if (!tex)
                    for (size_t i = 1; i + 1 < poly.size(); ++i)
                        for (const V *p : {&poly[0], &poly[i], &poly[i + 1]})
                            behind->push_back(vertex(*p));
                return;
            }
            for (size_t i = 1; i + 1 < poly.size(); ++i)
            {
                Quad out;
                out.layer = layer * 2;
                out.serial = serial++, out.object = g_object;
                out.texture = tex;
                out.v[0] = vertex(poly[0]), out.v[1] = vertex(poly[i]), out.v[2] = vertex(poly[i + 1]);
                out.v[3] = out.v[4] = out.v[5] = out.v[0]; // no second triangle
                quads.push_back(std::move(out));
            }
        };

        // A vertex: XYZ2 with the current colour and texture coordinates.
        auto kick = [&](uint32_t xy, bool draw) {
            const bool textured = (prim >> 4) & 1u, uv = (prim >> 8) & 1u, blend = (prim >> 6) & 1u;
            V p;
            p.x = float(xy & 0xFFFFu) / 16.0f - ox;
            p.y = (float(xy >> 16) / 16.0f - oy) * yScale;
            p.u = p.v = 0;
            if (textured)
            {
                const float tw = float(1u << ((tex0 >> 26) & 15u)), th = float(1u << ((tex0 >> 30) & 15u));
                if (uv)
                    p.u = float(uvReg & 0x3FFFu) / 16.0f / tw, p.v = float((uvReg >> 16) & 0x3FFFu) / 16.0f / th;
                else
                {
                    const float qq = q != 0.0f ? q : 1.0f;
                    p.u = asFloat(uint32_t(st)) / qq, p.v = asFloat(uint32_t(st >> 32)) / qq;
                }
            }
            if (textured && (tex0 != textureTex0 || texa != textureTexa))
            {
                textureTex0 = tex0, textureTexa = texa;
                texture = gsPage(ram, tex0, texa);
                static unsigned warned = 0;
                static const bool traceGs = std::getenv("JC2_TRACE_GS_PACKETS") != nullptr;
                if (traceGs)
                {
                    std::printf("[jc2:gs] texture %016llx TEXA %llx: %s %ux%u\n", (unsigned long long)tex0,
                                (unsigned long long)texa, texture ? "decoded" : "none",
                                texture ? texture->width : 0u, texture ? texture->height : 0u);
                    // JC2_DUMP_GS_PAGES=dir: each page texture as raw RGBA (GS alpha), tex0_wxh.rgba.
                    if (const char *dir = std::getenv("JC2_DUMP_GS_PAGES"); dir && texture)
                    {
                        char name[512];
                        std::snprintf(name, sizeof name, "%s/%016llx_%ux%u.rgba", dir, (unsigned long long)tex0,
                                      texture->width, texture->height);
                        if (FILE *f = std::fopen(name, "wb"))
                        {
                            std::fwrite(texture->rgba.data(), 4, texture->rgba.size(), f);
                            std::fclose(f);
                        }
                    }
                }
                if (!texture && warned < 8)
                {
                    ++warned;
                    std::fprintf(stderr, "[jc2:2d] GS packet texture %016llx (TEXA %llx): no upload known\n",
                                 (unsigned long long)tex0, (unsigned long long)texa);
                }
            }
            uint32_t c = uint32_t(rgbaq);
            if (textured && ((tex0 >> 35) & 3u) == 1u) // decal: the texture as is
                c = 0x80808080u;
            else if (!textured && !behind) // an untextured colour is the GS's output: to the overlay's modulation (0x80 = 1.0)
            {
                uint32_t m = c & 0xFF000000u;
                for (int k = 0; k < 24; k += 8)
                    m |= ((((c >> k) & 0xFFu) * 128u + 64u) / 255u) << k;
                c = m;
            }
            if (!blend)
                c = (c & 0xFFFFFFu) | 0x80000000u;
            p.rgba = c;
            const uint32_t type = uint32_t(prim) & 7u;
            if (type == 6u) // sprite: two corners
            {
                queue[queued++ % 2] = p;
                if (draw && queued % 2 == 0)
                {
                    const V &a = queue[0], &b = queue[1];
                    V tl = a, tr = a, bl = a, br = b;
                    tr.x = b.x, tr.u = b.u;
                    bl.y = b.y, bl.v = b.v;
                    tl.rgba = tr.rgba = bl.rgba = br.rgba = b.rgba; // flat: the last vertex's colour
                    if (textured && !texture)
                        return;
                    triangle(tl, tr, bl, textured ? texture : nullptr);
                    triangle(tr, br, bl, textured ? texture : nullptr);
                }
                return;
            }
            if (type < 3u)
                return; // points and lines: not used by the map
            if (type == 5u && kicks == 0)
                queue[0] = p; // the fan's centre stays
            else
            {
                if (type != 5u)
                    queue[0] = queue[1];
                queue[1] = queue[2];
                queue[2] = p;
            }
            ++kicks;
            const bool full = type == 3u ? kicks % 3 == 0 : kicks >= 3;
            if (!draw || !full || (textured && !texture))
                return;
            triangle(queue[0], queue[1], queue[2], textured ? texture : nullptr);
        };

        auto setPrim = [&](uint64_t value) {
            prim = value & 0x7FFu;
            kicks = queued = 0;
        };
        auto write = [&](uint32_t reg, uint64_t data) {
            switch (reg)
            {
            case 0x00: setPrim(data); break;
            case 0x01: rgbaq = data, q = asFloat(uint32_t(data >> 32)); break;
            case 0x02: st = data; break;
            case 0x03: uvReg = data; break;
            case 0x04: case 0x05: kick(uint32_t(data), true); break;
            case 0x0C: case 0x0D: kick(uint32_t(data), false); break;
            case 0x06: tex0 = data; break;
            case 0x3B: texa = data; break;
            case 0x18:
                ox = float(data & 0xFFFFu) / 16.0f, oy = float((data >> 32) & 0xFFFFu) / 16.0f;
                break;
            case 0x40:
            {
                const uint32_t x0 = data & 0x7FFu, x1 = (data >> 16) & 0x7FFu;
                const uint32_t y0 = (data >> 32) & 0x7FFu, y1 = (data >> 48) & 0x7FFu;
                if (x0 == 0 && y0 == 0 && x1 >= 639u)
                    yScale = y1 < 240u ? 2.0f : 1.0f; // the whole frame: a 224-line field or a 448-line frame
                cx0 = float(x0), cx1 = float(x1 + 1u);
                cy0 = float(y0) * yScale, cy1 = float(y1 + 1u) * yScale;
                break;
            }
            default: break;
            }
        };

        // The GIF data of a DIRECT: tags and their PACKED registers.
        auto gif = [&](uint32_t g, uint32_t end) {
            while (g + 16u <= end)
            {
                const uint64_t lo = uint64_t(word(g)) | uint64_t(word(g + 4)) << 32;
                const uint64_t regs = uint64_t(word(g + 8)) | uint64_t(word(g + 12)) << 32;
                g += 16u;
                const uint32_t nloop = uint32_t(lo) & 0x7FFFu, flg = uint32_t(lo >> 58) & 3u;
                uint32_t nreg = uint32_t(lo >> 60) & 15u;
                if (!nreg)
                    nreg = 16u;
                if ((lo >> 46) & 1u)
                    setPrim(lo >> 47);
                if (flg == 0u)
                {
                    for (uint32_t i = 0; i < nloop && g + 16u <= end; ++i)
                        for (uint32_t r = 0; r < nreg && g + 16u <= end; ++r, g += 16u)
                        {
                            const uint32_t w0 = word(g), w1 = word(g + 4), w2 = word(g + 8), w3 = word(g + 12);
                            switch ((regs >> (4u * r)) & 15u)
                            {
                            case 0x0: setPrim(w0); break;
                            case 0x1:
                                rgbaq = (w0 & 0xFFu) | (w1 & 0xFFu) << 8 | (w2 & 0xFFu) << 16 | uint64_t(w3 & 0xFFu) << 24 |
                                        (rgbaq & 0xFFFFFFFF00000000ull);
                                break;
                            case 0x2: st = uint64_t(w0) | uint64_t(w1) << 32, q = asFloat(w2); break;
                            case 0x3: uvReg = (w0 & 0x3FFFu) | (w1 & 0x3FFFu) << 16; break;
                            case 0x4: case 0x5:
                                kick((w0 & 0xFFFFu) | (w1 & 0xFFFFu) << 16, !((w3 >> 15) & 1u));
                                break;
                            case 0xE: write(w2 & 0xFFu, uint64_t(w0) | uint64_t(w1) << 32); break;
                            default: break;
                            }
                        }
                }
                else if (flg == 1u)
                    g += (nloop * nreg + 1u) / 2u * 16u; // REGLIST: not used by the map
                else
                    g += nloop * 16u; // IMAGE
            }
        };

        // The DMA chain: tags with VIF codes; DIRECT (0x50) / DIRECTHL (0x51) carry GIF data.
        uint32_t a = at;
        const uint32_t end = at + qwords * 16u;
        while (a + 16u <= end)
        {
            const uint32_t tag = word(a), code = word(a + 12), id = (tag >> 28) & 7u, qwc = tag & 0xFFFFu;
            if (((code >> 24) & 0x7Fu) == 0x50u || ((code >> 24) & 0x7Fu) == 0x51u)
                gif(a + 16u, std::min(end, a + 16u + (code & 0xFFFFu) * 16u));
            if (id == 0u || id >= 6u)
                break; // refe, ret, end
            a += 16u + qwc * 16u;
        }
    }

    // A TIM2 picture (its header in EE memory) decoded, for the 3D models' textures (runtime/jc2_meshes.cpp).
    size_t pictureCacheSize() { return pictures.size(); } // bring-up: the decoded pictures kept
    // A save state was loaded: the pictures decoded from the old guest memory go.
    void reset2D()
    {
        pictures.clear();
        quads.clear();
        serial = 0, g_objects = 0, g_packetObject = 0;
    }

    std::shared_ptr<const bozo::render::Texture> decodeTim2Picture(const uint8_t *header, uint32_t palette, uint64_t key)
    {
        return decodePicture(header, palette, key);
    }

    void install2D(bozo::port::Registry &r)
    {
        r.registerFunction(kDrawPicture, drawPicture);
        r.registerFunction(kDrawText, drawText);
        r.registerFunction(kDrawNumber, drawNumber);
        r.registerFunction(kDrawBoxFill, drawBoxFill);
    }
// The disc image the game plays (jc2_main.cpp): the fonts are read from it when there are no extracted disc files.
void setDiscImage(const std::string &path) { g_discImage = path; }
} // namespace jc2
