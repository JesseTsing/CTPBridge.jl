// This translation unit MUST be compiled with the Microsoft C++ ABI.
// It deliberately uses no STL: the queue and its allocator live behind C ABI.
#if !defined(_MSC_VER) || !defined(_M_X64)
#error Compile this translation unit with an MSVC-compatible x64 compiler
#endif
#include "ctp_vendor.h"
#include "ThostFtdcMdApi.h"
#include "ThostFtdcTraderApi.h"

extern "C" {
// MSVC floating-point usage marker; this adapter does not link the MSVC CRT.
int _fltused = 0;
__declspec(dllimport) void * __stdcall LoadLibraryExW(const wchar_t *, void *, unsigned long);
__declspec(dllimport) void * __stdcall GetProcAddress(void *, const char *);
__declspec(dllimport) int __stdcall FreeLibrary(void *);
__declspec(dllimport) int __stdcall MultiByteToWideChar(unsigned int, unsigned long,
    const char *, int, wchar_t *, int);
}
void *operator new(size_t, void *p) noexcept { return p; }

namespace {
void zero(void *p,size_t n) { unsigned char *b=(unsigned char*)p; while(n--) *b++=0; }
size_t length(const char *p) { size_t n=0; if(p) while(p[n]) ++n; return n; }
void copy(char *dst,size_t cap,const char *src) {
    if(!cap) return; size_t i=0;
    if(src) for(;i+1<cap && src[i];++i) dst[i]=src[i];
    dst[i]=0;
}
template<size_t N> bool request_text(char (&dst)[N],const char *src) {
    if(!src || length(src)>=N) return false; copy(dst,N,src); return true;
}
template<size_t N,size_t M> void field(char (&dst)[N],const char (&src)[M]) {
    size_t i=0; while(i+1<N && i<M && src[i]) {dst[i]=src[i];++i;} dst[i]=0;
}
ctp_event event_for(int type,int source,int req=0,bool last=true) {
    ctp_event e; zero(&e,sizeof(e)); e.type=type;e.source=source;e.request_id=req;e.is_last=last;return e;
}
void response(ctp_event &e,const CThostFtdcRspInfoField *info) {
    if(info) {e.error_id=info->ErrorID;field(e.message,info->ErrorMsg);}
}
struct Vendor;
void emit(Vendor *,const ctp_event &);
bool is_full_depth(const Vendor *);
void emit_depth(Vendor *,const ctp_depth_event &);
double quiet_nan_val() {
    union { uint64_t u; double d; } x = { 0x7ff8000000000000ULL };
    return x.d;
}
template<class T> auto get_banding_upper(const T *p, int) -> decltype(p->BandingUpperPrice, double()) {
    return p->BandingUpperPrice;
}
template<class T> double get_banding_upper(const T *, long) { return quiet_nan_val(); }
template<class T> auto get_banding_lower(const T *p, int) -> decltype(p->BandingLowerPrice, double()) {
    return p->BandingLowerPrice;
}
template<class T> double get_banding_lower(const T *, long) { return quiet_nan_val(); }
struct SpiBase {
    Vendor *ctx; int source;
    SpiBase(Vendor *v,int s):ctx(v),source(s){}
    void connection(bool up,int reason=0) {
        ctp_event e=event_for(up?CTP_CONNECTED:CTP_DISCONNECTED,source);e.error_id=reason;emit(ctx,e);
    }
    void login(CThostFtdcRspUserLoginField *p,CThostFtdcRspInfoField *i,int r,bool l) {
        ctp_event e=event_for(CTP_LOGIN,source,r,l);response(e,i);
        if(p) {field(e.trading_day,p->TradingDay);field(e.update_time,p->LoginTime);
            field(e.order_ref,p->MaxOrderRef);e.front_id=p->FrontID;e.session_id=p->SessionID;}
        if(l && !p && !e.error_id) {
            e.error_id=CTP_INVALID;copy(e.message,sizeof(e.message),"SDK returned an empty successful login response");
        }
        emit(ctx,e);
    }
    void error(CThostFtdcRspInfoField *i,int r,bool l) {
        ctp_event e=event_for(CTP_ERROR,source,r,l);response(e,i);emit(ctx,e);
    }
    void heartbeat(int elapsed) {
        ctp_event e=event_for(CTP_HEARTBEAT,source);e.volume=elapsed;emit(ctx,e);
    }
};
struct MdSpi final:CThostFtdcMdSpi,SpiBase {
    explicit MdSpi(Vendor *v):SpiBase(v,CTP_MD){}
    void OnFrontConnected() override {connection(true);}
    void OnFrontDisconnected(int r) override {connection(false,r);}
    void OnHeartBeatWarning(int t) override {heartbeat(t);}
    void OnRspUserLogin(CThostFtdcRspUserLoginField *p,CThostFtdcRspInfoField *i,int r,bool l) override {login(p,i,r,l);}
    void OnRspError(CThostFtdcRspInfoField *i,int r,bool l) override {error(i,r,l);}
    void subscription(CThostFtdcSpecificInstrumentField *p,CThostFtdcRspInfoField *i,int r,bool l,bool u) {
        ctp_event e=event_for(CTP_SUBSCRIPTION,CTP_MD,r,l);e.reserved0=u;response(e,i);
        if(p) field(e.instrument,p->InstrumentID);emit(ctx,e);
    }
    void OnRspSubMarketData(CThostFtdcSpecificInstrumentField *p,CThostFtdcRspInfoField *i,int r,bool l) override {subscription(p,i,r,l,false);}
    void OnRspUnSubMarketData(CThostFtdcSpecificInstrumentField *p,CThostFtdcRspInfoField *i,int r,bool l) override {subscription(p,i,r,l,true);}
    void OnRtnDepthMarketData(CThostFtdcDepthMarketDataField *p) override {
        if(!p)return;
        if(is_full_depth(ctx)) {
            ctp_depth_event d; zero(&d,sizeof(d));
            field(d.instrument,p->InstrumentID); field(d.exchange_id,p->ExchangeID);
            field(d.exchange_inst_id,p->ExchangeInstID);
            field(d.trading_day,p->TradingDay); field(d.action_day,p->ActionDay);
            field(d.update_time,p->UpdateTime);
            d.update_millisec=p->UpdateMillisec; d.volume=p->Volume;
            d.bid_volume1=p->BidVolume1; d.ask_volume1=p->AskVolume1;
            d.bid_volume2=p->BidVolume2; d.ask_volume2=p->AskVolume2;
            d.bid_volume3=p->BidVolume3; d.ask_volume3=p->AskVolume3;
            d.bid_volume4=p->BidVolume4; d.ask_volume4=p->AskVolume4;
            d.bid_volume5=p->BidVolume5; d.ask_volume5=p->AskVolume5;
            d.last_price=p->LastPrice;
            d.pre_settlement_price=p->PreSettlementPrice;
            d.pre_close_price=p->PreClosePrice;
            d.pre_open_interest=p->PreOpenInterest;
            d.open_price=p->OpenPrice;
            d.highest_price=p->HighestPrice;
            d.lowest_price=p->LowestPrice;
            d.turnover=p->Turnover;
            d.open_interest=p->OpenInterest;
            d.close_price=p->ClosePrice;
            d.settlement_price=p->SettlementPrice;
            d.upper_limit_price=p->UpperLimitPrice;
            d.lower_limit_price=p->LowerLimitPrice;
            d.pre_delta=p->PreDelta;
            d.curr_delta=p->CurrDelta;
            d.average_price=p->AveragePrice;
            d.banding_upper_price=get_banding_upper(p,0);
            d.banding_lower_price=get_banding_lower(p,0);
            d.bid_price1=p->BidPrice1; d.ask_price1=p->AskPrice1;
            d.bid_price2=p->BidPrice2; d.ask_price2=p->AskPrice2;
            d.bid_price3=p->BidPrice3; d.ask_price3=p->AskPrice3;
            d.bid_price4=p->BidPrice4; d.ask_price4=p->AskPrice4;
            d.bid_price5=p->BidPrice5; d.ask_price5=p->AskPrice5;
            emit_depth(ctx,d);
            return;
        }
        ctp_event e=event_for(CTP_DEPTH,CTP_MD);
        field(e.instrument,p->InstrumentID);field(e.exchange,p->ExchangeID);
        field(e.trading_day,p->TradingDay);field(e.update_time,p->UpdateTime);
        e.millisec=p->UpdateMillisec;e.last_price=p->LastPrice;e.bid_price=p->BidPrice1;
        e.ask_price=p->AskPrice1;e.volume=p->Volume;e.bid_volume=p->BidVolume1;
        e.ask_volume=p->AskVolume1;e.turnover=p->Turnover;e.open_interest=p->OpenInterest;
        e.upper_limit=p->UpperLimitPrice;e.lower_limit=p->LowerLimitPrice;e.pre_close=p->PreClosePrice;
        emit(ctx,e);
    }
};
ctp_event order_event(CThostFtdcOrderField *p,int req=0,bool last=true) {
    ctp_event e=event_for(CTP_ORDER,CTP_TRADER,req,last);
    if(p) {field(e.instrument,p->InstrumentID);field(e.exchange,p->ExchangeID);
        field(e.trading_day,p->TradingDay);field(e.update_time,p->InsertTime);
        field(e.order_ref,p->OrderRef);field(e.order_sys_id,p->OrderSysID);field(e.message,p->StatusMsg);
        e.front_id=p->FrontID;e.session_id=p->SessionID;e.direction=p->Direction;
        e.offset=p->CombOffsetFlag[0];e.hedge_flag=p->CombHedgeFlag[0];
        e.order_status=p->OrderStatus;e.limit_price=p->LimitPrice;e.volume=p->VolumeTotalOriginal;
        e.volume_traded=p->VolumeTraded;e.volume_remaining=p->VolumeTotal;e.reserved0=p->OrderSubmitStatus;
        if(!req)e.request_id=p->RequestID;}
    return e;
}
ctp_event trade_event(CThostFtdcTradeField *p,int req=0,bool last=true) {
    ctp_event e=event_for(CTP_TRADE,CTP_TRADER,req,last);
    if(p) {field(e.instrument,p->InstrumentID);field(e.exchange,p->ExchangeID);
        field(e.trading_day,p->TradingDay);field(e.update_time,p->TradeTime);
        field(e.order_ref,p->OrderRef);field(e.order_sys_id,p->OrderSysID);field(e.trade_id,p->TradeID);
        e.direction=p->Direction;e.offset=p->OffsetFlag;e.hedge_flag=p->HedgeFlag;
        e.trade_price=p->Price;e.volume=p->Volume;}
    return e;
}
struct TraderSpi final:CThostFtdcTraderSpi,SpiBase {
    explicit TraderSpi(Vendor *v):SpiBase(v,CTP_TRADER){}
    void OnFrontConnected() override {connection(true);}
    void OnFrontDisconnected(int r) override {connection(false,r);}
    void OnHeartBeatWarning(int t) override {heartbeat(t);}
    void OnRspUserLogin(CThostFtdcRspUserLoginField *p,CThostFtdcRspInfoField *i,int r,bool l) override {login(p,i,r,l);}
    void OnRspError(CThostFtdcRspInfoField *i,int r,bool l) override {error(i,r,l);}
#ifdef CTP_ENABLE_AUTH
    void OnRspAuthenticate(CThostFtdcRspAuthenticateField *,CThostFtdcRspInfoField *i,int r,bool l) override {
        ctp_event e=event_for(CTP_AUTHENTICATED,CTP_TRADER,r,l);response(e,i);emit(ctx,e);
    }
#endif
#ifndef CTP_MINI
    void OnRspSettlementInfoConfirm(CThostFtdcSettlementInfoConfirmField *p,CThostFtdcRspInfoField *i,int r,bool l) override {
        ctp_event e=event_for(CTP_SETTLEMENT,CTP_TRADER,r,l);response(e,i);
        if(l && !p && !e.error_id) {
            e.error_id=CTP_INVALID;copy(e.message,sizeof(e.message),"SDK returned an empty successful settlement response");
        }
        emit(ctx,e);
    }
#endif
    void OnRtnOrder(CThostFtdcOrderField *p) override {if(p)emit(ctx,order_event(p));}
    void OnRtnTrade(CThostFtdcTradeField *p) override {if(p)emit(ctx,trade_event(p));}
    void OnRspQryOrder(CThostFtdcOrderField *p,CThostFtdcRspInfoField *i,int r,bool l) override {
        ctp_event e=order_event(p,r,l);e.reserved1=1;response(e,i);emit(ctx,e);
    }
    void OnRspQryTrade(CThostFtdcTradeField *p,CThostFtdcRspInfoField *i,int r,bool l) override {
        ctp_event e=trade_event(p,r,l);e.reserved1=1;response(e,i);emit(ctx,e);
    }
    void insert_response(CThostFtdcInputOrderField *p,CThostFtdcRspInfoField *i,int r,bool l) {
        ctp_event e=event_for(CTP_ORDER_INSERT_RESPONSE,CTP_TRADER,r,l);response(e,i);
        if(p){field(e.order_ref,p->OrderRef);field(e.instrument,p->InstrumentID);
            e.direction=p->Direction;e.offset=p->CombOffsetFlag[0];e.volume=p->VolumeTotalOriginal;
            e.limit_price=p->LimitPrice;if(!r)e.request_id=p->RequestID;}emit(ctx,e);
    }
    void OnRspOrderInsert(CThostFtdcInputOrderField *p,CThostFtdcRspInfoField *i,int r,bool l) override {insert_response(p,i,r,l);}
    void OnErrRtnOrderInsert(CThostFtdcInputOrderField *p,CThostFtdcRspInfoField *i) override {insert_response(p,i,0,true);}
    template<class T> void cancel_response(T *p,CThostFtdcRspInfoField *i,int r,bool l) {
        ctp_event e=event_for(CTP_ORDER_CANCEL_RESPONSE,CTP_TRADER,r,l);response(e,i);
        if(p){field(e.order_ref,p->OrderRef);field(e.instrument,p->InstrumentID);field(e.exchange,p->ExchangeID);
            field(e.order_sys_id,p->OrderSysID);e.front_id=p->FrontID;e.session_id=p->SessionID;if(!r)e.request_id=p->RequestID;}
        emit(ctx,e);
    }
    void OnRspOrderAction(CThostFtdcInputOrderActionField *p,CThostFtdcRspInfoField *i,int r,bool l) override {cancel_response(p,i,r,l);}
    void OnErrRtnOrderAction(CThostFtdcOrderActionField *p,CThostFtdcRspInfoField *i) override {cancel_response(p,i,0,true);}
    void OnRspQryInstrument(CThostFtdcInstrumentField *p,CThostFtdcRspInfoField *i,int r,bool l) override {
        ctp_event e=event_for(CTP_INSTRUMENT,CTP_TRADER,r,l);response(e,i);
        if(p){field(e.instrument,p->InstrumentID);field(e.exchange,p->ExchangeID);field(e.message,p->InstrumentName);
            e.price_tick=p->PriceTick;e.volume_multiple=p->VolumeMultiple;
            e.reserved0=p->IsTrading;e.reserved1=p->ProductClass;}emit(ctx,e);
    }
    void OnRspQryTradingAccount(CThostFtdcTradingAccountField *p,CThostFtdcRspInfoField *i,int r,bool l) override {
        ctp_event e=event_for(CTP_ACCOUNT,CTP_TRADER,r,l);response(e,i);
        if(p){field(e.trading_day,p->TradingDay);e.balance=p->Balance;e.available=p->Available;
            e.margin=p->CurrMargin;e.commission=p->Commission;e.position_profit=p->PositionProfit;}emit(ctx,e);
    }
    void OnRspQryInvestorPosition(CThostFtdcInvestorPositionField *p,CThostFtdcRspInfoField *i,int r,bool l) override {
        ctp_event e=event_for(CTP_POSITION,CTP_TRADER,r,l);response(e,i);
        if(p){field(e.instrument,p->InstrumentID);field(e.trading_day,p->TradingDay);e.direction=p->PosiDirection;
            e.position_date=p->PositionDate;e.hedge_flag=p->HedgeFlag;e.position=p->Position;
            e.today_position=p->TodayPosition;e.yd_position=p->YdPosition;e.margin=p->UseMargin;
            e.position_profit=p->PositionProfit;e.commission=p->Commission;e.pre_close=p->OpenCost;}emit(ctx,e);
    }
};
#ifdef CTP_FACTORY_PRODUCTION_MODE
typedef CThostFtdcMdApi *(*CreateMd)(const char *,bool,bool,bool);
typedef CThostFtdcTraderApi *(*CreateTrader)(const char *,bool);
#else
typedef CThostFtdcMdApi *(*CreateMd)(const char *,bool,bool);
typedef CThostFtdcTraderApi *(*CreateTrader)(const char *);
#endif
typedef const char *(*GetVersion)();
struct Vendor {
    ctp_vendor_event_fn callback;void *callback_context;
    ctp_vendor_depth_fn depth_callback;bool full_depth;
    ctp_vendor_alloc_fn allocate;ctp_vendor_free_fn deallocate;
    void *md_module,*trader_module;CreateMd create_md;CreateTrader create_trader;
    GetVersion md_version,trader_version;
    CThostFtdcMdApi *md;CThostFtdcTraderApi *trader;
    MdSpi md_spi;TraderSpi trader_spi;
    char flow[1024],fronts[3][512],brokers[3][64],users[3][64],error[256];
    bool initialized[3];
    Vendor(ctp_vendor_event_fn cb,void *ctx,ctp_vendor_alloc_fn a,ctp_vendor_free_fn f)
        :callback(cb),callback_context(ctx),depth_callback(0),full_depth(false),
        allocate(a),deallocate(f),md_module(0),trader_module(0),
        create_md(0),create_trader(0),md_version(0),trader_version(0),md(0),trader(0),md_spi(this),trader_spi(this) {
        zero(flow,sizeof(flow));zero(fronts,sizeof(fronts));zero(brokers,sizeof(brokers));
        zero(users,sizeof(users));zero(error,sizeof(error));zero(initialized,sizeof(initialized));
    }
};
void emit(Vendor *v,const ctp_event &e) {v->callback(v->callback_context,&e);}
bool is_full_depth(const Vendor *v) { return v && v->full_depth && v->depth_callback; }
void emit_depth(Vendor *v,const ctp_depth_event &d) { if(v && v->depth_callback) v->depth_callback(v->callback_context,&d); }
int fail(Vendor *v,int code,const char *message) {if(v)copy(v->error,sizeof(v->error),message);return code;}
int result(Vendor *v,int code) {
    if(code)fail(v,code,"CTP rejected request synchronously (flow control or request validation)");return code;
}
void *load_utf8(const char *path) {
    // Keep this bounded buffer below the Windows stack guard page. The core
    // validates SDK paths; overly long paths fail conversion without truncation.
    wchar_t wide[1024];
    if(!path || !*path || !MultiByteToWideChar(65001,8,path,-1,wide,1024))return 0;
    return LoadLibraryExW(wide,0,0x00001100); // DLL_LOAD_DIR | DEFAULT_DIRS.
}
int ensure_api(Vendor *v,int source) {
    if(source==CTP_MD) {
        if(!v->md){
#ifdef CTP_FACTORY_PRODUCTION_MODE
            v->md=v->create_md(v->flow,false,false,true);
#else
            v->md=v->create_md(v->flow,false,false);
#endif
            if(v->md)v->md->RegisterSpi(&v->md_spi);}
        return v->md?0:fail(v,CTP_EXCEPTION,"CTP market-data factory returned null");
    }
    if(source==CTP_TRADER){
        if(!v->trader){
#ifdef CTP_FACTORY_PRODUCTION_MODE
            v->trader=v->create_trader(v->flow,true);
#else
            v->trader=v->create_trader(v->flow);
#endif
            if(v->trader)v->trader->RegisterSpi(&v->trader_spi);}
        return v->trader?0:fail(v,CTP_EXCEPTION,"CTP trader factory returned null");
    }
    return fail(v,CTP_INVALID,"invalid source");
}
void release_apis(Vendor *v) {
    if(v->md){v->md->RegisterSpi(0);v->md->Release();v->md=0;}
    if(v->trader){v->trader->RegisterSpi(0);v->trader->Release();v->trader=0;}
}
#define VENDOR_HANDLE Vendor *v=(Vendor*)handle;if(!v)return CTP_INVALID
#define COPY_REQ(dst,src) if(!request_text(dst,src))return fail(v,CTP_INVALID,"request field exceeds matching SDK capacity")
} // namespace

