#pragma once

#include "infinite_rust.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ---- HTTP/1.1 URL, Redirect, Response Head & Chunked Framing ---- */

typedef struct IrHttpUrl {
    IrBytes scheme;
    IrBytes host;
    IrBytes port;
    IrBytes authority;
    IrBytes path;
} IrHttpUrl;

typedef struct IrHttpHeader {
    IrBytes name;
    IrBytes value;
} IrHttpHeader;

typedef enum IrHttpParseStatus {
    IR_HTTP_NEED_MORE = 0,
    IR_HTTP_READY = 1,
    IR_HTTP_ERROR = 2
} IrHttpParseStatus;

typedef struct IrHttpHead {
    int32_t status;
    size_t consumed;
    IrHttpHeader* headers_ptr;
    size_t headers_len;
    size_t headers_cap;
    IrBytes* cookies_ptr;
    size_t cookies_len;
    size_t cookies_cap;
} IrHttpHead;

bool ir_http_parse_url(const uint8_t* text, size_t len, IrHttpUrl* out, IrError* err);
void ir_http_url_free(IrHttpUrl* url);
bool ir_http_redirect(const uint8_t* scheme, size_t scheme_len,
                      const uint8_t* authority, size_t authority_len,
                      const uint8_t* path, size_t path_len,
                      const uint8_t* location, size_t location_len,
                      IrBytes* out, IrError* err);
IrHttpParseStatus ir_http_parse_head(const uint8_t* buf, size_t len, IrHttpHead* out, IrError* err);
void ir_http_head_free(IrHttpHead* head);
bool ir_http_parse_content_length(const uint8_t* text, size_t len, uint64_t* out, IrError* err);
IrHttpParseStatus ir_http_parse_chunk_size(const uint8_t* buf, size_t len,
                                           uint64_t* out_size, size_t* out_consumed, IrError* err);
IrHttpParseStatus ir_http_parse_chunk_trailers(const uint8_t* buf, size_t len,
                                               size_t* out_consumed, IrError* err);

/* ---- Bedrock Server Packets: ItemComponentPacket & ClientboundMapItemDataPacket ---- */

typedef struct IrItemRegistryEntry {
    int16_t numeric_id;
    IrBytes identifier;
} IrItemRegistryEntry;

typedef struct IrItemRegistry {
    IrItemRegistryEntry* entries_ptr;
    size_t entries_len;
    size_t entries_cap;
} IrItemRegistry;

bool ir_bedrock_parse_item_registry(const uint8_t* body, size_t body_len,
                                    IrItemRegistry* out, IrError* err);
void ir_bedrock_item_registry_free(IrItemRegistry* reg);

typedef struct IrMapObjective {
    int32_t x;
    int32_t z;
    int32_t dimension;
    int32_t radius;
    int32_t kind;
} IrMapObjective;

typedef struct IrMapUpdate {
    bool has_update;
    int64_t id;
    IrMapObjective* objectives_ptr;
    size_t objectives_len;
    size_t objectives_cap;
} IrMapUpdate;

bool ir_bedrock_parse_map_packet(const uint8_t* body, size_t body_len,
                                 IrMapUpdate* out, IrError* err);
void ir_bedrock_map_update_free(IrMapUpdate* update);

#ifdef __cplusplus
}
#endif
