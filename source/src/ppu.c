#include "ppu.h"

#include <string.h>

enum {
    LAYER_BG0 = 0,
    LAYER_BG1 = 1,
    LAYER_BG2 = 2,
    LAYER_BG3 = 3,
    LAYER_OBJ = 4,
    LAYER_BD  = 5
};

typedef struct {
    uint16_t color;
    uint8_t layer;
    uint8_t prio;
    bool obj_semi_trans;
} PixelInfo;

static inline uint16_t pal_read16(const GbaBus *bus, uint32_t idx) {
    uint32_t off = (idx & 0x1FFu) * 2u;
    return (uint16_t)(bus->palette[off] | ((uint16_t)bus->palette[off + 1u] << 8));
}

static inline uint32_t bgr555_to_argb8888(uint16_t c) {
    uint32_t r = (uint32_t)((c & 0x1Fu) * 255u / 31u);
    uint32_t g = (uint32_t)(((c >> 5) & 0x1Fu) * 255u / 31u);
    uint32_t b = (uint32_t)(((c >> 10) & 0x1Fu) * 255u / 31u);
    return 0xFF000000u | (r << 16) | (g << 8) | b;
}

static inline int32_t sign_ext28(uint32_t v) {
    v &= 0x0FFFFFFFu;
    if (v & 0x08000000u) {
        v |= 0xF0000000u;
    }
    return (int32_t)v;
}

static uint32_t io_read32_ppu(const GbaBus *bus, uint32_t off) {
    return (uint32_t)bus->io[off] |
           ((uint32_t)bus->io[off + 1u] << 8) |
           ((uint32_t)bus->io[off + 2u] << 16) |
           ((uint32_t)bus->io[off + 3u] << 24);
}

static void latch_affine_refs(GbaPpu *ppu) {
    ppu->bg2_ref_x = sign_ext28(io_read32_ppu(ppu->bus, 0x28u));
    ppu->bg2_ref_y = sign_ext28(io_read32_ppu(ppu->bus, 0x2Cu));
    ppu->bg3_ref_x = sign_ext28(io_read32_ppu(ppu->bus, 0x38u));
    ppu->bg3_ref_y = sign_ext28(io_read32_ppu(ppu->bus, 0x3Cu));
}

void gba_ppu_init(GbaPpu *ppu, GbaBus *bus, GbaHw *hw) {
    if (!ppu) {
        return;
    }
    memset(ppu, 0, sizeof(*ppu));
    ppu->bus = bus;
    ppu->hw = hw;
    gba_ppu_reset(ppu);
}

void gba_ppu_reset(GbaPpu *ppu) {
    if (!ppu) {
        return;
    }
    memset(ppu->framebuffer, 0, sizeof(ppu->framebuffer));
    ppu->scanline = 0;
    ppu->cycle_in_line = 0;
    ppu->in_hblank = false;
    ppu->bg2_ref_x = 0;
    ppu->bg2_ref_y = 0;
    ppu->bg3_ref_x = 0;
    ppu->bg3_ref_y = 0;
}

static uint16_t blend_colors(uint16_t top, uint16_t bot, int eva, int evb) {
    int r = (((top & 0x1F) * eva) + ((bot & 0x1F) * evb)) >> 4;
    int g = ((((top >> 5) & 0x1F) * eva) + (((bot >> 5) & 0x1F) * evb)) >> 4;
    int b = ((((top >> 10) & 0x1F) * eva) + (((bot >> 10) & 0x1F) * evb)) >> 4;
    if (r > 31) r = 31;
    if (g > 31) g = 31;
    if (b > 31) b = 31;
    return (uint16_t)(r | (g << 5) | (b << 10));
}

static uint16_t brighten_color(uint16_t c, int evy, bool darken) {
    int r = c & 0x1F;
    int g = (c >> 5) & 0x1F;
    int b = (c >> 10) & 0x1F;
    if (darken) {
        r -= (r * evy) >> 4;
        g -= (g * evy) >> 4;
        b -= (b * evy) >> 4;
    } else {
        r += ((31 - r) * evy) >> 4;
        g += ((31 - g) * evy) >> 4;
        b += ((31 - b) * evy) >> 4;
    }
    return (uint16_t)(r | (g << 5) | (b << 10));
}

