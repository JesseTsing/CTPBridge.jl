#include "ctp_bridge.h"
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <exception>
#include <map>
#include <limits>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <vector>

#ifdef CTP_VENDOR_ADAPTER
#define NOMINMAX
#include <windows.h>
#include "ctp_vendor.h"
#endif
#if defined(CTP_VENDOR_ADAPTER) && defined(CTP_WITH_VENDOR)
#error Select either the C vendor adapter or direct C++ SDK linking
#endif

#ifdef CTP_WITH_VENDOR
#include "ThostFtdcMdApi.h"
#include "ThostFtdcTraderApi.h"
#endif

namespace {
thread_local std::string last_error;
int fail(int code, const char *message) noexcept {
    try { last_error = message ? message : "CTP bridge error"; } catch (...) {}
    return code;
}
template<size_t N> void copy_text(char (&dst)[N], const char *src) {
    if (!src) { dst[0] = '\0'; return; }
    size_t n = 0;
    while (n + 1 < N && src[n]) { dst[n] = src[n]; ++n; }
    dst[n] = '\0';
}
template<size_t N, size_t M> void copy_field(char (&dst)[N], const char (&src)[M]) {
    size_t n = 0;
    while (n + 1 < N && n < M && src[n]) { dst[n] = src[n]; ++n; }
    dst[n] = '\0';
}
template<size_t N> bool terminated(const char (&s)[N]) {
    return std::memchr(s, '\0', N) != nullptr;
}
template<size_t N> void request_text(char (&dst)[N], const char *src) {
    if (!src || std::strlen(src) >= N)
        throw std::invalid_argument("request field is null or exceeds SDK field capacity");
    copy_text(dst, src);
}
bool source_valid(int source) { return source == CTP_MD || source == CTP_TRADER; }
template<class T> auto request_exchange(T &f,const char *exchange,int) -> decltype((void)f.ExchangeID) {
    request_text(f.ExchangeID,exchange);
}
template<class T> void request_exchange(T &,const char *,long) {}
ctp_event event_for(int type, int source, int request = 0, bool last = true) {
    ctp_event e{}; e.type = type; e.source = source; e.request_id = request; e.is_last = last;
    return e;
}
struct Context;
#ifdef CTP_WITH_VENDOR
struct MdSpi;
struct TraderSpi;
#endif
struct Context {
    explicit Context(bool mock_, const char *flow) : mock(mock_), flow_path(flow ? flow : "") {}
    ~Context();
    bool mock;
    std::string flow_path, fronts[3], brokers[3], users[3];
    std::atomic<bool> connected[3]{}, logged[3]{};
    std::atomic<bool> settlement{false}, queue_failed{false}, full_depth_mode{false};
    std::mutex queue_mutex;
    std::condition_variable queue_ready;
    std::deque<ctp_event> events;
    std::deque<ctp_depth_event> depth_events;
    std::map<std::string, ctp_event> mock_orders;
#ifdef CTP_VENDOR_ADAPTER
    void *vendor = nullptr;
#endif
#ifdef CTP_WITH_VENDOR
    CThostFtdcMdApi *md = nullptr;
    CThostFtdcTraderApi *trader = nullptr;
    std::unique_ptr<MdSpi> md_spi;
    std::unique_ptr<TraderSpi> trader_spi;
#endif
    void push(const ctp_event &event) noexcept {
        try {
            { std::lock_guard<std::mutex> lock(queue_mutex); events.push_back(event); }
            queue_ready.notify_one();
        } catch (...) {
            queue_failed.store(true);
            queue_ready.notify_all();
        }
    }
    void push_depth(const ctp_depth_event &event) noexcept {
        try {
            { std::lock_guard<std::mutex> lock(queue_mutex); depth_events.push_back(event); }
            queue_ready.notify_one();
        } catch (...) {
            queue_failed.store(true);
            queue_ready.notify_all();
        }
    }
};
Context &context(void *handle) {
    if (!handle) throw std::invalid_argument("null CTP handle");
    return *static_cast<Context *>(handle);
}
int sdk_result(int result) {
    if (result != 0) return fail(result, "CTP rejected request synchronously (check return code / flow control)");
    return 0;
}
#ifdef CTP_VENDOR_ADAPTER
std::string vendor_environment(const wchar_t *name) {
    DWORD size=GetEnvironmentVariableW(name,nullptr,0);
    if (!size) return {};
    std::vector<wchar_t> value(size);
    DWORD written=GetEnvironmentVariableW(name,value.data(),size);
    if (!written || written>=size) throw std::invalid_argument("vendor environment changed while reading");
    int bytes=WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,value.data(),written,nullptr,0,nullptr,nullptr);
    if (!bytes) throw std::invalid_argument("vendor environment is not valid Unicode");
    std::string result(bytes,'\0');
    WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,value.data(),written,&result[0],bytes,nullptr,nullptr);
    return result;
}
void vendor_event(void *opaque, const ctp_event *event) {
    if (!event) return;
    auto &c = *static_cast<Context *>(opaque);
    if (source_valid(event->source)) {
        if (event->type == CTP_CONNECTED) c.connected[event->source] = true;
        if (event->type == CTP_DISCONNECTED) {
            c.connected[event->source] = c.logged[event->source] = false;
            if (event->source == CTP_TRADER) c.settlement = false;
        }
        if (event->type == CTP_LOGIN && event->is_last)
            c.logged[event->source] = event->error_id == 0;
        if (event->type == CTP_SETTLEMENT && event->is_last)
            c.settlement = event->error_id == 0;
    }
    c.push(*event);
}
void vendor_depth(void *opaque, const ctp_depth_event *event) {
    if (!event) return;
    static_cast<Context *>(opaque)->push_depth(*event);
}
int adapter_result(Context &c, int result) {
    if (result == 0) return 0;
    char error[1024]{};
    ctp_vendor_last_error(c.vendor, error, sizeof(error));
    return fail(result, *error ? error : "CTP vendor adapter request failed");
}
#endif
template<class F> int guarded(F &&f) noexcept {
    try { return f(); }
    catch (const std::invalid_argument &e) { return fail(CTP_INVALID, e.what()); }
    catch (const std::exception &e) { return fail(CTP_EXCEPTION, e.what()); }
    catch (...) { return fail(CTP_EXCEPTION, "unknown exception in CTP bridge"); }
}
#ifdef CTP_WITH_VENDOR
void response_info(ctp_event &e, const CThostFtdcRspInfoField *info) noexcept {
    if (info) { e.error_id = info->ErrorID; copy_field(e.message, info->ErrorMsg); }
}
struct SpiBase {
    Context &ctx;
    int source;
    SpiBase(Context &ctx_, int source_) : ctx(ctx_), source(source_) {}
    void connection(bool connected, int reason = 0) noexcept {
        ctx.connected[source].store(connected);
        if (!connected) { ctx.logged[source].store(false); if (source == CTP_TRADER) ctx.settlement.store(false); }
        auto e = event_for(connected ? CTP_CONNECTED : CTP_DISCONNECTED, source);
        e.error_id = reason; ctx.push(e);
    }
    void login(CThostFtdcRspUserLoginField *login, CThostFtdcRspInfoField *info,
               int request, bool last) noexcept {
        auto e = event_for(CTP_LOGIN, source, request, last);
        response_info(e, info);
        if (last && !login && !e.error_id) {
            e.error_id=CTP_INVALID;
            copy_text(e.message,"CTP login response has no login payload");
        }
        if (login) {
            copy_field(e.trading_day, login->TradingDay); copy_field(e.update_time, login->LoginTime);
            copy_field(e.order_ref, login->MaxOrderRef);
            e.front_id = login->FrontID; e.session_id = login->SessionID;
        }
        if (last) ctx.logged[source].store(login && !e.error_id);
        ctx.push(e);
    }
    void error(CThostFtdcRspInfoField *info, int request, bool last) noexcept {
        auto e = event_for(CTP_ERROR, source, request, last); response_info(e, info); ctx.push(e);
    }
    void heartbeat(int elapsed) noexcept {
        auto e = event_for(CTP_HEARTBEAT, source); e.volume = elapsed; ctx.push(e);
    }
};
struct MdSpi final : CThostFtdcMdSpi, SpiBase {
    explicit MdSpi(Context &c) : SpiBase(c, CTP_MD) {}
    void OnFrontConnected() override { connection(true); }
    void OnFrontDisconnected(int reason) override { connection(false, reason); }
    void OnHeartBeatWarning(int elapsed) override { heartbeat(elapsed); }
    void OnRspUserLogin(CThostFtdcRspUserLoginField *p, CThostFtdcRspInfoField *i, int r, bool l) override { login(p,i,r,l); }
    void OnRspError(CThostFtdcRspInfoField *i, int r, bool l) override { error(i,r,l); }
    void subscription(CThostFtdcSpecificInstrumentField *p, CThostFtdcRspInfoField *i, int r, bool l, bool unsub) noexcept {
        auto e = event_for(CTP_SUBSCRIPTION, CTP_MD, r, l); e.reserved0 = unsub;
        response_info(e,i); if (p) copy_field(e.instrument,p->InstrumentID); ctx.push(e);
    }
    void OnRspSubMarketData(CThostFtdcSpecificInstrumentField *p, CThostFtdcRspInfoField *i, int r, bool l) override { subscription(p,i,r,l,false); }
    void OnRspUnSubMarketData(CThostFtdcSpecificInstrumentField *p, CThostFtdcRspInfoField *i, int r, bool l) override { subscription(p,i,r,l,true); }
    template<class T> static auto get_banding_upper(const T *p, int) -> decltype(p->BandingUpperPrice, double()) {
        return p->BandingUpperPrice;
    }
    template<class T> static double get_banding_upper(const T *, long) {
        return std::numeric_limits<double>::quiet_NaN();
    }
    template<class T> static auto get_banding_lower(const T *p, int) -> decltype(p->BandingLowerPrice, double()) {
        return p->BandingLowerPrice;
    }
    template<class T> static double get_banding_lower(const T *, long) {
        return std::numeric_limits<double>::quiet_NaN();
    }
    void OnRtnDepthMarketData(CThostFtdcDepthMarketDataField *p) override {
        if (!p) return;
        if (ctx.full_depth_mode.load(std::memory_order_relaxed)) {
            ctp_depth_event d{};
            copy_field(d.instrument, p->InstrumentID);
            copy_field(d.exchange_id, p->ExchangeID);
            copy_field(d.exchange_inst_id, p->ExchangeInstID);
            copy_field(d.trading_day, p->TradingDay);
            copy_field(d.action_day, p->ActionDay);
            copy_field(d.update_time, p->UpdateTime);
            d.update_millisec = p->UpdateMillisec;
            d.volume = p->Volume;
            d.bid_volume1 = p->BidVolume1; d.ask_volume1 = p->AskVolume1;
            d.bid_volume2 = p->BidVolume2; d.ask_volume2 = p->AskVolume2;
            d.bid_volume3 = p->BidVolume3; d.ask_volume3 = p->AskVolume3;
            d.bid_volume4 = p->BidVolume4; d.ask_volume4 = p->AskVolume4;
            d.bid_volume5 = p->BidVolume5; d.ask_volume5 = p->AskVolume5;
            d.last_price = p->LastPrice;
            d.pre_settlement_price = p->PreSettlementPrice;
            d.pre_close_price = p->PreClosePrice;
            d.pre_open_interest = p->PreOpenInterest;
            d.open_price = p->OpenPrice;
            d.highest_price = p->HighestPrice;
            d.lowest_price = p->LowestPrice;
            d.turnover = p->Turnover;
            d.open_interest = p->OpenInterest;
            d.close_price = p->ClosePrice;
            d.settlement_price = p->SettlementPrice;
            d.upper_limit_price = p->UpperLimitPrice;
            d.lower_limit_price = p->LowerLimitPrice;
            d.pre_delta = p->PreDelta;
            d.curr_delta = p->CurrDelta;
            d.average_price = p->AveragePrice;
            d.banding_upper_price = get_banding_upper(p, 0);
            d.banding_lower_price = get_banding_lower(p, 0);
            d.bid_price1 = p->BidPrice1; d.ask_price1 = p->AskPrice1;
            d.bid_price2 = p->BidPrice2; d.ask_price2 = p->AskPrice2;
            d.bid_price3 = p->BidPrice3; d.ask_price3 = p->AskPrice3;
            d.bid_price4 = p->BidPrice4; d.ask_price4 = p->AskPrice4;
            d.bid_price5 = p->BidPrice5; d.ask_price5 = p->AskPrice5;
            ctx.push_depth(d);
            return;
        }
        auto e = event_for(CTP_DEPTH, CTP_MD);
        copy_field(e.instrument,p->InstrumentID); copy_field(e.exchange,p->ExchangeID);
        copy_field(e.trading_day,p->TradingDay); copy_field(e.update_time,p->UpdateTime);
        e.millisec=p->UpdateMillisec; e.last_price=p->LastPrice;
        e.bid_price=p->BidPrice1; e.ask_price=p->AskPrice1;
        e.volume=p->Volume; e.bid_volume=p->BidVolume1; e.ask_volume=p->AskVolume1;
        e.turnover=p->Turnover; e.open_interest=p->OpenInterest;
        e.upper_limit=p->UpperLimitPrice; e.lower_limit=p->LowerLimitPrice;
        e.pre_close=p->PreClosePrice; ctx.push(e);
    }
};
ctp_event order_event(CThostFtdcOrderField *p, int request = 0, bool last = true) noexcept {
    auto e=event_for(CTP_ORDER,CTP_TRADER,request,last);
    if (p) {
        copy_field(e.instrument,p->InstrumentID); copy_field(e.exchange,p->ExchangeID);
        copy_field(e.trading_day,p->TradingDay); copy_field(e.update_time,p->InsertTime);
        copy_field(e.order_ref,p->OrderRef); copy_field(e.order_sys_id,p->OrderSysID);
        copy_field(e.message,p->StatusMsg); e.front_id=p->FrontID; e.session_id=p->SessionID;
        e.direction=p->Direction; e.offset=p->CombOffsetFlag[0]; e.hedge_flag=p->CombHedgeFlag[0];
        e.order_status=p->OrderStatus; e.limit_price=p->LimitPrice;
        e.volume=p->VolumeTotalOriginal; e.volume_traded=p->VolumeTraded;
        e.volume_remaining=p->VolumeTotal;
        // RequestID is critical for correlating asynchronous request errors.
        if (!request) e.request_id=p->RequestID;
        e.reserved0=p->OrderSubmitStatus;
    }
    return e;
}
ctp_event trade_event(CThostFtdcTradeField *p, int request = 0, bool last = true) noexcept {
    auto e=event_for(CTP_TRADE,CTP_TRADER,request,last);
    if (p) {
        copy_field(e.instrument,p->InstrumentID); copy_field(e.exchange,p->ExchangeID);
        copy_field(e.trading_day,p->TradingDay); copy_field(e.update_time,p->TradeTime);
        copy_field(e.order_ref,p->OrderRef); copy_field(e.order_sys_id,p->OrderSysID);
        copy_field(e.trade_id,p->TradeID); e.direction=p->Direction; e.offset=p->OffsetFlag;
        e.hedge_flag=p->HedgeFlag; e.trade_price=p->Price; e.volume=p->Volume;
    }
    return e;
}
struct TraderSpi final : CThostFtdcTraderSpi, SpiBase {
    explicit TraderSpi(Context &c) : SpiBase(c,CTP_TRADER) {}
    void OnFrontConnected() override { connection(true); }
    void OnFrontDisconnected(int reason) override { connection(false,reason); }
    void OnHeartBeatWarning(int elapsed) override { heartbeat(elapsed); }
    void OnRspUserLogin(CThostFtdcRspUserLoginField *p, CThostFtdcRspInfoField *i, int r, bool l) override { login(p,i,r,l); }
    void OnRspError(CThostFtdcRspInfoField *i, int r, bool l) override { error(i,r,l); }
#ifdef CTP_ENABLE_AUTH
    void OnRspAuthenticate(CThostFtdcRspAuthenticateField *, CThostFtdcRspInfoField *i, int r, bool l) override {
        auto e=event_for(CTP_AUTHENTICATED,CTP_TRADER,r,l); response_info(e,i); ctx.push(e);
    }
#endif
#ifndef CTP_MINI
    void OnRspSettlementInfoConfirm(CThostFtdcSettlementInfoConfirmField *p, CThostFtdcRspInfoField *i, int r, bool l) override {
        auto e=event_for(CTP_SETTLEMENT,CTP_TRADER,r,l); response_info(e,i);
        if (l && !p && !e.error_id) { e.error_id=CTP_INVALID; copy_text(e.message,"empty settlement confirmation response"); }
        if (l) ctx.settlement.store(p && !e.error_id); ctx.push(e);
    }
#endif
    void OnRtnOrder(CThostFtdcOrderField *p) override { if(p) ctx.push(order_event(p)); }
    void OnRtnTrade(CThostFtdcTradeField *p) override { if(p) ctx.push(trade_event(p)); }
    void OnRspQryOrder(CThostFtdcOrderField *p, CThostFtdcRspInfoField *i, int r, bool l) override {
        auto e=order_event(p,r,l); e.reserved1=1; response_info(e,i); ctx.push(e);
    }
    void OnRspQryTrade(CThostFtdcTradeField *p, CThostFtdcRspInfoField *i, int r, bool l) override {
        auto e=trade_event(p,r,l); e.reserved1=1; response_info(e,i); ctx.push(e);
    }
    void insert_response(CThostFtdcInputOrderField *p, CThostFtdcRspInfoField *i, int r, bool l) noexcept {
        auto e=event_for(CTP_ORDER_INSERT_RESPONSE,CTP_TRADER,r,l); response_info(e,i);
        if(p) { copy_field(e.order_ref,p->OrderRef); copy_field(e.instrument,p->InstrumentID);
            e.direction=p->Direction; e.offset=p->CombOffsetFlag[0]; e.volume=p->VolumeTotalOriginal;
            e.limit_price=p->LimitPrice; if(!r) e.request_id=p->RequestID; }
        ctx.push(e);
    }
    void OnRspOrderInsert(CThostFtdcInputOrderField *p, CThostFtdcRspInfoField *i, int r, bool l) override { insert_response(p,i,r,l); }
    void OnErrRtnOrderInsert(CThostFtdcInputOrderField *p, CThostFtdcRspInfoField *i) override { insert_response(p,i,0,true); }
    template<class T> void cancel_response(T *p, CThostFtdcRspInfoField *i, int r, bool l) noexcept {
        auto e=event_for(CTP_ORDER_CANCEL_RESPONSE,CTP_TRADER,r,l); response_info(e,i);
        if(p) { copy_field(e.order_ref,p->OrderRef); copy_field(e.instrument,p->InstrumentID);
            copy_field(e.exchange,p->ExchangeID); copy_field(e.order_sys_id,p->OrderSysID);
            e.front_id=p->FrontID; e.session_id=p->SessionID; if(!r) e.request_id=p->RequestID; }
        ctx.push(e);
    }
    void OnRspOrderAction(CThostFtdcInputOrderActionField *p, CThostFtdcRspInfoField *i, int r, bool l) override { cancel_response(p,i,r,l); }
    void OnErrRtnOrderAction(CThostFtdcOrderActionField *p, CThostFtdcRspInfoField *i) override { cancel_response(p,i,0,true); }
    void OnRspQryInstrument(CThostFtdcInstrumentField *p, CThostFtdcRspInfoField *i, int r, bool l) override {
        auto e=event_for(CTP_INSTRUMENT,CTP_TRADER,r,l); response_info(e,i);
        if(p) { copy_field(e.instrument,p->InstrumentID); copy_field(e.exchange,p->ExchangeID);
            copy_field(e.message,p->InstrumentName); e.price_tick=p->PriceTick; e.volume_multiple=p->VolumeMultiple;
            e.reserved0=p->IsTrading; e.reserved1=p->ProductClass; }
        ctx.push(e);
    }
    void OnRspQryTradingAccount(CThostFtdcTradingAccountField *p, CThostFtdcRspInfoField *i, int r, bool l) override {
        auto e=event_for(CTP_ACCOUNT,CTP_TRADER,r,l); response_info(e,i);
        if(p) { copy_field(e.trading_day,p->TradingDay); e.balance=p->Balance; e.available=p->Available;
            e.margin=p->CurrMargin; e.commission=p->Commission; e.position_profit=p->PositionProfit; }
        ctx.push(e);
    }
    void OnRspQryInvestorPosition(CThostFtdcInvestorPositionField *p, CThostFtdcRspInfoField *i, int r, bool l) override {
        auto e=event_for(CTP_POSITION,CTP_TRADER,r,l); response_info(e,i);
        if(p) { copy_field(e.instrument,p->InstrumentID); copy_field(e.trading_day,p->TradingDay);
            e.direction=p->PosiDirection; e.position_date=p->PositionDate; e.hedge_flag=p->HedgeFlag;
            e.position=p->Position; e.today_position=p->TodayPosition; e.yd_position=p->YdPosition;
            e.margin=p->UseMargin; e.position_profit=p->PositionProfit; e.commission=p->Commission;
            e.pre_close=p->OpenCost; }
        ctx.push(e);
    }
};
#endif
Context::~Context() {
#ifdef CTP_VENDOR_ADAPTER
    if (vendor) { ctp_vendor_destroy(vendor); vendor = nullptr; }
#endif
#ifdef CTP_WITH_VENDOR
    // Keep SPI + queue alive until SDK Release has stopped its worker threads.
    // Release is the SDK's prescribed destruction path; never delete API objects.
    try { if(md) { md->RegisterSpi(nullptr); md->Release(); md=nullptr; } }
    catch (...) { fail(CTP_EXCEPTION,"exception releasing market data SDK"); }
    try { if(trader) { trader->RegisterSpi(nullptr); trader->Release(); trader=nullptr; } }
    catch (...) { fail(CTP_EXCEPTION,"exception releasing trader SDK"); }
#endif
}
} // namespace

