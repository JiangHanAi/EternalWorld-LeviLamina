#pragma once
#include "EternalSDK/Commerce/native_acquisition_payout_abi.h"
#include "EternalSDK/Commerce/acquisition_rules.hpp"
#include <algorithm>
#include <string_view>

namespace eternal::sdk {
template<std::size_t N> std::string_view acquisitionText(const char (&in)[N]) noexcept {
    const auto* end=std::find(in,in+N,'\0');
    if(end==in||end==in+N||!std::all_of(end,in+N,[](char c){return c=='\0';}))return {};
    return {in,static_cast<std::size_t>(end-in)};
}
inline bool acquisitionId(EcId128 id) noexcept {return id.low||id.high;}
inline bool acquisitionIdEqual(EcId128 a,EcId128 b) noexcept{return a.low==b.low&&a.high==b.high;}
inline bool acquisitionHex(std::string_view id,std::size_t n) noexcept {
    return id.size()==n&&id.find_first_not_of('0')!=id.npos&&
        id.find_first_not_of("0123456789abcdef")==id.npos;
}
inline bool acquisitionOriginValid(const EcAcquisitionOrigin& o) noexcept {
    return acquisitionId(o.world)&&acquisitionId(o.seller)&&acquisitionId(o.quote)&&
        acquisitionId(o.custody)&&acquisitionId(o.approval)&&acquisitionHex(acquisitionText(o.seal),64)&&
        o.order_id>0&&validSingleStackAcquisition(acquisitionText(o.item),o.quantity,o.amount_minor)&&
        o.approved_at_ms>=o.quoted_at_ms&&acquisitionQuoteDay(o.quoted_at_ms)>=0&&
        acquisitionQuoteDay(o.quoted_at_ms)==acquisitionQuoteDay(o.approved_at_ms);
}
inline bool sameAcquisitionOrigin(const EcAcquisitionOrigin& a,const EcAcquisitionOrigin& b) noexcept {
    return acquisitionIdEqual(a.world,b.world)&&acquisitionIdEqual(a.seller,b.seller)&&
        acquisitionIdEqual(a.quote,b.quote)&&acquisitionIdEqual(a.custody,b.custody)&&
        acquisitionIdEqual(a.approval,b.approval)&&a.order_id==b.order_id&&a.quantity==b.quantity&&
        a.amount_minor==b.amount_minor&&a.quoted_at_ms==b.quoted_at_ms&&a.approved_at_ms==b.approved_at_ms&&
        acquisitionText(a.item)==acquisitionText(b.item)&&acquisitionText(a.seal)==acquisitionText(b.seal);
}
}
