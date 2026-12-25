#pragma once

#include "infinite_rust.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct IrSlice {
    const uint8_t* ptr;
    size_t len;
} IrSlice;

/* ---- ICBUILD v1 ---- */

typedef struct IrIBuildRawBlock {
    int32_t position[3];
    uint16_t aux;
    int32_t legacy_id;
    IrBytes identifier;
    IrBytes state_json;
    IrBytes entity_json;
} IrIBuildRawBlock;

typedef struct IrIBuildCommandBlock {
    int32_t position[3];
    uint16_t mode;
    uint8_t flags;
    int32_t tick_delay;
    IrBytes command;
    IrBytes last_output;
    IrBytes name;
    IrBytes filtered_name;
} IrIBuildCommandBlock;

typedef struct IrIBuild {
    int32_t dimensions[3];
    int32_t source_origin[3];
    IrBytes name;
    IrBytes* palette_ptr;
    size_t palette_len;
    size_t palette_cap;
    IrIBuildRawBlock* raw_ptr;
    size_t raw_len;
    size_t raw_cap;
    IrIBuildCommandBlock* commands_ptr;
    size_t commands_len;
    size_t commands_cap;
    uint16_t* indices_ptr;
    size_t indices_len;
    size_t indices_cap;
} IrIBuild;

typedef struct IrIBuildRawBlockView {
    int32_t position[3];
    uint16_t aux;
    int32_t legacy_id;
    IrSlice identifier;
    IrSlice state_json;
    IrSlice entity_json;
} IrIBuildRawBlockView;

typedef struct IrIBuildCommandBlockView {
    int32_t position[3];
    uint16_t mode;
    uint8_t flags;
    int32_t tick_delay;
    IrSlice command;
    IrSlice last_output;
    IrSlice name;
    IrSlice filtered_name;
} IrIBuildCommandBlockView;

typedef struct IrIBuildView {
    int32_t dimensions[3];
    int32_t source_origin[3];
    IrSlice name;
    const IrSlice* palette_ptr;
    size_t palette_len;
    const IrIBuildRawBlockView* raw_ptr;
    size_t raw_len;
    const IrIBuildCommandBlockView* commands_ptr;
    size_t commands_len;
    const uint16_t* indices_ptr;
    size_t indices_len;
} IrIBuildView;

bool ir_ibuild_parse(const uint8_t* data, size_t len, IrIBuild* out, IrError* err);
void ir_ibuild_free(IrIBuild* doc);
bool ir_ibuild_write(const IrIBuildView* view, IrBytes* out, IrError* err);

/* ---- BDX ---- */

typedef struct IrBdxCommand {
    uint16_t mode;
    int32_t tick_delay;
    IrBytes text;
    IrBytes name;
    IrBytes last_output;
    bool execute_first;
    bool track_output;
    bool conditional;
    bool need_redstone;
} IrBdxCommand;

typedef struct IrBdxItem {
    IrBytes identifier;
    uint8_t count;
    uint8_t slot;
    uint16_t aux;
} IrBdxItem;

typedef struct IrBdxBlock {
    int32_t position[3];
    IrBytes identifier;
    IrBytes states;
    uint16_t aux;
    bool has_command;
    IrBdxCommand command;
    IrBdxItem* items_ptr;
    size_t items_len;
    size_t items_cap;
    IrBytes entity_nbt;
} IrBdxBlock;

typedef struct IrBdxDoc {
    IrBytes author;
    IrBdxBlock* blocks_ptr;
    size_t blocks_len;
    size_t blocks_cap;
} IrBdxDoc;

typedef struct IrBdxCommandView {
    uint16_t mode;
    int32_t tick_delay;
    IrSlice text;
    IrSlice name;
    IrSlice last_output;
    bool execute_first;
    bool track_output;
    bool conditional;
    bool need_redstone;
} IrBdxCommandView;

typedef struct IrBdxItemView {
    IrSlice identifier;
    uint8_t count;
    uint8_t slot;
    uint16_t aux;
} IrBdxItemView;