static void render_bg_text(const GbaPpu *ppu, int bg, int y, uint16_t bg_line[GBA_SCREEN_W]) {
    uint16_t cnt = gba_io_read16(ppu->bus, (uint32_t)(IO_BG0CNT + bg * 2));
    uint32_t char_base = ((cnt >> 2) & 3u) * 0x4000u;
    bool color_8bpp = (cnt & (1u << 7)) != 0u;
    uint32_t map_base = ((cnt >> 8) & 0x1Fu) * 0x800u;
    uint32_t size_mode = (cnt >> 14) & 3u;

    uint32_t map_w = (size_mode & 1u) ? 512u : 256u;
    uint32_t map_h = (size_mode & 2u) ? 512u : 256u;

    uint16_t hofs = gba_io_read16(ppu->bus, (uint32_t)(IO_BG0HOFS + bg * 4)) & 0x1FFu;
    uint16_t vofs = gba_io_read16(ppu->bus, (uint32_t)(IO_BG0VOFS + bg * 4)) & 0x1FFu;

    uint32_t sy = ((uint32_t)y + vofs) % map_h;
    uint32_t tile_y = sy >> 3;
    uint32_t fine_y = sy & 7u;

    for (int x = 0; x < GBA_SCREEN_W; ++x) {
        uint32_t sx = ((uint32_t)x + hofs) % map_w;
        uint32_t tile_x = sx >> 3;
        uint32_t fine_x = sx & 7u;

        uint32_t screen_block = 0;
        if (tile_x >= 32u) {
            screen_block += 1u;
        }
        if (tile_y >= 32u) {
            screen_block += (size_mode == 3u) ? 2u : 1u;
        }
        uint32_t entry_addr = map_base + screen_block * 0x800u +
                              ((tile_y & 31u) * 32u + (tile_x & 31u)) * 2u;
        uint16_t entry = (uint16_t)(ppu->bus->vram[entry_addr] |
                                    ((uint16_t)ppu->bus->vram[entry_addr + 1u] << 8));

        uint32_t tile_id = entry & 0x3FFu;
        bool hflip = (entry & (1u << 10)) != 0u;
        bool vflip = (entry & (1u << 11)) != 0u;
        uint32_t pal_bank = (entry >> 12) & 0xFu;

        uint32_t px = hflip ? (7u - fine_x) : fine_x;
        uint32_t py = vflip ? (7u - fine_y) : fine_y;

        if (color_8bpp) {
            uint32_t addr = char_base + tile_id * 64u + py * 8u + px;
            if (addr < 0x10000u) {
                uint8_t cidx = ppu->bus->vram[addr];
                bg_line[x] = (cidx == 0u) ? 0x8000u : pal_read16(ppu->bus, cidx);
            }
        } else {
            uint32_t addr = char_base + tile_id * 32u + py * 4u + (px >> 1);
            if (addr < 0x10000u) {
                uint8_t byte = ppu->bus->vram[addr];
                uint8_t cidx = (px & 1u) ? (byte >> 4) : (byte & 0xFu);
                bg_line[x] = (cidx == 0u) ? 0x8000u : pal_read16(ppu->bus, pal_bank * 16u + cidx);
            }
        }
    }
}

static void render_bg_affine(const GbaPpu *ppu, int bg, uint16_t bg_line[GBA_SCREEN_W]) {
    uint16_t cnt = gba_io_read16(ppu->bus, (uint32_t)(IO_BG0CNT + bg * 2));
    uint32_t char_base = ((cnt >> 2) & 3u) * 0x4000u;
    uint32_t map_base = ((cnt >> 8) & 0x1Fu) * 0x800u;
    bool wrap = (cnt & (1u << 13)) != 0u;
    uint32_t size_tiles = 16u << ((cnt >> 14) & 3u);
    int32_t size_px = (int32_t)(size_tiles * 8u);

    uint32_t param_off = (bg == 2) ? 0x20u : 0x30u;
    int16_t pa = (int16_t)gba_io_read16(ppu->bus, param_off);
    int16_t pc = (int16_t)gba_io_read16(ppu->bus, param_off + 4u);

    int32_t rx = (bg == 2) ? ppu->bg2_ref_x : ppu->bg3_ref_x;
    int32_t ry = (bg == 2) ? ppu->bg2_ref_y : ppu->bg3_ref_y;

    for (int x = 0; x < GBA_SCREEN_W; ++x) {
        int32_t tx = rx >> 8;
        int32_t ty = ry >> 8;
        rx += pa;
        ry += pc;

        if (wrap) {
            tx %= size_px; if (tx < 0) tx += size_px;
            ty %= size_px; if (ty < 0) ty += size_px;
        } else if (tx < 0 || tx >= size_px || ty < 0 || ty >= size_px) {
            continue;
        }

        uint32_t tile_x = (uint32_t)tx >> 3;
        uint32_t tile_y = (uint32_t)ty >> 3;
        uint8_t tile_id = ppu->bus->vram[map_base + tile_y * size_tiles + tile_x];
        uint32_t addr = char_base + (uint32_t)tile_id * 64u + ((uint32_t)ty & 7u) * 8u + ((uint32_t)tx & 7u);
        if (addr < 0x10000u) {
            uint8_t cidx = ppu->bus->vram[addr];
            if (cidx != 0u) {
                bg_line[x] = pal_read16(ppu->bus, cidx);
            }
        }
    }
}