extern "C" {
void *ctp_vendor_create(const char *md_dll,const char *trader_dll,const char *flow,
    ctp_vendor_event_fn cb,void *ctx,ctp_vendor_alloc_fn alloc,ctp_vendor_free_fn freefn) {
    if(!cb||!alloc||!freefn||!flow||length(flow)>=1024)return 0;
    void *storage=alloc(sizeof(Vendor));if(!storage)return 0;
    Vendor *v=new(storage)Vendor(cb,ctx,alloc,freefn);copy(v->flow,sizeof(v->flow),flow);
    v->md_module=load_utf8(md_dll);v->trader_module=load_utf8(trader_dll);
    if(v->md_module && v->trader_module) {
#ifdef CTP_FACTORY_PRODUCTION_MODE
        v->create_md=(CreateMd)GetProcAddress(v->md_module,"?CreateFtdcMdApi@CThostFtdcMdApi@@SAPEAV1@PEBD_N1_N@Z");
        v->create_trader=(CreateTrader)GetProcAddress(v->trader_module,"?CreateFtdcTraderApi@CThostFtdcTraderApi@@SAPEAV1@PEBD_N@Z");
#else
        v->create_md=(CreateMd)GetProcAddress(v->md_module,"?CreateFtdcMdApi@CThostFtdcMdApi@@SAPEAV1@PEBD_N1@Z");
        v->create_trader=(CreateTrader)GetProcAddress(v->trader_module,"?CreateFtdcTraderApi@CThostFtdcTraderApi@@SAPEAV1@PEBD@Z");
#endif
        v->md_version=(GetVersion)GetProcAddress(v->md_module,"?GetApiVersion@CThostFtdcMdApi@@SAPEBDXZ");
        v->trader_version=(GetVersion)GetProcAddress(v->trader_module,"?GetApiVersion@CThostFtdcTraderApi@@SAPEBDXZ");
        if(v->create_md&&v->create_trader&&v->md_version&&v->trader_version)return v;
    }
    if(v->md_module)FreeLibrary(v->md_module);
    if(v->trader_module)FreeLibrary(v->trader_module);
    v->~Vendor();freefn(storage);return 0;
}
void ctp_vendor_destroy(void *handle) {
    Vendor *v=(Vendor*)handle;if(!v)return;release_apis(v);
    if(v->md_module)FreeLibrary(v->md_module);if(v->trader_module)FreeLibrary(v->trader_module);
    ctp_vendor_free_fn freefn=v->deallocate;v->~Vendor();freefn(v);
}
int ctp_vendor_probe(void *handle) {
    VENDOR_HANDLE;
    if(v->initialized[CTP_MD]||v->initialized[CTP_TRADER])
        return fail(v,CTP_NOT_READY,"offline probe requires uninitialized APIs");
    // Mini's Release dereferences worker objects which do not exist until
    // RegisterFront + Init. A closed loopback port exercises real lifecycle
    // without contacting a broker or attempting authentication.
    int code=ctp_vendor_connect(handle,CTP_MD,"tcp://127.0.0.1:1");
    if(!code)code=ctp_vendor_connect(handle,CTP_TRADER,"tcp://127.0.0.1:1");
    release_apis(v);
    zero(v->initialized,sizeof(v->initialized));
    zero(v->fronts,sizeof(v->fronts));
    return code;
}
int ctp_vendor_versions(void *handle,char *md,uint32_t mdcap,char *td,uint32_t tdcap) {
    VENDOR_HANDLE;
    if(!md||!td||!mdcap||!tdcap)return fail(v,CTP_INVALID,"invalid version buffers");
    copy(md,mdcap,v->md_version());copy(td,tdcap,v->trader_version());return 0;
}
int ctp_vendor_connect(void *handle,int source,const char *front) {
    VENDOR_HANDLE;
    if(source!=CTP_MD&&source!=CTP_TRADER)return fail(v,CTP_INVALID,"invalid source");
    if(v->initialized[source])return fail(v,CTP_INVALID,"source already initialized");
    COPY_REQ(v->fronts[source],front);if(!*front)return fail(v,CTP_INVALID,"empty front");
    int code=ensure_api(v,source);if(code)return code;
    if(source==CTP_MD){v->md->RegisterFront(v->fronts[source]);v->initialized[source]=true;
#ifdef CTP_MINI
        v->md->Init(false);
#else
        v->md->Init();
#endif
    }else{
        v->trader->SubscribePrivateTopic(THOST_TERT_QUICK);v->trader->SubscribePublicTopic(THOST_TERT_QUICK);
        v->trader->RegisterFront(v->fronts[source]);v->initialized[source]=true;
#ifdef CTP_MINI
        v->trader->Init(false);
#else
        v->trader->Init();
#endif
    }
    return 0;
}
int ctp_vendor_login(void *handle,int source,const char *broker,const char *user,const char *password,int req) {
    VENDOR_HANDLE;
    if(source!=CTP_MD&&source!=CTP_TRADER)return fail(v,CTP_INVALID,"invalid source");
    if(source==CTP_MD?!v->md:!v->trader)return fail(v,CTP_NOT_READY,"API is not initialized");
    CThostFtdcReqUserLoginField f;zero(&f,sizeof(f));
    COPY_REQ(f.BrokerID,broker);COPY_REQ(f.UserID,user);COPY_REQ(f.Password,password);
    COPY_REQ(v->brokers[source],broker);COPY_REQ(v->users[source],user);
    return result(v,source==CTP_MD?v->md->ReqUserLogin(&f,req):v->trader->ReqUserLogin(&f,req));
}
int ctp_vendor_authenticate(void *handle,const char *broker,const char *user,const char *app,const char *auth,int req) {
    VENDOR_HANDLE;
#ifdef CTP_ENABLE_AUTH
    if(!v->trader)return fail(v,CTP_NOT_READY,"trader API is not initialized");
    CThostFtdcReqAuthenticateField f;zero(&f,sizeof(f));
    COPY_REQ(f.BrokerID,broker);COPY_REQ(f.UserID,user);COPY_REQ(f.AppID,app);COPY_REQ(f.AuthCode,auth);
    return result(v,v->trader->ReqAuthenticate(&f,req));
#else
    (void)broker;(void)user;(void)app;(void)auth;(void)req;
    return fail(v,CTP_UNSUPPORTED,"authentication is not compiled for this SDK");
#endif
}
int ctp_vendor_settlement(void *handle,int req) {
    VENDOR_HANDLE;if(!v->trader)return fail(v,CTP_NOT_READY,"trader API is not initialized");
#ifdef CTP_MINI
    ctp_event e=event_for(CTP_SETTLEMENT,CTP_TRADER,req);
    e.reserved0=1;copy(e.message,sizeof(e.message),"CTP Mini has no settlement confirmation endpoint; local readiness only");
    emit(v,e);return 0;
#else
    CThostFtdcSettlementInfoConfirmField f;zero(&f,sizeof(f));
    COPY_REQ(f.BrokerID,v->brokers[CTP_TRADER]);COPY_REQ(f.InvestorID,v->users[CTP_TRADER]);
    return result(v,v->trader->ReqSettlementInfoConfirm(&f,req));
#endif
}
int ctp_vendor_subscribe(void *handle,const char *const *instruments,int count,int unsub) {
    VENDOR_HANDLE;
    if(!v->md)return fail(v,CTP_NOT_READY,"market-data API is not initialized");
    if(!instruments||count<1||count>10000)return fail(v,CTP_INVALID,"invalid subscription list");
    char **names=(char**)v->allocate(sizeof(char*)*(size_t)count);
    char *storage=(char*)v->allocate((size_t)count*64);
    if(!names||!storage){if(names)v->deallocate(names);if(storage)v->deallocate(storage);
        return fail(v,CTP_EXCEPTION,"subscription allocation failed");}
    bool valid=true;
    for(int i=0;i<count;++i){names[i]=storage+(size_t)i*64;
        if(!instruments[i]||!*instruments[i]||length(instruments[i])>=sizeof(TThostFtdcInstrumentIDType)||length(instruments[i])>=64){valid=false;break;}
        copy(names[i],64,instruments[i]);}
    int code=valid?(unsub?v->md->UnSubscribeMarketData(names,count):v->md->SubscribeMarketData(names,count)):CTP_INVALID;
    v->deallocate(storage);v->deallocate(names);
    if(!valid)return fail(v,CTP_INVALID,"instrument exceeds matching SDK capacity");
    return result(v,code);
}
int ctp_vendor_query(void *handle,int kind,const char *instrument,int req) {
    VENDOR_HANDLE;if(!v->trader)return fail(v,CTP_NOT_READY,"trader API is not initialized");
    if(!instrument)instrument="";
    if(kind==CTP_QUERY_INSTRUMENT){
        CThostFtdcQryInstrumentField f;zero(&f,sizeof(f));COPY_REQ(f.InstrumentID,instrument);
        return result(v,v->trader->ReqQryInstrument(&f,req));}
    if(kind==CTP_QUERY_ACCOUNT){
        CThostFtdcQryTradingAccountField f;zero(&f,sizeof(f));COPY_REQ(f.BrokerID,v->brokers[CTP_TRADER]);COPY_REQ(f.InvestorID,v->users[CTP_TRADER]);
        return result(v,v->trader->ReqQryTradingAccount(&f,req));}
    if(kind==CTP_QUERY_POSITION){
        CThostFtdcQryInvestorPositionField f;zero(&f,sizeof(f));COPY_REQ(f.BrokerID,v->brokers[CTP_TRADER]);COPY_REQ(f.InvestorID,v->users[CTP_TRADER]);COPY_REQ(f.InstrumentID,instrument);
        return result(v,v->trader->ReqQryInvestorPosition(&f,req));}
    if(kind==CTP_QUERY_ORDER){
        CThostFtdcQryOrderField f;zero(&f,sizeof(f));COPY_REQ(f.BrokerID,v->brokers[CTP_TRADER]);COPY_REQ(f.InvestorID,v->users[CTP_TRADER]);COPY_REQ(f.InstrumentID,instrument);
        return result(v,v->trader->ReqQryOrder(&f,req));}
    if(kind==CTP_QUERY_TRADE){
        CThostFtdcQryTradeField f;zero(&f,sizeof(f));COPY_REQ(f.BrokerID,v->brokers[CTP_TRADER]);COPY_REQ(f.InvestorID,v->users[CTP_TRADER]);COPY_REQ(f.InstrumentID,instrument);
        return result(v,v->trader->ReqQryTrade(&f,req));}
    return fail(v,CTP_INVALID,"unknown query kind");
}
int ctp_vendor_insert(void *handle,const ctp_order *order) {
    VENDOR_HANDLE;if(!v->trader||!order)return fail(v,CTP_NOT_READY,"trader API or order unavailable");
    CThostFtdcInputOrderField f;zero(&f,sizeof(f));
    COPY_REQ(f.BrokerID,v->brokers[CTP_TRADER]);COPY_REQ(f.InvestorID,v->users[CTP_TRADER]);
    COPY_REQ(f.UserID,v->users[CTP_TRADER]);COPY_REQ(f.InstrumentID,order->instrument);COPY_REQ(f.OrderRef,order->order_ref);
    COPY_REQ(f.ExchangeID,order->exchange);
    f.RequestID=order->request_id;f.OrderPriceType=THOST_FTDC_OPT_LimitPrice;f.Direction=(char)order->direction;
    f.CombOffsetFlag[0]=(char)order->offset;f.CombHedgeFlag[0]=THOST_FTDC_HF_Speculation;
    f.LimitPrice=order->price;f.VolumeTotalOriginal=order->volume;
    f.TimeCondition=order->time_condition?(char)order->time_condition:THOST_FTDC_TC_GFD;
    f.VolumeCondition=order->volume_condition?(char)order->volume_condition:THOST_FTDC_VC_AV;
    f.MinVolume=1;f.ContingentCondition=THOST_FTDC_CC_Immediately;f.ForceCloseReason=THOST_FTDC_FCC_NotForceClose;
    return result(v,v->trader->ReqOrderInsert(&f,order->request_id));
}
int ctp_vendor_cancel(void *handle,const ctp_cancel *order) {
    VENDOR_HANDLE;if(!v->trader||!order)return fail(v,CTP_NOT_READY,"trader API or cancel unavailable");
    CThostFtdcInputOrderActionField f;zero(&f,sizeof(f));
    COPY_REQ(f.BrokerID,v->brokers[CTP_TRADER]);COPY_REQ(f.InvestorID,v->users[CTP_TRADER]);
    COPY_REQ(f.UserID,v->users[CTP_TRADER]);COPY_REQ(f.InstrumentID,order->instrument);
    COPY_REQ(f.OrderRef,order->order_ref);COPY_REQ(f.ExchangeID,order->exchange);COPY_REQ(f.OrderSysID,order->order_sys_id);
    f.RequestID=order->request_id;f.OrderActionRef=order->action_ref;f.FrontID=order->front_id;
    f.SessionID=order->session_id;f.ActionFlag=THOST_FTDC_AF_Delete;
    return result(v,v->trader->ReqOrderAction(&f,order->request_id));
}
int ctp_vendor_last_error(void *handle,char *buffer,uint32_t capacity) {
    Vendor *v=(Vendor*)handle;
    const char *message=v?v->error:"MSVC vendor adapter creation failed: DLL load, x64 factory/version export, path or allocation";
    if(buffer && capacity)copy(buffer,capacity,message);return (int)length(message);
}
void ctp_vendor_set_depth_cb(void *handle,ctp_vendor_depth_fn depth_cb,int enable) {
    Vendor *v=(Vendor*)handle;
    if(!v) return;
    v->depth_callback=depth_cb;
    v->full_depth=(enable!=0);
}
} // extern C