typedef struct IrBdxBlockView {
    int32_t position[3];
    IrSlice identifier;
    IrSlice states;
    uint16_t aux;
    bool has_command;
    IrBdxCommandView command;
    const IrBdxItemView* items_ptr;
    size_t items_len;
    IrSlice entity_nbt;
} IrBdxBlockView;

typedef struct IrBdxDocView {
    IrSlice author;
    const IrBdxBlockView* blocks_ptr;
    size_t blocks_len;
} IrBdxDocView;

typedef bool (*IrBdxRuntimeCallback)(void* ctx, uint8_t pool, uint32_t runtime_id,
                                     uint8_t* name_buf, size_t name_cap, size_t* name_len, uint16_t* out_aux);

bool ir_bdx_parse(const uint8_t* stream, size_t len, IrBdxRuntimeCallback runtime_cb, void* runtime_ctx,
                  IrBdxDoc* out, IrError* err);
void ir_bdx_free(IrBdxDoc* doc);
bool ir_bdx_write(const IrBdxDocView* view, IrBytes* out, IrError* err);

/* ---- Litematic ---- */

typedef struct IrLitematicProp {
    IrBytes key;
    IrBytes value;
} IrLitematicProp;

typedef struct IrLitematicState {
    IrBytes name;
    IrLitematicProp* props_ptr;
    size_t props_len;
    size_t props_cap;
} IrLitematicState;

typedef struct IrLitematicRegion {
    IrBytes name;
    int32_t position[3];
    int32_t signed_size[3];
    IrLitematicState* palette_ptr;
    size_t palette_len;
    size_t palette_cap;
    uint16_t* voxels_ptr;
    size_t voxels_len;
    size_t voxels_cap;
    IrBytes* tags_ptr;
    size_t tags_len;
    size_t tags_cap;
} IrLitematicRegion;

typedef struct IrLitematicDoc {
    IrBytes root_name;
    IrBytes* tags_ptr;
    size_t tags_len;
    size_t tags_cap;
    IrLitematicRegion* regions_ptr;
    size_t regions_len;
    size_t regions_cap;
} IrLitematicDoc;

typedef struct IrLitematicPropView {
    IrSlice key;
    IrSlice value;
} IrLitematicPropView;

typedef struct IrLitematicStateView {
    IrSlice name;
    const IrLitematicPropView* props_ptr;
    size_t props_len;
} IrLitematicStateView;

typedef struct IrLitematicRegionView {
    IrSlice name;
    int32_t position[3];
    int32_t signed_size[3];
    const IrLitematicStateView* palette_ptr;
    size_t palette_len;
    const uint16_t* voxels_ptr;
    size_t voxels_len;
    const IrSlice* tags_ptr;
    size_t tags_len;
} IrLitematicRegionView;

typedef struct IrLitematicDocView {
    IrSlice root_name;
    const IrSlice* tags_ptr;
    size_t tags_len;
    const IrLitematicRegionView* regions_ptr;
    size_t regions_len;
} IrLitematicDocView;

bool ir_litematic_parse(const uint8_t* nbt, size_t len, size_t max_voxels, size_t max_nbt_bytes,
                        IrLitematicDoc* out, IrError* err);
void ir_litematic_free(IrLitematicDoc* doc);
bool ir_litematic_write(const IrLitematicDocView* view, size_t max_voxels, size_t max_nbt_bytes,
                        IrBytes* out, IrError* err);

/* ---- Schematic (MCEdit / Sponge v2 / v3 / V3Envelope / IndexedBlocks) ---- */

typedef struct IrLegacyVoxel {
    uint16_t id;
    uint8_t data;
} IrLegacyVoxel;

typedef enum IrSchematicLayout {
    IR_SCHEM_MCEDIT = 0,
    IR_SCHEM_SPONGE_V2 = 1,
    IR_SCHEM_SPONGE_V3 = 2,
    IR_SCHEM_SPONGE_V3_ENVELOPE = 3,
    IR_SCHEM_SPONGE_INDEXED = 4
} IrSchematicLayout;