static void render_sprites(const GbaPpu *ppu, int y, uint16_t dispcnt,
                           uint16_t obj_color[GBA_SCREEN_W], uint8_t obj_prio[GBA_SCREEN_W],
                           bool obj_semi[GBA_SCREEN_W], bool obj_win_mask[GBA_SCREEN_W]) {
    static const int8_t OBJ_W[4][4] = {{8, 16, 32, 64}, {16, 32, 32, 64}, {8, 8, 16, 32}, {8, 8, 8, 8}};
    static const int8_t OBJ_H[4][4] = {{8, 16, 32, 64}, {8, 8, 16, 32}, {16, 32, 32, 64}, {8, 8, 8, 8}};

    bool mapping_1d = (dispcnt & (1u << 6)) != 0u;
    uint32_t min_tile = ((dispcnt & 7u) >= 3u) ? 512u : 0u;

    for (int i = 127; i >= 0; --i) {
        uint32_t base = (uint32_t)i * 8u;
        uint16_t a0 = (uint16_t)(ppu->bus->oam[base] | ((uint16_t)ppu->bus->oam[base + 1u] << 8));
        uint16_t a1 = (uint16_t)(ppu->bus->oam[base + 2u] | ((uint16_t)ppu->bus->oam[base + 3u] << 8));
        uint16_t a2 = (uint16_t)(ppu->bus->oam[base + 4u] | ((uint16_t)ppu->bus->oam[base + 5u] << 8));

        uint32_t aff_mode = (a0 >> 8) & 3u;
        if (aff_mode == 2u) {
            continue; /* Sprite disabilitato */
        }

        uint32_t obj_mode = (a0 >> 10) & 3u;
        if (obj_mode == 3u) {
            continue;
        }

        uint32_t shape = (a0 >> 14) & 3u;
        uint32_t size = (a1 >> 14) & 3u;
        int w = OBJ_W[shape][size];
        int h = OBJ_H[shape][size];

        int spr_y = a0 & 0xFF;
        if (spr_y >= 160) spr_y -= 256;
        int spr_x = a1 & 0x1FF;
        if (spr_x >= 256) spr_x -= 512;

        bool is_affine = (aff_mode & 1u) != 0u;
        bool double_size = (aff_mode == 3u);
        int box_w = double_size ? w * 2 : w;
        int box_h = double_size ? h * 2 : h;

        if (y < spr_y || y >= spr_y + box_h) {
            continue;
        }

        bool color_8bpp = (a0 & (1u << 13)) != 0u;
        uint32_t tile_num = a2 & 0x3FFu;
        if (tile_num < min_tile) {
            continue;
        }
        uint8_t prio = (uint8_t)((a2 >> 10) & 3u);
        uint32_t pal_bank = (a2 >> 12) & 0xFu;

        int16_t pa = 0x100, pb = 0, pc = 0, pd = 0x100;
        if (is_affine) {
            uint32_t aff_idx = (a1 >> 9) & 0x1Fu;
            uint32_t pbase = aff_idx * 32u;
            pa = (int16_t)(ppu->bus->oam[pbase + 6u] | ((uint16_t)ppu->bus->oam[pbase + 7u] << 8));
            pb = (int16_t)(ppu->bus->oam[pbase + 14u] | ((uint16_t)ppu->bus->oam[pbase + 15u] << 8));
            pc = (int16_t)(ppu->bus->oam[pbase + 22u] | ((uint16_t)ppu->bus->oam[pbase + 23u] << 8));
            pd = (int16_t)(ppu->bus->oam[pbase + 30u] | ((uint16_t)ppu->bus->oam[pbase + 31u] << 8));
        }

        bool hflip = !is_affine && ((a1 & (1u << 12)) != 0u);
        bool vflip = !is_affine && ((a1 & (1u << 13)) != 0u);

        int iy = y - spr_y;
        int tiles_per_row = w >> 3;

        for (int ix = 0; ix < box_w; ++ix) {
            int sx = spr_x + ix;
            if (sx < 0 || sx >= GBA_SCREEN_W) {
                continue;
            }

            int tx, ty;
            if (is_affine) {
                int cx = ix - (box_w >> 1);
                int cy = iy - (box_h >> 1);
                tx = ((pa * cx + pb * cy) >> 8) + (w >> 1);
                ty = ((pc * cx + pd * cy) >> 8) + (h >> 1);
                if (tx < 0 || tx >= w || ty < 0 || ty >= h) {
                    continue;
                }
            } else {
                tx = hflip ? (w - 1 - ix) : ix;
                ty = vflip ? (h - 1 - iy) : iy;
            }

            uint32_t tile_x = (uint32_t)tx >> 3;
            uint32_t tile_y = (uint32_t)ty >> 3;
            uint32_t tile_off;
            if (mapping_1d) {
                tile_off = tile_num + (tile_y * (uint32_t)tiles_per_row + tile_x) * (color_8bpp ? 2u : 1u);
            } else {
                uint32_t row_step = 32u;
                uint32_t col_step = color_8bpp ? 2u : 1u;
                tile_off = (tile_num & ~0u) + tile_y * row_step + tile_x * col_step;
            }

            uint32_t px = (uint32_t)tx & 7u;
            uint32_t py = (uint32_t)ty & 7u;
            uint8_t cidx = 0;
            if (color_8bpp) {
                uint32_t addr = 0x10000u + (tile_off & 0x3FEu) * 32u + py * 8u + px;
                if (addr < GBA_VRAM_SIZE) {
                    cidx = ppu->bus->vram[addr];
                }
            } else {
                uint32_t addr = 0x10000u + (tile_off & 0x3FFu) * 32u + py * 4u + (px >> 1);
                if (addr < GBA_VRAM_SIZE) {
                    uint8_t byte = ppu->bus->vram[addr];
                    cidx = (px & 1u) ? (byte >> 4) : (byte & 0xFu);
                }
            }

            if (cidx == 0u) {
                continue;
            }
            if (obj_mode == 2u) {
                obj_win_mask[sx] = true;
                continue;
            }

            uint16_t col = color_8bpp ? pal_read16(ppu->bus, 256u + cidx)
                                      : pal_read16(ppu->bus, 256u + pal_bank * 16u + cidx);
            if (prio <= obj_prio[sx] || obj_color[sx] == 0x8000u) {
                obj_color[sx] = col;
                obj_prio[sx] = prio;
                obj_semi[sx] = (obj_mode == 1u);
            }
        }
    }
}

