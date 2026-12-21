#pragma once
#include "phase2_abi.h"
#include "../Types/Types.hpp"
#include "../Version/Version.hpp"

namespace eternal::sdk {
class Phase2Client final {
    const EternalCorePhase2Api* api_{};
    bool developmentValidation_{};
    static bool nonzero(EcId128 id)noexcept{return id.low||id.high;}
    static bool equal(EcId128 a,EcId128 b)noexcept{return a.low==b.low&&a.high==b.high;}
    template<class Request> EcStatus prepare(Request& request,uint64_t feature)const noexcept {
        if(!api_)return EC_NOT_READY;
        auto info=output<EcPhase2FeatureInfo>();
        auto status=api_->get_phase2_features(&info);if(status!=EC_OK)return status;
        if(info.struct_size!=sizeof(info)||info.struct_version!=EC_PHASE2_STRUCT_VERSION||info.instance_epoch!=api_->instance_epoch||info.reserved[0]||info.reserved[1])return EC_ABI_MISMATCH;
        if(info.lifecycle!=EC_LIFECYCLE_READY)return EC_NOT_READY;
        // Opt-in only sends a request; Core still verifies its own scoped grant.
        if((info.enabled&feature)!=feature&&(!developmentValidation_||(info.development_only&feature)!=feature))return EC_UNSUPPORTED;
        if(!nonzero(api_->caller_context)||!api_->caller_generation||!api_->instance_epoch)return EC_NOT_READY;
        if(!nonzero(request.meta.capability))return EC_DENIED;
        if(nonzero(request.meta.caller_context)&&!equal(request.meta.caller_context,api_->caller_context))return EC_DENIED;
        request.meta.struct_size=sizeof(Request);request.meta.struct_version=EC_PHASE2_STRUCT_VERSION;
        request.meta.caller_context=api_->caller_context;return EC_OK;
    }
    template<class Request> EcStatus prepareConsumer(Request& request)const noexcept {
        if(!api_)return EC_NOT_READY;
        auto info=output<EcPhase2FeatureInfo>();auto status=api_->get_phase2_features(&info);if(status!=EC_OK)return status;
        if(info.struct_size!=sizeof(info)||info.struct_version!=EC_PHASE2_STRUCT_VERSION||info.instance_epoch!=api_->instance_epoch||info.reserved[0]||info.reserved[1])return EC_ABI_MISMATCH;
        if(info.lifecycle!=EC_LIFECYCLE_READY)return EC_NOT_READY;
        auto feature=EC_P2_FEATURE_OUTBOX_CONSUMERS;
        if((info.enabled&feature)!=feature&&(!developmentValidation_||(info.development_only&feature)!=feature))return EC_UNSUPPORTED;
        if(!nonzero(api_->caller_context)||!api_->caller_generation||!api_->instance_epoch)return EC_NOT_READY;
        if(nonzero(request.caller_context)&&!equal(request.caller_context,api_->caller_context))return EC_DENIED;
        request.struct_size=sizeof(request);request.struct_version=EC_PHASE2_STRUCT_VERSION;request.caller_context=api_->caller_context;return EC_OK;
    }
public:
    Phase2Client()=default;
    static EmStatus discover(const EmHostContext& host,uint64_t requestedCaps,Phase2Client& out)noexcept {
        out.reset();if(!requestedCaps||(requestedCaps&~EC_MODULE_CAP_ALL))return EM_INVALID_ARGUMENT;
        if(!accepts(host)||!host.instance||!host.query_service)return EM_ABI_MISMATCH;
        const EmServiceRequest request{sizeof(request),EM_STRUCT_VERSION,view(EC_PHASE2_SERVICE_ID),EC_PHASE2_API_MAJOR,EC_PHASE2_CLIENT_MIN_MINOR,requestedCaps,0};
        auto reference=output<EmServiceReference>();auto status=host.query_service(host.instance,&request,&reference);if(status!=EM_OK)return status;
        if(reference.struct_size!=sizeof(reference)||reference.struct_version!=EM_STRUCT_VERSION||reference.reserved||!reference.table||reference.table_size<EC_PHASE2_API_V1_3_SIZE||reference.api_major!=EC_PHASE2_API_MAJOR||reference.api_minor<EC_PHASE2_CLIENT_MIN_MINOR)return EM_ABI_MISMATCH;
        const auto* api=static_cast<const EternalCorePhase2Api*>(reference.table);
        if(api->struct_size<EC_PHASE2_API_V1_3_SIZE||api->struct_size>reference.table_size||api->struct_version!=EC_PHASE2_STRUCT_VERSION||api->api_major!=EC_PHASE2_API_MAJOR||api->api_minor<EC_PHASE2_CLIENT_MIN_MINOR||
           api->v1_0.struct_size!=sizeof(EternalCoreApi)||api->v1_0.api_major!=EC_API_MAJOR||api->v1_0.api_minor!=EC_API_MINOR||api->v1_0.reserved0||
           !api->v1_0.get_version||!api->v1_0.get_features||!api->v1_0.read_identity||!api->v1_0.read_coin||!api->v1_0.submit_transfer||!api->v1_0.poll_receipt||
           !api->get_phase2_features||!api->read_identity_v2||!api->read_roles||!api->check_permission||!api->read_asset||!api->submit_mutation||!api->poll_receipt_v2||!api->read_outbox||!api->register_command_route||!api->unregister_command_route||!api->authorize_invocation||!api->register_consumer||!api->query_consumer||!api->ack_consumer_event||!api->retry_consumer_event)return EM_ABI_MISMATCH;
        // 1.3 remains the discovery floor. Never inspect the 1.4 tail of a 1.3 binding.
        if(api->api_minor>=4&&(reference.api_minor<4||api->struct_size<EC_PHASE2_API_V1_4_SIZE||
           !api->read_coin_leaders||!api->read_coin_ledger))return EM_ABI_MISMATCH;
        if(api->api_minor>=5&&(reference.api_minor<5||api->struct_size<EC_PHASE2_API_V1_5_SIZE||
           !api->submit_coin_gift))return EM_ABI_MISMATCH;
        if(api->api_minor>=6&&(reference.api_minor<6||api->struct_size<EC_PHASE2_API_V1_6_SIZE||
           !api->submit_market_debit))return EM_ABI_MISMATCH;
        if(api->api_minor>=7&&(reference.api_minor<7||api->struct_size<EC_PHASE2_API_V1_7_SIZE||
           !api->read_market_debit_receipt))return EM_ABI_MISMATCH;
        if(api->api_minor>=8&&(reference.api_minor<8||api->struct_size<EC_PHASE2_API_V1_8_SIZE||
           !api->read_acquisition_credit))return EM_ABI_MISMATCH;
        for(auto reserved:api->reserved)if(reserved)return EM_ABI_MISMATCH;
        for(auto reserved:api->v1_0.reserved)if(reserved)return EM_ABI_MISMATCH;
        out.api_=api;return EM_OK;
    }
    EcStatus features(EcPhase2FeatureInfo& out)const noexcept {
        if(!api_)return EC_NOT_READY;out=output<EcPhase2FeatureInfo>();return api_->get_phase2_features(&out);
    }
    void setDevelopmentValidation(bool enabled)noexcept{developmentValidation_=enabled;}
    EcStatus registerRoute(EcPhase2CommandRouteRequest request)const noexcept {
        if(!api_)return EC_NOT_READY;
        if(!nonzero(api_->caller_context))return EC_NOT_READY;
        if(nonzero(request.caller_context)&&!equal(request.caller_context,api_->caller_context))return EC_DENIED;
        request.struct_size=sizeof(request);request.struct_version=EC_PHASE2_STRUCT_VERSION;request.caller_context=api_->caller_context;
        return api_->register_command_route(&request);
    }
    EcStatus unregisterRoute(EcPhase2RouteRemovalRequest request)const noexcept {
        if(!api_)return EC_NOT_READY;
        if(nonzero(request.caller_context)&&!equal(request.caller_context,api_->caller_context))return EC_DENIED;
        request.struct_size=sizeof(request);request.struct_version=EC_PHASE2_STRUCT_VERSION;request.caller_context=api_->caller_context;
        return api_->unregister_command_route(&request);
    }
    EcStatus authorize(EcPhase2InvocationAuthorization request,EcPhase2InvocationGrant& out)const noexcept {
        if(!api_)return EC_NOT_READY;
        if(nonzero(request.caller_context)&&!equal(request.caller_context,api_->caller_context))return EC_DENIED;
        request.struct_size=sizeof(request);request.struct_version=EC_PHASE2_STRUCT_VERSION;request.caller_context=api_->caller_context;
        out=output<EcPhase2InvocationGrant>();return api_->authorize_invocation(&request,&out);
    }
    EcStatus registerConsumer(EcPhase2ConsumerRegistrationRequest request,EcPhase2ConsumerRegistration& out)const noexcept {
        auto status=prepareConsumer(request);if(status!=EC_OK)return status;
        out=output<EcPhase2ConsumerRegistration>();return api_->register_consumer(&request,&out);
    }
    EcStatus queryConsumer(EcPhase2ConsumerQueryRequest request,EcPhase2ConsumerBuffer& out)const noexcept {
        auto status=prepareConsumer(request);if(status!=EC_OK)return status;
        out.struct_size=sizeof(out);out.struct_version=EC_PHASE2_STRUCT_VERSION;out.count=out.required=out.reserved0=0;out.last_event_id=out.reserved1=0;
        return api_->query_consumer(&request,&out);
    }
    EcStatus acknowledgeConsumer(EcPhase2ConsumerEventRequest request)const noexcept {
        auto status=prepareConsumer(request);if(status!=EC_OK)return status;return api_->ack_consumer_event(&request);
    }
    EcStatus retryConsumer(EcPhase2ConsumerRetryRequest request)const noexcept {
        auto status=prepareConsumer(request);if(status!=EC_OK)return status;return api_->retry_consumer_event(&request);
    }
    EcStatus identity(EcPhase2QueryRequest request,EcPhase2IdentitySnapshot& out,EcUtf8Buffer& name)const noexcept {
        auto status=prepare(request,EC_P2_FEATURE_IDENTITY);if(status!=EC_OK)return status;
        out=output<EcPhase2IdentitySnapshot>();return api_->read_identity_v2(&request,&out,&name);
    }
    EcStatus roles(EcPhase2QueryRequest request,EcPhase2RoleSnapshot& out)const noexcept {
        auto status=prepare(request,EC_P2_FEATURE_ROLES);if(status!=EC_OK)return status;
        out=output<EcPhase2RoleSnapshot>();return api_->read_roles(&request,&out);
    }
    EcStatus permission(EcPhase2PermissionRequest request,EcPhase2PermissionDecision& out)const noexcept {
        auto status=prepare(request,EC_P2_FEATURE_PERMISSIONS);if(status!=EC_OK)return status;
        out=output<EcPhase2PermissionDecision>();return api_->check_permission(&request,&out);
    }
    EcStatus asset(EcPhase2AssetRequest request,EcPhase2AssetSnapshot& out)const noexcept {
        auto status=prepare(request,EC_P2_FEATURE_ASSET_READ);if(status!=EC_OK)return status;
        out=output<EcPhase2AssetSnapshot>();return api_->read_asset(&request,&out);
    }
    EcStatus coinLeaders(EcPhase2AssetRequest request,EcPhase2CoinLeaders& out)const noexcept {
        out=output<EcPhase2CoinLeaders>();
        auto status=prepare(request,EC_P2_FEATURE_ASSET_READ|EC_P2_FEATURE_IDENTITY);
        if(status!=EC_OK)return status;
        if(api_->api_minor<4)return EC_UNSUPPORTED;
        status=api_->read_coin_leaders(&request,&out);
        if(status!=EC_OK)return status;
        if(out.struct_size!=sizeof(out)||out.struct_version!=EC_PHASE2_STRUCT_VERSION||
           out.reserved||out.count>EC_PHASE2_BANK_PAGE_SIZE)return EC_ABI_MISMATCH;
        for(uint32_t i=0;i<out.count;++i)
            if(!out.rows[i].name_length||out.rows[i].name_length>EC_PHASE2_MAX_NAME_UTF8_BYTES)return EC_ABI_MISMATCH;
        return EC_OK;
    }
    EcStatus coinLedger(EcPhase2AssetRequest request,EcPhase2CoinLedger& out)const noexcept {
        out=output<EcPhase2CoinLedger>();
        auto status=prepare(request,EC_P2_FEATURE_ASSET_READ);
        if(status!=EC_OK)return status;
        if(api_->api_minor<4)return EC_UNSUPPORTED;
        status=api_->read_coin_ledger(&request,&out);
        if(status!=EC_OK)return status;
        if(out.struct_size!=sizeof(out)||out.struct_version!=EC_PHASE2_STRUCT_VERSION||
           out.reserved||out.count>EC_PHASE2_BANK_PAGE_SIZE)return EC_ABI_MISMATCH;
        return EC_OK;
    }
    EcStatus coinGift(EcInvocationToken invocation,EcPhase2CoinGiftResult& out)const noexcept {
        if(!api_||!nonzero(api_->caller_context))return EC_NOT_READY;
        if(api_->api_minor<5)return EC_UNSUPPORTED;
        if(!nonzero(invocation))return EC_INVALID_ARGUMENT;
        EcPhase2FeatureInfo info{};
        auto status=features(info);
        if(status!=EC_OK)return status;
        if(info.struct_size!=sizeof(info)||info.struct_version!=EC_PHASE2_STRUCT_VERSION||
           info.instance_epoch!=api_->instance_epoch||info.reserved[0]||info.reserved[1])
            return EC_ABI_MISMATCH;
        if(info.lifecycle!=EC_LIFECYCLE_READY)return EC_NOT_READY;
        constexpr auto feature=EC_P2_FEATURE_COIN_GIFT_ESCROW;
        if(!(info.enabled&feature)&&(!developmentValidation_||!(info.development_only&feature)))
            return EC_UNSUPPORTED;
        const EcPhase2CoinGiftRequest request{sizeof(request),EC_PHASE2_STRUCT_VERSION,
                                              api_->caller_context,invocation,0};
        out=output<EcPhase2CoinGiftResult>();
        status=api_->submit_coin_gift(&request,&out);
        if(status!=EC_OK)return status;
        if(out.struct_size!=sizeof(out)||out.struct_version!=EC_PHASE2_STRUCT_VERSION||out.reserved||
           (out.flags&~EC_P2_SUBMISSION_REPLAYED)||!nonzero(out.gift_id)||!nonzero(out.receipt_id)||
           out.principal_minor<=0||out.fee_minor<0||!out.expires_at_unix_ms)
            return EC_ABI_MISMATCH;
        return EC_OK;
    }
    EcStatus marketDebit(EcInvocationToken invocation,EcPhase2MarketDebitResult& out)const noexcept {
        if(!api_||!nonzero(api_->caller_context))return EC_NOT_READY;
        if(api_->api_minor<6)return EC_UNSUPPORTED;
        if(!nonzero(invocation))return EC_INVALID_ARGUMENT;
        EcPhase2FeatureInfo info{};
        auto status=features(info);
        if(status!=EC_OK)return status;
        if(info.struct_size!=sizeof(info)||info.struct_version!=EC_PHASE2_STRUCT_VERSION||
           info.instance_epoch!=api_->instance_epoch||info.reserved[0]||info.reserved[1])
            return EC_ABI_MISMATCH;
        if(info.lifecycle!=EC_LIFECYCLE_READY)return EC_NOT_READY;
        constexpr auto feature=EC_P2_FEATURE_SYSTEM_MARKET_DEBIT;
        if(!(info.enabled&feature)&&(!developmentValidation_||!(info.development_only&feature)))
            return EC_UNSUPPORTED;
        const EcPhase2MarketDebitRequest request{sizeof(request),EC_PHASE2_STRUCT_VERSION,
                                                 api_->caller_context,invocation,0};
        out=output<EcPhase2MarketDebitResult>();
        status=api_->submit_market_debit(&request,&out);
        if(status!=EC_OK)return status;
        if(out.struct_size!=sizeof(out)||out.struct_version!=EC_PHASE2_STRUCT_VERSION||out.reserved||
           (out.flags&~EC_P2_SUBMISSION_REPLAYED)||!nonzero(out.receipt_id)||out.minor_units<=0)
            return EC_ABI_MISMATCH;
        return EC_OK;
    }
    EcStatus marketDebitReceipt(EcInvocationToken invocation,EcUtf8View item,int64_t quantity,
                                int64_t total,EcPhase2MarketReceiptResult& out)const noexcept {
        if(!api_||!nonzero(api_->caller_context))return EC_NOT_READY;
        if(api_->api_minor<7)return EC_UNSUPPORTED;
        if(!nonzero(invocation)||!item.data||!item.length||item.length>74||item.reserved||
           quantity<1||quantity>64||total<1||total>1000000||total%quantity)return EC_INVALID_ARGUMENT;
        EcPhase2FeatureInfo info{};
        auto status=features(info);
        if(status!=EC_OK)return status;
        if(info.struct_size!=sizeof(info)||info.struct_version!=EC_PHASE2_STRUCT_VERSION||
           info.instance_epoch!=api_->instance_epoch||info.reserved[0]||info.reserved[1])
            return EC_ABI_MISMATCH;
        if(info.lifecycle!=EC_LIFECYCLE_READY)return EC_NOT_READY;
        constexpr auto feature=EC_P2_FEATURE_SYSTEM_MARKET_DEBIT;
        if(!(info.enabled&feature)&&(!developmentValidation_||!(info.development_only&feature)))
            return EC_UNSUPPORTED;
        const EcPhase2MarketReceiptRequest request{sizeof(request),EC_PHASE2_STRUCT_VERSION,
            api_->caller_context,invocation,item,quantity,total,0};
        out=output<EcPhase2MarketReceiptResult>();
        status=api_->read_market_debit_receipt(&request,&out);
        if(status!=EC_OK)return status;
        if(out.struct_size!=sizeof(out)||out.struct_version!=EC_PHASE2_STRUCT_VERSION||
           !nonzero(out.receipt_id))return EC_ABI_MISMATCH;
        if(out.state==EC_RECEIPT_COMMITTED)
            return out.result==EC_OK&&out.minor_units==total?EC_OK:EC_ABI_MISMATCH;
        if(out.state==EC_RECEIPT_REJECTED)
            return out.result!=EC_OK&&out.minor_units==0?EC_OK:EC_ABI_MISMATCH;
        return EC_ABI_MISMATCH;
    }
    EcStatus acquisitionCredit(EcInvocationToken invocation,EcPlayerId seller,int64_t amount,
                                EcPhase2AcquisitionReceiptResult& out,bool rejected=false)const noexcept {
        if(!api_||!nonzero(api_->caller_context))return EC_NOT_READY;
        if(api_->api_minor<8)return EC_UNSUPPORTED;
        if(!nonzero(invocation)||!nonzero(seller)||amount<=0)return EC_INVALID_ARGUMENT;
        EcPhase2FeatureInfo info{};
        auto status=features(info);
        if(status!=EC_OK)return status;
        if(info.struct_size!=sizeof(info)||info.struct_version!=EC_PHASE2_STRUCT_VERSION||
           info.instance_epoch!=api_->instance_epoch||info.reserved[0]||info.reserved[1])
            return EC_ABI_MISMATCH;
        if(info.lifecycle!=EC_LIFECYCLE_READY)return EC_NOT_READY;
        constexpr auto feature=EC_P2_FEATURE_RECEIPTS;
        if(!(info.enabled&feature)&&(!developmentValidation_||!(info.development_only&feature)))
            return EC_UNSUPPORTED;
        const EcPhase2AcquisitionReceiptRequest request{sizeof(request),EC_PHASE2_STRUCT_VERSION,
            api_->caller_context,invocation,seller,amount,0};
        out=output<EcPhase2AcquisitionReceiptResult>();
        status=api_->read_acquisition_credit(&request,&out);
        if(status!=EC_OK)return status;
        return out.struct_size==sizeof(out)&&out.struct_version==EC_PHASE2_STRUCT_VERSION&&
               nonzero(out.receipt_id)&&nonzero(out.original_request_id)&&out.completed_at_unix_ms>0&&
               out.completed_at_unix_ms<=static_cast<uint64_t>(INT64_MAX)&&out.minor_units==(rejected?0:amount)
               ?EC_OK:EC_ABI_MISMATCH;
    }
    EcStatus submit(EcPhase2MutationRequest request,EcPhase2Submission& out)const noexcept {
        const auto feature=(request.operation==EC_P2_OP_ROLE_GRANT||request.operation==EC_P2_OP_ROLE_REVOKE)?EC_P2_FEATURE_ROLES:EC_P2_FEATURE_ASSET_MUTATION;
        auto status=prepare(request,feature);if(status!=EC_OK)return status;
        out=output<EcPhase2Submission>();return api_->submit_mutation(&request,&out);
    }
    EcStatus receipt(EcPhase2ReceiptRequest request,EcPhase2Receipt& out)const noexcept {
        auto status=prepare(request,EC_P2_FEATURE_RECEIPTS);if(status!=EC_OK)return status;
        out=output<EcPhase2Receipt>();return api_->poll_receipt_v2(&request,&out);
    }
    EcStatus outbox(EcPhase2OutboxRequest request,EcPhase2OutboxBuffer& out)const noexcept {
        auto status=prepare(request,EC_P2_FEATURE_OUTBOX);if(status!=EC_OK)return status;
        // Keep the caller's allocated pointer/capacity, initialize metadata only.
        out.struct_size=sizeof(out);out.struct_version=EC_PHASE2_STRUCT_VERSION;out.count=out.required=0;
        out.next_event_id=out.reserved0=out.reserved1=0;return api_->read_outbox(&request,&out);
    }
    void reset()noexcept{api_=nullptr;developmentValidation_=false;}
};
} // namespace eternal::sdk
