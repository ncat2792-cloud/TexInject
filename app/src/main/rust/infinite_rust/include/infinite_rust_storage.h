#pragma once

#include "infinite_rust_formats.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ---- Infinity Envelope Headers (INFCRYPT / INFCOMP) ---- */

bool ir_infinity_parse_crypto_header(const uint8_t* data, size_t len, uint64_t* out_payload_len,
                                     uint8_t out_nonce[12], IrError* err);
bool ir_infinity_parse_comp_header(const uint8_t* data, size_t len, uint64_t* out_decoded_len,
                                   IrError* err);
bool ir_infinity_build_crypto_header(uint64_t payload_len, const uint8_t nonce[12],
                                     uint8_t out_header[64], IrError* err);
bool ir_infinity_build_comp_header(uint64_t plain_len, uint8_t out_header[32], IrError* err);

/* ---- PixelArt Floyd-Steinberg Quantizer & IBuild Export ---- */

typedef struct IrPixelArtMaterial {
    uint8_t index;
    uint32_t argb;
    const uint8_t* name_ptr;
    size_t name_len;
    uint8_t data;
    uint32_t count;
} IrPixelArtMaterial;

typedef struct IrPixelArtPreview {
    IrBytes indices;
    IrPixelArtMaterial* materials_ptr;
    size_t materials_len;
    size_t materials_cap;
} IrPixelArtPreview;

bool ir_pixel_art_preview(const uint8_t* argb, size_t argb_len, size_t width,
                          IrPixelArtPreview* out, IrError* err);
void ir_pixel_art_preview_free(IrPixelArtPreview* preview);
bool ir_pixel_art_encode_ibuild(const uint8_t* indices, size_t indices_len,
                                size_t width, size_t height, int32_t rotate_x, int32_t rotate_y,
                                IrBytes* out, IrError* err);

/* ---- Atlas Terrain History (MAT1 v1/v2) ---- */

typedef struct IrAtlasTile {
    int32_t x;
    int32_t z;
    int32_t y;
    int32_t object;
    uint32_t flags;
    uint8_t material;
    uint64_t seen;
} IrAtlasTile;

typedef struct IrAtlasStep {
    int32_t x;
    int32_t z;
    int32_t y;
} IrAtlasStep;

typedef struct IrAtlasDetail {
    int32_t x;
    int32_t z;
    int32_t ys[4];
    uint8_t materials[4];
} IrAtlasDetail;

typedef struct IrAtlasLayer {
    int32_t id;
    uint64_t ticks;
    IrAtlasTile* tiles_ptr;
    size_t tiles_len;
    size_t tiles_cap;
    IrAtlasStep* steps_ptr;
    size_t steps_len;
    size_t steps_cap;
    IrAtlasDetail* details_ptr;
    size_t details_len;
    size_t details_cap;
} IrAtlasLayer;

typedef struct IrAtlasHistory {
    IrAtlasLayer* layers_ptr;
    size_t layers_len;
    size_t layers_cap;
} IrAtlasHistory;

typedef struct IrAtlasLayerView {
    int32_t id;
    uint64_t ticks;
    const IrAtlasTile* tiles_ptr;
    size_t tiles_len;
    const IrAtlasStep* steps_ptr;
    size_t steps_len;
    const IrAtlasDetail* details_ptr;
    size_t details_len;
} IrAtlasLayerView;

typedef struct IrAtlasHistoryView {
    const IrAtlasLayerView* layers_ptr;
    size_t layers_len;
} IrAtlasHistoryView;

bool ir_atlas_parse_history(const uint8_t* data, size_t len, IrAtlasHistory* out, IrError* err);
void ir_atlas_history_free(IrAtlasHistory* history);
bool ir_atlas_write_history(const IrAtlasHistoryView* view, IrBytes* out, IrError* err);

/* ---- Atlas Notes / Icons / Clues (MATM / MATI / MACL + CRC32) ---- */

typedef struct IrAtlasMarker {
    IrBytes id;
    IrBytes name;
    IrBytes icon;
    uint64_t version;
    int32_t x;
    int32_t y;
    int32_t z;
    int32_t layer;
} IrAtlasMarker;

typedef struct IrAtlasNotes {
    uint64_t revision;
    IrAtlasMarker* markers_ptr;
    size_t markers_len;
    size_t markers_cap;
} IrAtlasNotes;

typedef struct IrAtlasMarkerView {
    IrSlice id;
    IrSlice name;
    IrSlice icon;
    uint64_t version;
    int32_t x;
    int32_t y;
    int32_t z;
    int32_t layer;
} IrAtlasMarkerView;

typedef struct IrAtlasNotesView {
    uint64_t revision;
    const IrAtlasMarkerView* markers_ptr;
    size_t markers_len;
} IrAtlasNotesView;

typedef struct IrAtlasIcons {
    uint64_t revision;
    uint32_t* pixels_ptr;
    size_t image_count;
    size_t pixels_cap;
} IrAtlasIcons;

typedef struct IrAtlasClue {
    int32_t x;
    int32_t z;
    int32_t dimension;
    int32_t radius;
    int32_t kind;
} IrAtlasClue;

typedef struct IrAtlasClues {
    IrAtlasClue* clues_ptr;
    size_t clues_len;
    size_t clues_cap;
} IrAtlasClues;

bool ir_atlas_parse_notes(const uint8_t* data, size_t len, int32_t dimension,
                          IrAtlasNotes* out, IrError* err);
void ir_atlas_notes_free(IrAtlasNotes* notes);
bool ir_atlas_write_notes(const IrAtlasNotesView* view, IrBytes* out, IrError* err);

bool ir_atlas_parse_icons(const uint8_t* data, size_t len, IrAtlasIcons* out, IrError* err);
void ir_atlas_icons_free(IrAtlasIcons* icons);
bool ir_atlas_write_icons(uint64_t revision, const uint32_t* pixels_ptr, size_t image_count,
                          IrBytes* out, IrError* err);

bool ir_atlas_parse_clues(const uint8_t* data, size_t len, IrAtlasClues* out, IrError* err);
void ir_atlas_clues_free(IrAtlasClues* clues);
bool ir_atlas_write_clues(const IrAtlasClue* clues_ptr, size_t clues_len, IrBytes* out, IrError* err);

/* ---- Building Execution Checkpoint & Undo Binary Formats (ITBLDCP1 / ITBUNDO1) ---- */

typedef struct IrExecCheckpoint {
    uint32_t blocks_per_second;
    uint64_t confirmed;
    IrBytes* commands_ptr;
    size_t commands_len;
    size_t commands_cap;
} IrExecCheckpoint;

typedef struct IrExecUndo {
    IrBytes world_id;
    IrBytes* commands_ptr;
    size_t commands_len;
    size_t commands_cap;
} IrExecUndo;

bool ir_exec_parse_checkpoint(const uint8_t* payload, size_t payload_len,
                              IrExecCheckpoint* out, IrError* err);
void ir_exec_checkpoint_free(IrExecCheckpoint* checkpoint);
bool ir_exec_write_checkpoint(uint32_t blocks_per_second, uint64_t confirmed,
                              const IrSlice* commands_ptr, size_t commands_len,
                              IrBytes* out, IrError* err);

bool ir_exec_parse_undo(const uint8_t* payload, size_t payload_len,
                        IrExecUndo* out, IrError* err);
void ir_exec_undo_free(IrExecUndo* undo);
bool ir_exec_write_undo(IrSlice world_id, const IrSlice* commands_ptr, size_t commands_len,
                        IrBytes* out, IrError* err);

#ifdef __cplusplus
}
#endif