extern "C" {
uint32_t ctp_abi_version(void) { return CTP_ABI_VERSION; }
uint32_t ctp_event_size(void) { return sizeof(ctp_event); }
uint32_t ctp_order_size(void) { return sizeof(ctp_order); }
uint32_t ctp_cancel_size(void) { return sizeof(ctp_cancel); }
int32_t ctp_has_live_backend(void) {
#if defined(CTP_WITH_VENDOR) || defined(CTP_VENDOR_ADAPTER)
    return 1;
#else
    return 0;
#endif
}
void *ctp_create(int32_t mock, const char *flow_path) {
    try {
        if (mock != 0 && mock != 1) { fail(CTP_INVALID,"mock must be 0 or 1"); return nullptr; }
        if (!mock && !ctp_has_live_backend()) { fail(CTP_UNSUPPORTED,"bridge built without vendor CTP libraries"); return nullptr; }
        auto c = std::unique_ptr<Context>(new Context(mock != 0,flow_path));
#ifdef CTP_VENDOR_ADAPTER
        if (!mock) {
            std::string md = vendor_environment(L"CTP_MD_DLL");
            if (md.empty()) md = vendor_environment(L"LIBSTRATEGY_CTP_MD_DLL");
            std::string trader = vendor_environment(L"CTP_TRADER_DLL");
            if (trader.empty()) trader = vendor_environment(L"LIBSTRATEGY_CTP_TRADER_DLL");
            if (md.empty() || trader.empty()) {
                fail(CTP_INVALID,"set CTP_MD_DLL/CTP_TRADER_DLL (or LIBSTRATEGY_CTP_MD_DLL/LIBSTRATEGY_CTP_TRADER_DLL) to matching x64 SDK paths");
                return nullptr;
            }
            c->vendor = ctp_vendor_create(md.c_str(),trader.c_str(),c->flow_path.c_str(),vendor_event,c.get(),std::malloc,std::free);
            if (!c->vendor) {
                char error[1024]{}; ctp_vendor_last_error(nullptr,error,sizeof(error));
                fail(CTP_EXCEPTION,*error ? error : "failed loading vendor DLLs");
                return nullptr;
            }
        }
#endif
        return c.release();
    } catch (const std::exception &e) { fail(CTP_EXCEPTION,e.what()); return nullptr; }
    catch (...) { fail(CTP_EXCEPTION,"failed to create CTP handle"); return nullptr; }
}
void ctp_destroy(void *handle) {
    // SDK Release must not throw; still contain exceptions at the C boundary.
    try { delete static_cast<Context *>(handle); }
    catch (...) { fail(CTP_EXCEPTION,"exception releasing CTP SDK"); }
}
int32_t ctp_sdk_probe(void *handle) {
    return guarded([&] {
        auto &c = context(handle);
#ifdef CTP_VENDOR_ADAPTER
        if (c.mock || !c.vendor) return fail(CTP_UNSUPPORTED,"SDK probe requires a live vendor adapter handle");
        if (!c.fronts[CTP_MD].empty() || !c.fronts[CTP_TRADER].empty())
            return fail(CTP_INVALID,"SDK probe must run before connecting");
        const int result=ctp_vendor_probe(c.vendor);
        // A Mini API needs Init/Release even for a diagnostic. It uses a local
        // loopback front; discard those transport events before a later real
        // connection can cause Julia to mistake them for its own connection.
        {
            std::lock_guard<std::mutex> lock(c.queue_mutex);
            c.events.clear();
        }
        c.connected[CTP_MD]=c.connected[CTP_TRADER]=false;
        c.logged[CTP_MD]=c.logged[CTP_TRADER]=false;
        c.settlement=false;
        return adapter_result(c,result);
#else
        return fail(CTP_UNSUPPORTED,"SDK probe is available in the Windows vendor adapter build");
#endif
    });
}
int32_t ctp_sdk_versions(void *handle,char *md,uint32_t md_size,char *trader,uint32_t trader_size) {
    return guarded([&] {
        auto &c = context(handle);
#ifdef CTP_VENDOR_ADAPTER
        if (c.mock || !c.vendor) return fail(CTP_UNSUPPORTED,"SDK versions require a live vendor adapter handle");
        return adapter_result(c,ctp_vendor_versions(c.vendor,md,md_size,trader,trader_size));
#else
        return fail(CTP_UNSUPPORTED,"SDK versions are available in the Windows vendor adapter build");
#endif
    });
}
int32_t ctp_connect(void *handle, int32_t source, const char *front) {
    return guarded([&] {
        auto &c=context(handle);
        if(!source_valid(source) || !front || !*front) return fail(CTP_INVALID,"invalid source/front address");
        if(!c.fronts[source].empty()) return fail(CTP_INVALID,"source already initialized; SDK reconnects automatically");
        c.fronts[source]=front;
        if(c.mock) { c.connected[source]=true; c.push(event_for(CTP_CONNECTED,source)); return 0; }
#if defined(CTP_VENDOR_ADAPTER)
        return adapter_result(c,ctp_vendor_connect(c.vendor,source,front));
#elif defined(CTP_WITH_VENDOR)
        if(source==CTP_MD) {
            c.md_spi.reset(new MdSpi(c)); c.md=CThostFtdcMdApi::CreateFtdcMdApi(c.flow_path.c_str());
            if(!c.md) return fail(CTP_EXCEPTION,"CreateFtdcMdApi returned null");
            c.md->RegisterSpi(c.md_spi.get()); c.md->RegisterFront(&c.fronts[source][0]); c.md->Init();
        } else {
            c.trader_spi.reset(new TraderSpi(c)); c.trader=CThostFtdcTraderApi::CreateFtdcTraderApi(c.flow_path.c_str());
            if(!c.trader) return fail(CTP_EXCEPTION,"CreateFtdcTraderApi returned null");
            c.trader->RegisterSpi(c.trader_spi.get());
            c.trader->SubscribePrivateTopic(THOST_TERT_QUICK); c.trader->SubscribePublicTopic(THOST_TERT_QUICK);
            c.trader->RegisterFront(&c.fronts[source][0]); c.trader->Init();
        }
#endif
        return 0;
    });
}
int32_t ctp_login(void *handle,int32_t source,const char *broker,const char *user,const char *password,int32_t request_id) {
    return guarded([&] {
        auto &c=context(handle);
        if(!source_valid(source) || !broker || !*broker || !user || !*user || !password)
            return fail(CTP_INVALID,"invalid source or login fields");
        if(!c.connected[source]) return fail(CTP_NOT_READY,"wait for connected event before login");
        c.brokers[source]=broker; c.users[source]=user;
        if(c.mock) {
            c.logged[source]=true; auto e=event_for(CTP_LOGIN,source,request_id);
            e.front_id=1; e.session_id=1; copy_text(e.order_ref,"0"); copy_text(e.trading_day,"20000101"); c.push(e); return 0;
        }
#if defined(CTP_VENDOR_ADAPTER)
        return adapter_result(c,ctp_vendor_login(c.vendor,source,broker,user,password,request_id));
#elif defined(CTP_WITH_VENDOR)
        CThostFtdcReqUserLoginField f{};
        request_text(f.BrokerID,broker); request_text(f.UserID,user); request_text(f.Password,password);
        return sdk_result(source==CTP_MD ? c.md->ReqUserLogin(&f,request_id) : c.trader->ReqUserLogin(&f,request_id));
#else
        return fail(CTP_UNSUPPORTED,"vendor backend unavailable");
#endif
    });
}
int32_t ctp_authenticate(void *handle,const char *broker,const char *user,const char *app_id,const char *auth_code,int32_t request_id) {
    return guarded([&] {
        auto &c=context(handle);
        if(!broker || !user || !app_id || !auth_code) return fail(CTP_INVALID,"null authentication field");
        if(!c.connected[CTP_TRADER]) return fail(CTP_NOT_READY,"trader not connected");
        if(c.mock) { c.push(event_for(CTP_AUTHENTICATED,CTP_TRADER,request_id)); return 0; }
#if defined(CTP_VENDOR_ADAPTER)
        return adapter_result(c,ctp_vendor_authenticate(c.vendor,broker,user,app_id,auth_code,request_id));
#elif defined(CTP_WITH_VENDOR) && defined(CTP_ENABLE_AUTH)
        CThostFtdcReqAuthenticateField f{};
        request_text(f.BrokerID,broker); request_text(f.UserID,user); request_text(f.AppID,app_id); request_text(f.AuthCode,auth_code);
        return sdk_result(c.trader->ReqAuthenticate(&f,request_id));
#else
        return fail(CTP_UNSUPPORTED,"bundled old CTP SDK has no authentication API; build with matching modern SDK and CTP_ENABLE_AUTH=ON");
#endif
    });
}
int32_t ctp_settlement_confirm(void *handle,int32_t request_id) {
    return guarded([&] {
        auto &c=context(handle);
        if(!c.logged[CTP_TRADER]) return fail(CTP_NOT_READY,"trader not logged in");
#ifdef CTP_MINI
        // Mini has no ReqSettlementInfoConfirm/OnRspSettlementInfoConfirm. This
        // is a capability acknowledgement, not a broker confirmation response.
        auto e=event_for(CTP_SETTLEMENT,CTP_TRADER,request_id);
        e.reserved0=1;
        copy_text(e.message,"CTP Mini SDK has no settlement confirmation endpoint");
        c.settlement=true; c.push(e); return 0;
#else
        if(c.mock) { c.settlement=true; c.push(event_for(CTP_SETTLEMENT,CTP_TRADER,request_id)); return 0; }
#if defined(CTP_VENDOR_ADAPTER)
        return adapter_result(c,ctp_vendor_settlement(c.vendor,request_id));
#elif defined(CTP_WITH_VENDOR)
        CThostFtdcSettlementInfoConfirmField f{};
        request_text(f.BrokerID,c.brokers[CTP_TRADER].c_str()); request_text(f.InvestorID,c.users[CTP_TRADER].c_str());
        return sdk_result(c.trader->ReqSettlementInfoConfirm(&f,request_id));
#else
        return fail(CTP_UNSUPPORTED,"vendor backend unavailable");
#endif
#endif
    });
}
int32_t ctp_subscribe(void *handle,const char *const *instruments,int32_t count,int32_t unsubscribe) {
    return guarded([&] {
        auto &c=context(handle);
        if(!instruments || count<=0) return fail(CTP_INVALID,"subscription list is empty");
        if(!c.logged[CTP_MD]) return fail(CTP_NOT_READY,"market data not logged in");
        std::vector<std::string> names; names.reserve(count);
        for(int i=0;i<count;++i) {
            if(!instruments[i] || !*instruments[i]) return fail(CTP_INVALID,"empty subscription instrument");
#ifdef CTP_WITH_VENDOR
            if(std::strlen(instruments[i])>=sizeof(TThostFtdcInstrumentIDType)) return fail(CTP_INVALID,"instrument exceeds SDK capacity");
#endif
            names.emplace_back(instruments[i]);
        }
        if(c.mock) {
            for(int i=0;i<count;++i) { auto e=event_for(CTP_SUBSCRIPTION,CTP_MD,0,i==count-1);
                copy_text(e.instrument,names[i].c_str()); e.reserved0=unsubscribe!=0; c.push(e); }
            return 0;
        }
#if defined(CTP_VENDOR_ADAPTER)
        return adapter_result(c,ctp_vendor_subscribe(c.vendor,instruments,count,unsubscribe));
#elif defined(CTP_WITH_VENDOR)
        std::vector<char *> ptrs; ptrs.reserve(count);
        for(auto &s:names) ptrs.push_back(&s[0]);
        return sdk_result(unsubscribe ? c.md->UnSubscribeMarketData(ptrs.data(),count) : c.md->SubscribeMarketData(ptrs.data(),count));
#else
        return fail(CTP_UNSUPPORTED,"vendor backend unavailable");
#endif
    });
}
int32_t ctp_query(void *handle,int32_t kind,const char *instrument,int32_t request_id) {
    return guarded([&] {
        auto &c=context(handle);
        if(kind<CTP_QUERY_INSTRUMENT || kind>CTP_QUERY_TRADE) return fail(CTP_INVALID,"unknown query kind");
        if(!c.logged[CTP_TRADER]) return fail(CTP_NOT_READY,"trader not logged in");
        if(!instrument) instrument="";
        if(c.mock) {
            int types[]={0,CTP_INSTRUMENT,CTP_ACCOUNT,CTP_POSITION,CTP_ORDER,CTP_TRADE};
            // An empty response terminates the query. Mock does not invent an
            // exchange account, contract metadata, or historical positions.
            auto e=event_for(types[kind],CTP_TRADER,request_id); e.reserved1=1; c.push(e); return 0;
        }
#if defined(CTP_VENDOR_ADAPTER)
        return adapter_result(c,ctp_vendor_query(c.vendor,kind,instrument,request_id));
#elif defined(CTP_WITH_VENDOR)
        if(kind==CTP_QUERY_INSTRUMENT) { CThostFtdcQryInstrumentField f{}; request_text(f.InstrumentID,instrument);
            return sdk_result(c.trader->ReqQryInstrument(&f,request_id)); }
        if(kind==CTP_QUERY_ACCOUNT) { CThostFtdcQryTradingAccountField f{};
            request_text(f.BrokerID,c.brokers[CTP_TRADER].c_str()); request_text(f.InvestorID,c.users[CTP_TRADER].c_str());
            return sdk_result(c.trader->ReqQryTradingAccount(&f,request_id)); }
        if(kind==CTP_QUERY_POSITION) { CThostFtdcQryInvestorPositionField f{};
            request_text(f.BrokerID,c.brokers[CTP_TRADER].c_str()); request_text(f.InvestorID,c.users[CTP_TRADER].c_str()); request_text(f.InstrumentID,instrument);
            return sdk_result(c.trader->ReqQryInvestorPosition(&f,request_id)); }
        if(kind==CTP_QUERY_ORDER) { CThostFtdcQryOrderField f{};
            request_text(f.BrokerID,c.brokers[CTP_TRADER].c_str()); request_text(f.InvestorID,c.users[CTP_TRADER].c_str()); request_text(f.InstrumentID,instrument);
            return sdk_result(c.trader->ReqQryOrder(&f,request_id)); }
        CThostFtdcQryTradeField f{};
        request_text(f.BrokerID,c.brokers[CTP_TRADER].c_str()); request_text(f.InvestorID,c.users[CTP_TRADER].c_str()); request_text(f.InstrumentID,instrument);
        return sdk_result(c.trader->ReqQryTrade(&f,request_id));
#else
        return fail(CTP_UNSUPPORTED,"vendor backend unavailable");
#endif
    });
}
int32_t ctp_order_insert(void *handle,const ctp_order *order,uint32_t size) {
    return guarded([&] {
        auto &c=context(handle);
        if(size!=sizeof(ctp_order)) return fail(CTP_ABI_MISMATCH,"ctp_order size mismatch");
        if(!order || !terminated(order->instrument) || !terminated(order->exchange) || !terminated(order->order_ref)
            || !*order->instrument || !*order->order_ref || order->volume<=0 || !std::isfinite(order->price) || order->price<=0
            || order->price>=std::numeric_limits<double>::max()/2
            || (order->direction!='0' && order->direction!='1') || order->offset<'0' || order->offset>'6')
            return fail(CTP_INVALID,"invalid limit order fields");
        if(!c.logged[CTP_TRADER] || !c.settlement) return fail(CTP_NOT_READY,"trader login and settlement confirmation required");
        if(c.queue_failed.load()) return fail(CTP_QUEUE_FAILED,"event queue failed; order submission disabled");
        if(c.mock) {
            if(c.mock_orders.count(order->order_ref)) return fail(CTP_INVALID,"duplicate order reference");
            auto e=event_for(CTP_ORDER,CTP_TRADER,order->request_id);
            copy_field(e.instrument,order->instrument); copy_field(e.exchange,order->exchange); copy_field(e.order_ref,order->order_ref);
            e.volume=e.volume_remaining=order->volume; e.limit_price=order->price;
            e.direction=order->direction; e.offset=order->offset; e.order_status='3'; e.front_id=e.session_id=1;
            c.mock_orders.emplace(e.order_ref,e); c.push(e); return 0;
        }
#if defined(CTP_VENDOR_ADAPTER)
        return adapter_result(c,ctp_vendor_insert(c.vendor,order));
#elif defined(CTP_WITH_VENDOR)
        CThostFtdcInputOrderField f{};
        request_text(f.BrokerID,c.brokers[CTP_TRADER].c_str()); request_text(f.InvestorID,c.users[CTP_TRADER].c_str());
        request_text(f.UserID,c.users[CTP_TRADER].c_str()); request_text(f.InstrumentID,order->instrument); request_text(f.OrderRef,order->order_ref);
        request_exchange(f,order->exchange,0);
        f.RequestID=order->request_id; f.OrderPriceType=THOST_FTDC_OPT_LimitPrice;
        f.Direction=static_cast<char>(order->direction); f.CombOffsetFlag[0]=static_cast<char>(order->offset);
        f.CombHedgeFlag[0]=THOST_FTDC_HF_Speculation; f.LimitPrice=order->price; f.VolumeTotalOriginal=order->volume;
        f.TimeCondition=order->time_condition ? static_cast<char>(order->time_condition) : THOST_FTDC_TC_GFD;
        f.VolumeCondition=order->volume_condition ? static_cast<char>(order->volume_condition) : THOST_FTDC_VC_AV;
        f.MinVolume=1; f.ContingentCondition=THOST_FTDC_CC_Immediately; f.ForceCloseReason=THOST_FTDC_FCC_NotForceClose;
        return sdk_result(c.trader->ReqOrderInsert(&f,order->request_id));
#else
        return fail(CTP_UNSUPPORTED,"vendor backend unavailable");
#endif
    });
}
int32_t ctp_order_cancel(void *handle,const ctp_cancel *order,uint32_t size) {
    return guarded([&] {
        auto &c=context(handle);
        if(size!=sizeof(ctp_cancel)) return fail(CTP_ABI_MISMATCH,"ctp_cancel size mismatch");
        if(!order || !terminated(order->instrument) || !terminated(order->exchange) || !terminated(order->order_ref)
            || !terminated(order->order_sys_id) || !*order->instrument
            || ((!*order->exchange || !*order->order_sys_id) && (!*order->order_ref || !order->front_id || !order->session_id)))
            return fail(CTP_INVALID,"cancel requires exchange/system ID or front/session/order reference");
        if(!c.logged[CTP_TRADER]) return fail(CTP_NOT_READY,"trader not logged in");
        if(c.mock) {
            auto it=c.mock_orders.find(order->order_ref);
            if(it==c.mock_orders.end() || it->second.order_status=='5') return fail(CTP_INVALID,"mock order not found or already canceled");
            it->second.order_status='5'; it->second.request_id=order->request_id; c.push(it->second); return 0;
        }
#if defined(CTP_VENDOR_ADAPTER)
        return adapter_result(c,ctp_vendor_cancel(c.vendor,order));
#elif defined(CTP_WITH_VENDOR)
        CThostFtdcInputOrderActionField f{};
        request_text(f.BrokerID,c.brokers[CTP_TRADER].c_str()); request_text(f.InvestorID,c.users[CTP_TRADER].c_str());
        request_text(f.UserID,c.users[CTP_TRADER].c_str()); request_text(f.InstrumentID,order->instrument);
        request_text(f.OrderRef,order->order_ref); request_text(f.ExchangeID,order->exchange); request_text(f.OrderSysID,order->order_sys_id);
        f.RequestID=order->request_id; f.OrderActionRef=order->action_ref; f.FrontID=order->front_id; f.SessionID=order->session_id;
        f.ActionFlag=THOST_FTDC_AF_Delete; return sdk_result(c.trader->ReqOrderAction(&f,order->request_id));
#else
        return fail(CTP_UNSUPPORTED,"vendor backend unavailable");
#endif
    });
}
int32_t ctp_poll(void *handle,ctp_event *event,uint32_t size,int32_t timeout_ms) {
    return guarded([&] {
        auto &c=context(handle);
        if(size!=sizeof(ctp_event)) return fail(CTP_ABI_MISMATCH,"ctp_event size mismatch");
        if(!event || timeout_ms<0) return fail(CTP_INVALID,"invalid event buffer or timeout");
        std::unique_lock<std::mutex> lock(c.queue_mutex);
        if(timeout_ms>0) c.queue_ready.wait_for(lock,std::chrono::milliseconds(timeout_ms),[&]{return !c.events.empty() || c.queue_failed.load();});
        if(c.queue_failed.load()) return fail(CTP_QUEUE_FAILED,"fatal: event queue allocation failed; stop trading and reconcile account");
        if(c.events.empty()) return 0;
        *event=c.events.front(); c.events.pop_front(); return 1;
    });
}
int32_t ctp_last_error(void *,char *buffer,uint32_t capacity) {
    if(buffer && capacity) {
        const size_t n=last_error.size()<capacity-1 ? last_error.size() : capacity-1;
        std::memcpy(buffer,last_error.data(),n); buffer[n]='\0';
    }
    return static_cast<int32_t>(last_error.size());
}
int32_t ctp_mock_push(void *handle,const ctp_event *event,uint32_t size) {
    return guarded([&] {
        auto &c=context(handle);
        if(size!=sizeof(ctp_event)) return fail(CTP_ABI_MISMATCH,"ctp_event size mismatch");
        if(!event) return fail(CTP_INVALID,"null event");
        if(!c.mock) return fail(CTP_UNSUPPORTED,"mock injection refused on live handle");
        c.push(*event); return c.queue_failed.load() ? fail(CTP_QUEUE_FAILED,"event queue failed") : 0;
    });
}
uint32_t ctp_depth_event_size(void) { return sizeof(ctp_depth_event); }
int32_t ctp_set_full_depth(void *handle,int32_t enable) {
    return guarded([&] {
        auto &c=context(handle);
        c.full_depth_mode.store(enable!=0, std::memory_order_relaxed);
#ifdef CTP_VENDOR_ADAPTER
        if (c.vendor) ctp_vendor_set_depth_cb(c.vendor, vendor_depth, enable != 0 ? 1 : 0);
#endif
        return 0;
    });
}
int32_t ctp_poll_depth(void *handle,ctp_depth_event *event,uint32_t size,int32_t timeout_ms) {
    return guarded([&] {
        auto &c=context(handle);
        if(size!=sizeof(ctp_depth_event)) return fail(CTP_ABI_MISMATCH,"ctp_depth_event size mismatch");
        if(!event || timeout_ms<0) return fail(CTP_INVALID,"invalid depth event buffer or timeout");
        std::unique_lock<std::mutex> lock(c.queue_mutex);
        if(timeout_ms>0) c.queue_ready.wait_for(lock,std::chrono::milliseconds(timeout_ms),[&]{return !c.depth_events.empty() || c.queue_failed.load();});
        if(c.queue_failed.load()) return fail(CTP_QUEUE_FAILED,"fatal: event queue allocation failed; stop trading and reconcile account");
        if(c.depth_events.empty()) return 0;
        *event=c.depth_events.front(); c.depth_events.pop_front(); return 1;
    });
}
int32_t ctp_mock_push_depth(void *handle,const ctp_depth_event *event,uint32_t size) {
    return guarded([&] {
        auto &c=context(handle);
        if(size!=sizeof(ctp_depth_event)) return fail(CTP_ABI_MISMATCH,"ctp_depth_event size mismatch");
        if(!event) return fail(CTP_INVALID,"null depth event");
        if(!c.mock) return fail(CTP_UNSUPPORTED,"mock injection refused on live handle");
        c.push_depth(*event); return c.queue_failed.load() ? fail(CTP_QUEUE_FAILED,"event queue failed") : 0;
    });
}
} // extern C