typedef struct IrSchematicDoc {
    int32_t dimensions[3];
    int32_t offset[3];
    IrSchematicLayout layout;
    IrBytes materials;
    IrLegacyVoxel* legacy_ptr;
    size_t legacy_len;
    size_t legacy_cap;
    bool has_data_version;
    int32_t data_version;
    bool has_layout_version;
    int32_t layout_version;
    IrBytes* palette_ptr;
    size_t palette_len;
    size_t palette_cap;
    uint16_t* voxels_ptr;
    size_t voxels_len;
    size_t voxels_cap;
    IrBytes* block_tags_ptr;
    size_t block_tags_len;
    size_t block_tags_cap;
    IrBytes indexed_block_data;
    bool has_indexed_sponge_offset;
    int32_t indexed_sponge_offset[3];
    bool has_indexed_materials;
    IrBytes indexed_materials;
    bool has_we_offset[3];
    int32_t we_offset[3];
    IrBytes* extra_tags_ptr;
    size_t extra_tags_len;
    size_t extra_tags_cap;
    IrBytes* envelope_tags_ptr;
    size_t envelope_tags_len;
    size_t envelope_tags_cap;
} IrSchematicDoc;

typedef struct IrSchematicDocView {
    int32_t dimensions[3];
    int32_t offset[3];
    IrSchematicLayout layout;
    IrSlice materials;
    const IrLegacyVoxel* legacy_ptr;
    size_t legacy_len;
    bool has_data_version;
    int32_t data_version;
    bool has_layout_version;
    int32_t layout_version;
    const IrSlice* palette_ptr;
    size_t palette_len;
    const uint16_t* voxels_ptr;
    size_t voxels_len;
    const IrSlice* block_tags_ptr;
    size_t block_tags_len;
    IrSlice indexed_block_data;
    bool has_indexed_sponge_offset;
    int32_t indexed_sponge_offset[3];
    bool has_indexed_materials;
    IrSlice indexed_materials;
    bool has_we_offset[3];
    int32_t we_offset[3];
    const IrSlice* extra_tags_ptr;
    size_t extra_tags_len;
    const IrSlice* envelope_tags_ptr;
    size_t envelope_tags_len;
} IrSchematicDocView;

bool ir_schematic_parse(const uint8_t* nbt, size_t len, size_t max_voxels, size_t max_nbt_bytes,
                        IrSchematicDoc* out, IrError* err);
void ir_schematic_free(IrSchematicDoc* doc);
bool ir_schematic_write(const IrSchematicDocView* view, size_t max_voxels, size_t max_nbt_bytes,
                        IrBytes* out, IrError* err);

/* ---- Chunked Blueprint (.cbs) Subchunk Codec ---- */

bool ir_cbs_encode_subchunk(const uint32_t* grid, uint16_t non_air_count, bool narrow,
                            IrBytes* out, IrError* err);
bool ir_cbs_decode_subchunk_dense(const uint8_t* data, size_t len, uint32_t* out_grid, IrError* err);
bool ir_cbs_decode_subchunk_sparse(const uint8_t* data, size_t len, uint16_t* out_indices,
                                   uint32_t* out_palette, size_t* out_len, IrError* err);

/* ---- Raw NBT Block Entity Encoder ---- */

typedef struct IrCommandBlockNbtView {
    uint16_t mode;
    uint8_t flags;
    int32_t tick_delay;
    IrSlice command;
    IrSlice last_output;
    IrSlice name;
    IrSlice filtered_name;
} IrCommandBlockNbtView;

typedef struct IrBlockEntityNbtView {
    int32_t position[3];
    IrSlice identifier;
    IrSlice entity_json;
    bool has_command;
    IrCommandBlockNbtView command;
} IrBlockEntityNbtView;

bool ir_raw_nbt_encode_bedrock(const uint8_t* entity_json_ptr, size_t entity_json_len,
                               IrBytes* out, IrError* err);
bool ir_raw_nbt_encode_sponge(const IrBlockEntityNbtView* entities_ptr, size_t entities_len,
                              IrBytes* out, IrError* err);
bool ir_raw_nbt_encode_litematic(const IrBlockEntityNbtView* entities_ptr, size_t entities_len,
                                 IrBytes* out, IrError* err);

#ifdef __cplusplus
}
#endif
