#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct IrError {
    char code[64];
    char message[256];
} IrError;

typedef struct IrBytes {
    uint8_t* ptr;
    size_t len;
    size_t cap;
} IrBytes;

void ir_bytes_free(IrBytes bytes);

/* ---- MIDI (SMF v0/v1) ---- */

typedef struct IrMidiLimits {
    size_t bytes;
    uint32_t tracks;
    uint64_t events;
} IrMidiLimits;

typedef struct IrMidiTempo {
    uint64_t tick;
    uint32_t microseconds_per_quarter;
} IrMidiTempo;

typedef struct IrMidiProgramChange {
    uint64_t tick;
    uint8_t channel;
    uint8_t program;
} IrMidiProgramChange;

typedef struct IrMidiControlChange {
    uint64_t tick;
    uint8_t channel;
    uint8_t controller;
    uint8_t value;
} IrMidiControlChange;

typedef struct IrMidiPitchBend {
    uint64_t tick;
    uint8_t channel;
    int16_t value;
} IrMidiPitchBend;

typedef struct IrMidiNote {
    uint64_t start_tick;
    uint64_t key_release_tick;
    uint64_t end_tick;
    uint64_t start_microseconds;
    uint64_t end_microseconds;
    uint8_t channel;
    uint8_t note;
    uint8_t velocity;
    uint8_t release_velocity;
    uint8_t program;
    int16_t pitch_bend;
    uint16_t pitch_bend_range_cents;
    bool percussion;
    bool has_key_release;
    bool sustain_extended;
    bool ended_by_sustain_release;
    bool ended_by_end_of_file;
} IrMidiNote;

typedef struct IrMidiResult {
    uint16_t format;
    uint16_t track_count;
    uint16_t division;
    bool uses_smpte;
    uint16_t ticks_per_quarter;
    int8_t frames_per_second_code;
    uint8_t ticks_per_frame;
    uint64_t end_tick;
    uint64_t duration_microseconds;
    IrMidiTempo* tempos_ptr;
    size_t tempos_len;
    size_t tempos_cap;
    IrMidiProgramChange* programs_ptr;
    size_t programs_len;
    size_t programs_cap;
    IrMidiControlChange* controls_ptr;
    size_t controls_len;
    size_t controls_cap;
    IrMidiPitchBend* pitch_bends_ptr;
    size_t pitch_bends_len;
    size_t pitch_bends_cap;
    IrMidiNote* notes_ptr;
    size_t notes_len;
    size_t notes_cap;
} IrMidiResult;

bool ir_midi_parse(const uint8_t* data, size_t len, IrMidiLimits limits, IrMidiResult* out, IrError* err);
void ir_midi_free(IrMidiResult* result);

/* ---- Building PyRpc (MessagePack) ---- */

typedef enum IrBuildingReplyKind {
    IR_BUILDING_REPLY_NONE = 0,
    IR_BUILDING_REPLY_EXECUTED = 1,
    IR_BUILDING_REPLY_OUTPUT = 2,
    IR_BUILDING_REPLY_UNAVAILABLE = 3
} IrBuildingReplyKind;

typedef struct IrBuildingReply {
    IrBuildingReplyKind kind;
    bool success;
    IrBytes uuid;
    IrBytes reason;
} IrBuildingReply;

bool ir_building_rpc_encode(int64_t player, const uint8_t* command, size_t command_len,
                            const uint8_t* uuid, size_t uuid_len, IrBytes* out, IrError* err);
bool ir_building_rpc_parse_reply(const uint8_t* body, size_t body_len, IrBuildingReply* out, IrError* err);
void ir_building_reply_free(IrBuildingReply* reply);

/* ---- Inventory Wire (0x94 ItemStackResponse & ItemExtra NBT restrictions) ---- */

typedef struct IrStackAddress {
    uint8_t container;
    uint8_t slot;
} IrStackAddress;

typedef struct IrStackValue {
    int32_t id;
    uint8_t count;
} IrStackValue;

typedef enum IrItemStackStatus {
    IR_STACK_NONE = 0,
    IR_STACK_ACCEPTED = 1,
    IR_STACK_REJECTED = 2,
    IR_STACK_UNCERTAIN = 3
} IrItemStackStatus;

typedef struct IrItemStackResponse {
    IrItemStackStatus status;
    IrStackValue stacks[2];
} IrItemStackResponse;

bool ir_item_stack_response_parse(const uint8_t* body, size_t body_len, int32_t request_id,
                                  IrStackAddress addr0, IrStackAddress addr1,
                                  IrItemStackResponse* out, IrError* err);

typedef struct IrRestrictionList {
    IrBytes* items_ptr;
    size_t items_len;
    size_t items_cap;
} IrRestrictionList;