static bool point_in_win(int x, int y, uint16_t win_h, uint16_t win_v) {
    int x1 = (win_h >> 8) & 0xFF;
    int x2 = win_h & 0xFF;
    int y1 = (win_v >> 8) & 0xFF;
    int y2 = win_v & 0xFF;
    bool in_x = (x1 <= x2) ? (x >= x1 && x < x2) : (x >= x1 || x < x2);
    bool in_y = (y1 <= y2) ? (y >= y1 && y < y2) : (y >= y1 || y < y2);
    return in_x && in_y;
}

static void render_scanline(GbaPpu *ppu, int y) {
    uint32_t *dst = &ppu->framebuffer[y * GBA_SCREEN_W];
    uint16_t dispcnt = gba_io_read16(ppu->bus, IO_DISPCNT);

    if (dispcnt & (1u << 7)) {
        /* Forced Blank: schermo bianco */
        for (int x = 0; x < GBA_SCREEN_W; ++x) {
            dst[x] = 0xFFFFFFFFu;
        }
        return;
    }

    uint16_t bg_lines[4][GBA_SCREEN_W];
    for (int b = 0; b < 4; ++b) {
        for (int x = 0; x < GBA_SCREEN_W; ++x) {
            bg_lines[b][x] = 0x8000u;
        }
    }

    uint32_t mode = dispcnt & 7u;
    if (mode == 0u) {
        for (int b = 0; b < 4; ++b) {
            if (dispcnt & (1u << (8 + b))) {
                render_bg_text(ppu, b, y, bg_lines[b]);
            }
        }
    } else if (mode == 1u) {
        if (dispcnt & (1u << 8)) render_bg_text(ppu, 0, y, bg_lines[0]);
        if (dispcnt & (1u << 9)) render_bg_text(ppu, 1, y, bg_lines[1]);
        if (dispcnt & (1u << 10)) render_bg_affine(ppu, 2, bg_lines[2]);
    } else if (mode == 2u) {
        if (dispcnt & (1u << 10)) render_bg_affine(ppu, 2, bg_lines[2]);
        if (dispcnt & (1u << 11)) render_bg_affine(ppu, 3, bg_lines[3]);
    } else if (mode == 3u && (dispcnt & (1u << 10))) {
        for (int x = 0; x < GBA_SCREEN_W; ++x) {
            uint32_t off = (uint32_t)(y * GBA_SCREEN_W + x) * 2u;
            bg_lines[2][x] = (uint16_t)(ppu->bus->vram[off] | ((uint16_t)ppu->bus->vram[off + 1u] << 8));
        }
    } else if (mode == 4u && (dispcnt & (1u << 10))) {
        uint32_t frame_off = (dispcnt & (1u << 4)) ? 0xA000u : 0u;
        for (int x = 0; x < GBA_SCREEN_W; ++x) {
            uint8_t cidx = ppu->bus->vram[frame_off + (uint32_t)(y * GBA_SCREEN_W + x)];
            if (cidx != 0u) {
                bg_lines[2][x] = pal_read16(ppu->bus, cidx);
            }
        }
    }

    uint16_t obj_color[GBA_SCREEN_W];
    uint8_t obj_prio[GBA_SCREEN_W];
    bool obj_semi[GBA_SCREEN_W];
    bool obj_win_mask[GBA_SCREEN_W];
    for (int x = 0; x < GBA_SCREEN_W; ++x) {
        obj_color[x] = 0x8000u;
        obj_prio[x] = 4u;
        obj_semi[x] = false;
        obj_win_mask[x] = false;
    }
    if (dispcnt & (1u << 12)) {
        render_sprites(ppu, y, dispcnt, obj_color, obj_prio, obj_semi, obj_win_mask);
    }

    uint16_t bd = pal_read16(ppu->bus, 0u);
    uint8_t bg_prio[4];
    for (int b = 0; b < 4; ++b) {
        bg_prio[b] = (uint8_t)(gba_io_read16(ppu->bus, (uint32_t)(IO_BG0CNT + b * 2)) & 3u);
    }

    bool any_win = (dispcnt & (0x7u << 13)) != 0u;
    uint16_t win0h = gba_io_read16(ppu->bus, 0x40u);
    uint16_t win1h = gba_io_read16(ppu->bus, 0x42u);
    uint16_t win0v = gba_io_read16(ppu->bus, 0x44u);
    uint16_t win1v = gba_io_read16(ppu->bus, 0x46u);
    uint16_t winin = gba_io_read16(ppu->bus, 0x48u);
    uint16_t winout = gba_io_read16(ppu->bus, 0x4Au);

    uint16_t bldcnt = gba_io_read16(ppu->bus, IO_BLDCNT);
    uint16_t bldalpha = gba_io_read16(ppu->bus, IO_BLDALPHA);
    int eva = bldalpha & 0x1F; if (eva > 16) eva = 16;
    int evb = (bldalpha >> 8) & 0x1F; if (evb > 16) evb = 16;
    int evy = gba_io_read16(ppu->bus, IO_BLDY) & 0x1F; if (evy > 16) evy = 16;
    uint32_t bld_mode = (bldcnt >> 6) & 3u;

    for (int x = 0; x < GBA_SCREEN_W; ++x) {
        uint8_t win_flags = 0x3Fu;
        if (any_win) {
            if ((dispcnt & (1u << 13)) && point_in_win(x, y, win0h, win0v)) {
                win_flags = (uint8_t)(winin & 0x3Fu);
            } else if ((dispcnt & (1u << 14)) && point_in_win(x, y, win1h, win1v)) {
                win_flags = (uint8_t)((winin >> 8) & 0x3Fu);
            } else if ((dispcnt & (1u << 15)) && obj_win_mask[x]) {
                win_flags = (uint8_t)((winout >> 8) & 0x3Fu);
            } else {
                win_flags = (uint8_t)(winout & 0x3Fu);
            }
        }

        PixelInfo top = {bd, LAYER_BD, 4u, false};
        PixelInfo bot = {bd, LAYER_BD, 4u, false};

        for (uint8_t p = 0; p < 4u; ++p) {
            if ((win_flags & (1u << 4)) && obj_color[x] != 0x8000u && obj_prio[x] == p) {
                PixelInfo cur = {obj_color[x], LAYER_OBJ, p, obj_semi[x]};
                if (top.layer == LAYER_BD) top = cur;
                else if (bot.layer == LAYER_BD) { bot = cur; break; }
            }
            for (int b = 0; b < 4; ++b) {
                if ((win_flags & (1u << b)) && bg_lines[b][x] != 0x8000u && bg_prio[b] == p) {
                    PixelInfo cur = {bg_lines[b][x], (uint8_t)b, p, false};
                    if (top.layer == LAYER_BD) top = cur;
                    else if (bot.layer == LAYER_BD) { bot = cur; goto got_pixels; }
                }
            }
        }
    got_pixels:;

        uint16_t final_col = top.color;
        bool allow_fx = (win_flags & (1u << 5)) != 0u;
        bool is_target1 = (bldcnt & (1u << top.layer)) != 0u;
        bool is_target2 = (bldcnt & (1u << (8u + bot.layer))) != 0u;

        if (top.obj_semi_trans && is_target2) {
            final_col = blend_colors(top.color, bot.color, eva, evb);
        } else if (allow_fx && is_target1) {
            if (bld_mode == 1u && is_target2) {
                final_col = blend_colors(top.color, bot.color, eva, evb);
            } else if (bld_mode == 2u) {
                final_col = brighten_color(top.color, evy, false);
            } else if (bld_mode == 3u) {
                final_col = brighten_color(top.color, evy, true);
            }
        }

        dst[x] = bgr555_to_argb8888(final_col);
    }
}

