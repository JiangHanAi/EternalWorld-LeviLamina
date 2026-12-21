#ifndef ETERNAL_CONTENT_ABI_H
#define ETERNAL_CONTENT_ABI_H
#include "../Module/module_abi.h"

#ifdef __cplusplus
extern "C" {
#endif

#define ETERNAL_CONTENT_SERVICE_ID "EternalContent.Published"
#define ETERNAL_CONTENT_API_MAJOR UINT32_C(1)
#define ETERNAL_CONTENT_API_MINOR UINT32_C(0)
#define ETERNAL_CONTENT_NOTICE UINT32_C(1)
#define ETERNAL_CONTENT_RULE UINT32_C(2)
#define ETERNAL_CONTENT_GUIDE UINT32_C(3)
#define ETERNAL_CONTENT_CHANGELOG UINT32_C(4)
#define ETERNAL_CONTENT_ACTIVITY UINT32_C(5)
#define ETERNAL_CONTENT_KEY_CAP 49
#define ETERNAL_CONTENT_TITLE_CAP 121
#define ETERNAL_CONTENT_BODY_CAP 1351
#define ETERNAL_CONTENT_MAX_PAGE UINT32_C(20)

/* Only published content. Caller owns outputs; strings are NUL-terminated UTF-8.
 * List by kind in key order with an exclusive cursor. 'notice' uses key 'current'.
 * No payload crosses a DLL boundary by pointer to provider-owned storage. */
#pragma pack(push, 8)
typedef struct EwContentSummary {
    uint64_t version;
    uint64_t published_at_unix_ms;
    char key[ETERNAL_CONTENT_KEY_CAP];
    char title[ETERNAL_CONTENT_TITLE_CAP];
    uint8_t reserved[6];
} EwContentSummary;
typedef EmStatus (EM_CALL *EwContentReadFn)(uint32_t kind, EmUtf8View key,
    EwContentSummary* out, char* body, uint32_t body_capacity, uint32_t* body_required) EM_NOEXCEPT;
typedef EmStatus (EM_CALL *EwContentListFn)(uint32_t kind, EmUtf8View after_key,
    EwContentSummary* rows, uint32_t capacity, uint32_t* count) EM_NOEXCEPT;
typedef struct EternalContentApi {
    uint32_t struct_size, struct_version, api_major, api_minor;
    EwContentReadFn read_published;
    EwContentListFn list_published;
} EternalContentApi;
#pragma pack(pop)

#ifdef __cplusplus
}
static_assert(sizeof(EwContentSummary)==192 && sizeof(EternalContentApi)==32);
#else
_Static_assert(sizeof(EwContentSummary)==192 && sizeof(EternalContentApi)==32,"Content x64 ABI");
#endif
#endif
