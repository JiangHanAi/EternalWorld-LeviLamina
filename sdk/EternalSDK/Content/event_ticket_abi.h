#ifndef ETERNAL_EVENT_TICKET_ABI_H
#define ETERNAL_EVENT_TICKET_ABI_H
#include "content_abi.h"
#include "../Core/core_abi.h"
#ifdef __cplusplus
extern "C" {
#endif
#define EW_EVENT_TICKET_SERVICE "content.native.event-ticket.v1"
#define EW_EVENT_TICKET_ROWS 8
enum EwTicketState { EW_TICKET_INVALID=0, EW_TICKET_REGISTERED=1, EW_TICKET_ALREADY=2,
    EW_TICKET_PERSON_LIMIT=3, EW_TICKET_FULL=4, EW_TICKET_BUSY=5, EW_TICKET_ERROR=6 };
#pragma pack(push,8)
typedef struct EwTicketRow { uint64_t version, seats; char key[49]; char reserved[7]; } EwTicketRow;
typedef struct EwEventTicketApi {
    uint32_t struct_size,struct_version,api_major,api_minor;
    EmStatus (EM_CALL *use)(EcPlayerId actor,EmUtf8View digest,uint32_t* state,EwTicketRow* out) EM_NOEXCEPT;
    EmStatus (EM_CALL *mine)(EcPlayerId actor,EwTicketRow* rows,uint32_t capacity,uint32_t* count) EM_NOEXCEPT;
} EwEventTicketApi;
#pragma pack(pop)
#ifdef __cplusplus
}
static_assert(sizeof(EwTicketRow)==72 && sizeof(EwEventTicketApi)==32);
#endif
#endif