static void step_affine_refs(GbaPpu *ppu) {
    ppu->bg2_ref_x += (int16_t)gba_io_read16(ppu->bus, 0x22u);
    ppu->bg2_ref_y += (int16_t)gba_io_read16(ppu->bus, 0x26u);
    ppu->bg3_ref_x += (int16_t)gba_io_read16(ppu->bus, 0x32u);
    ppu->bg3_ref_y += (int16_t)gba_io_read16(ppu->bus, 0x36u);
}

static void update_vcount_and_stat(GbaPpu *ppu) {
    gba_io_write16_raw(ppu->bus, IO_VCOUNT, (uint16_t)ppu->scanline);
    uint16_t dispstat = gba_io_read16(ppu->bus, IO_DISPSTAT);
    uint16_t lyc = dispstat >> 8;

    dispstat &= ~0x0007u;
    if (ppu->scanline >= GBA_SCREEN_H && ppu->scanline < 227) {
        dispstat |= 0x0001u; /* VBlank flag */
    }
    if (ppu->in_hblank) {
        dispstat |= 0x0002u; /* HBlank flag */
    }
    if (ppu->scanline == (int)lyc) {
        dispstat |= 0x0004u; /* VCount match */
        if (!ppu->in_hblank && ppu->cycle_in_line == 0 && (dispstat & (1u << 5))) {
            gba_hw_raise_irq(ppu->bus, IRQ_VCOUNT);
        }
    }
    gba_io_write16_raw(ppu->bus, IO_DISPSTAT, dispstat);
}

