// Tegra X1 texture layout: formats and block-linear (GOB) swizzling.
#pragma once
#include <stdbool.h>
#include <stdint.h>

typedef struct {
    uint8_t bpb;     // bytes per block (per texel for uncompressed)
    uint8_t bw, bh;  // block dimensions in texels
    uint8_t kind;    // FMT_COLOR, FMT_DEPTH, ...
    const char *name;
} FormatInfo;

enum { FMT_COLOR = 0, FMT_DEPTH = 1, FMT_STENCIL = 2, FMT_DEPTH_STENCIL = 3, FMT_COMPRESSED = 4 };

const FormatInfo *nvn_format_info(uint32_t nvn_format);

typedef struct {
    uint32_t width, height, depth, layers, levels;  // depth: 3D depth; layers: array layers / cube faces
    const FormatInfo *fmt;
    uint32_t block_height_log2;  // GOBs per block (log2) for level 0
    uint32_t block_depth_log2;
    // The driver's own layout (no packaged one): a level more than a block high and wider than a 64 KB tile
    // (512 bytes x 128 rows for 16-GOB blocks, ...; blocks of 8 or 16 GOBs) has its width padded to whole tiles (Yoshi's Crafted World:
    // Unreal's cooked mips are laid out so)
    bool tile64k;
} TexLayout;

typedef struct {
    uint64_t offset;              // from the start of the layer
    uint32_t w, h, d;             // texel dimensions
    uint32_t wb, hb;              // in blocks
    uint32_t block_height_log2, block_depth_log2;
    uint32_t width_gobs;          // the row pitch in GOBs (64 bytes): wb * bpb rounded up, and padded (tile64k)
} LevelLayout;

// Default block height for a texture (what the NVN driver picks), and the full storage layout.
uint32_t tegra_default_block_height_log2(uint32_t height_in_blocks);
void tegra_layout_init(TexLayout *t);
LevelLayout tegra_level(const TexLayout *t, uint32_t level);
uint64_t tegra_layer_size(const TexLayout *t);
uint64_t tegra_total_size(const TexLayout *t);

// Copy a block-linear level slice into a linear buffer (row pitch = wb * bpb).
void tegra_deswizzle(const uint8_t *src, uint8_t *dst, uint32_t wb, uint32_t hb, uint32_t d, uint32_t bpb,
                     uint32_t block_height_log2, uint32_t block_depth_log2);
void tegra_swizzle(const uint8_t *src, uint8_t *dst, uint32_t wb, uint32_t hb, uint32_t d, uint32_t bpb,
                   uint32_t block_height_log2, uint32_t block_depth_log2);
// The same, with the level's row pitch in GOBs (LevelLayout.width_gobs; 0: wb * bpb rounded up)
void tegra_deswizzle_w(const uint8_t *src, uint8_t *dst, uint32_t wb, uint32_t hb, uint32_t d, uint32_t bpb,
                       uint32_t block_height_log2, uint32_t block_depth_log2, uint32_t width_gobs);
void tegra_swizzle_w(const uint8_t *src, uint8_t *dst, uint32_t wb, uint32_t hb, uint32_t d, uint32_t bpb,
                     uint32_t block_height_log2, uint32_t block_depth_log2, uint32_t width_gobs);