typedef struct IrItemRestrictions {
    IrRestrictionList can_place_on;
    IrRestrictionList can_destroy;
} IrItemRestrictions;

bool ir_item_restrictions_parse(const uint8_t* extra, size_t extra_len, IrItemRestrictions* out, IrError* err);
void ir_item_restrictions_free(IrItemRestrictions* value);

/* ---- WebSocket RFC 6455 Frame & Handshake ---- */

typedef enum IrWsDecodeStatus {
    IR_WS_NEED_MORE = 0,
    IR_WS_FRAME_READY = 1,
    IR_WS_ERROR = 2
} IrWsDecodeStatus;

typedef struct IrWsFrameView {
    uint8_t opcode;
    bool fin;
    size_t payload_offset;
    size_t payload_len;
    size_t frame_len;
} IrWsFrameView;

bool ir_ws_validate_handshake(const uint8_t* headers, size_t headers_len,
                              const uint8_t* expected_accept, size_t expected_accept_len,
                              IrError* err);
bool ir_ws_encode_frame(uint8_t opcode, const uint8_t* payload, size_t payload_len,
                        const uint8_t mask[4], IrBytes* out, IrError* err);
IrWsDecodeStatus ir_ws_decode_frame(const uint8_t* buf, size_t buf_len, size_t max_payload,
                                    IrWsFrameView* out, IrError* err);

/* ---- ZIP / ZIP64 Archive Parser & Path Security ---- */

typedef bool (*IrZipReadCallback)(void* ctx, uint64_t offset, uint8_t* dst, size_t len);

typedef struct IrZipEntry {
    IrBytes name;
    uint64_t offset;
    uint64_t compressed;
    uint64_t size;
    uint32_t crc;
    uint16_t method;
    bool is_directory;
} IrZipEntry;

typedef struct IrZipDirectory {
    IrZipEntry* entries_ptr;
    size_t entries_len;
    size_t entries_cap;
} IrZipDirectory;

bool ir_zip_find_eocd(uint64_t file_size, IrZipReadCallback read_cb, void* ctx,
                      uint64_t* out_offset, IrError* err);
bool ir_zip_parse_directory(uint64_t file_size, IrZipReadCallback read_cb, void* ctx,
                            IrZipDirectory* out, IrError* err);
void ir_zip_directory_free(IrZipDirectory* dir);
bool ir_zip_validate_local_header(const uint8_t* header30, const uint8_t* name, size_t name_len,
                                  const uint8_t* expected_name, size_t expected_name_len,
                                  uint16_t expected_method, uint64_t entry_offset,
                                  uint64_t compressed_size, uint64_t file_size,
                                  uint64_t* out_data_offset, IrError* err);

/* ---- Inventory Window Wire Messages ---- */

typedef struct IrSpan {
    size_t offset;
    size_t len;
} IrSpan;

typedef struct IrWindowOpen {
    uint8_t id;
    bool player_inventory;
    uint8_t window_type;
    int32_t x;
    int32_t y;
    int32_t z;
} IrWindowOpen;

typedef struct IrPlayerContentSpans {
    IrSpan items[36];
    IrSpan slot_context;
} IrPlayerContentSpans;

typedef struct IrPlayerSlotSpans {
    uint16_t slot;
    bool has_context;
    IrSpan slot_context;
    IrSpan item;
} IrPlayerSlotSpans;

bool ir_inventory_window_open_parse(const uint8_t* body, size_t body_len, IrWindowOpen* out, IrError* err);
bool ir_inventory_window_close_parse(const uint8_t* body, size_t body_len, uint8_t* out_id, IrError* err);
bool ir_inventory_is_player_content(const uint8_t* body, size_t body_len, bool* out_matched, IrError* err);
bool ir_inventory_read_container_content(const uint8_t* body, size_t body_len, uint8_t window,
                                         bool* out_found, uint16_t* out_slots, IrError* err);
bool ir_inventory_capture_player_content(const uint8_t* body, size_t body_len, bool* out_matched,
                                         IrPlayerContentSpans* out, IrError* err);
bool ir_inventory_capture_player_slot(const uint8_t* body, size_t body_len, bool* out_matched,
                                      IrPlayerSlotSpans* out, IrError* err);
bool ir_inventory_extract_player_slot(const uint8_t* body, size_t body_len, uint16_t expected_slot,
                                      bool* out_matched, IrPlayerSlotSpans* out, IrError* err);
bool ir_inventory_build_patched_slot(uint32_t container_id, uint16_t target_slot,
                                     const uint8_t* slot_context, size_t slot_context_len,
                                     const uint8_t* template_item, size_t template_item_len,
                                     uint16_t count, int32_t network_id, bool* out_ok, IrBytes* out_bytes);

#ifdef __cplusplus
}
#endif