bool gba_ppu_step(GbaPpu *ppu, int cycles) {
    bool frame_done = false;
    ppu->cycle_in_line += cycles;

    if (!ppu->in_hblank && ppu->cycle_in_line >= 960) {
        ppu->in_hblank = true;
        if (ppu->scanline < GBA_SCREEN_H) {
            render_scanline(ppu, ppu->scanline);
            step_affine_refs(ppu);
            gba_hw_dma_on_hblank(ppu->hw);
        }
        uint16_t dispstat = gba_io_read16(ppu->bus, IO_DISPSTAT);
        if (dispstat & (1u << 4)) {
            gba_hw_raise_irq(ppu->bus, IRQ_HBLANK);
        }
        update_vcount_and_stat(ppu);
    }

    while (ppu->cycle_in_line >= 1232) {
        ppu->cycle_in_line -= 1232;
        ppu->in_hblank = false;
        ppu->scanline++;

        if (ppu->scanline == GBA_SCREEN_H) {
            uint16_t dispstat = gba_io_read16(ppu->bus, IO_DISPSTAT);
            if (dispstat & (1u << 3)) {
                gba_hw_raise_irq(ppu->bus, IRQ_VBLANK);
            }
            gba_hw_dma_on_vblank(ppu->hw);
            latch_affine_refs(ppu);
            frame_done = true;
        } else if (ppu->scanline >= 228) {
            ppu->scanline = 0;
            latch_affine_refs(ppu);
        }

        update_vcount_and_stat(ppu);
    }

    return frame_done;
}
