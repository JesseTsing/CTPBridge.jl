#include "ctp_bridge.h"
#include <atomic>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <limits>
#include <thread>

#define CHECK(condition) do { if(!(condition)) { std::cerr << "check failed: " #condition " at line " << __LINE__ << '\n'; std::exit(1); } } while(false)
static ctp_event pop(void *h, int type, int source) {
    ctp_event e{};
    CHECK(ctp_poll(h,&e,sizeof(e),0)==1);
    CHECK(e.type==type); CHECK(e.source==source);
    return e;
}
int main() {
    CHECK(ctp_abi_version()==1); CHECK(ctp_event_size()==688);
    CHECK(ctp_order_size()==152); CHECK(ctp_cancel_size()==160);
    CHECK(ctp_create(2,"")==nullptr);
    if(!ctp_has_live_backend()) CHECK(ctp_create(0,"")==nullptr);
    CHECK(ctp_login(nullptr,CTP_MD,"b","u","p",1)==CTP_INVALID);
    void *h=ctp_create(1,""); CHECK(h!=nullptr);
    ctp_event e{};
    CHECK(ctp_poll(h,&e,sizeof(e),0)==0);
    CHECK(ctp_poll(h,&e,1,0)==CTP_ABI_MISMATCH);
    CHECK(ctp_poll(h,nullptr,sizeof(e),0)==CTP_INVALID);
    CHECK(ctp_poll(h,&e,sizeof(e),-1)==CTP_INVALID);
    CHECK(ctp_login(h,CTP_MD,"b","u","p",1)==CTP_NOT_READY);
    CHECK(ctp_settlement_confirm(h,1)==CTP_NOT_READY);
    CHECK(ctp_connect(h,99,"mock://front")==CTP_INVALID);
    CHECK(ctp_connect(h,CTP_MD,"mock://md")==0);
    pop(h,CTP_CONNECTED,CTP_MD);
    CHECK(ctp_connect(h,CTP_MD,"mock://md")==CTP_INVALID);
    CHECK(ctp_connect(h,CTP_TRADER,"mock://trader")==0);
    pop(h,CTP_CONNECTED,CTP_TRADER);
    CHECK(ctp_authenticate(h,"b","u","app","code",1)==0);
    CHECK(pop(h,CTP_AUTHENTICATED,CTP_TRADER).request_id==1);
    CHECK(ctp_login(h,CTP_MD,"b","u","p",2)==0);
    CHECK(pop(h,CTP_LOGIN,CTP_MD).request_id==2);
    CHECK(ctp_login(h,CTP_TRADER,"b","u","p",3)==0);
    CHECK(pop(h,CTP_LOGIN,CTP_TRADER).session_id==1);
    const char *instruments[]={"rb0001","cu0001"};
    CHECK(ctp_subscribe(h,instruments,2,0)==0);
    CHECK(pop(h,CTP_SUBSCRIPTION,CTP_MD).is_last==0);
    CHECK(pop(h,CTP_SUBSCRIPTION,CTP_MD).is_last==1);
    CHECK(ctp_subscribe(h,instruments,2,1)==0);
    CHECK(pop(h,CTP_SUBSCRIPTION,CTP_MD).reserved0==1);
    pop(h,CTP_SUBSCRIPTION,CTP_MD);
    ctp_order order{}; order.request_id=4; order.price=3500; order.volume=2;
    order.direction='0'; order.offset='0';
    std::strcpy(order.instrument,"rb0001"); std::strcpy(order.order_ref,"1");
    CHECK(ctp_order_insert(h,&order,sizeof(order))==CTP_NOT_READY);
    CHECK(ctp_settlement_confirm(h,4)==0);
    e=pop(h,CTP_SETTLEMENT,CTP_TRADER);
    CHECK(e.request_id==4); CHECK(e.is_last==1); CHECK(e.error_id==0);
#ifdef CTP_MINI
    CHECK(e.reserved0==1);
    CHECK(std::strstr(e.message,"no settlement confirmation endpoint")!=nullptr);
#else
    CHECK(e.reserved0==0); CHECK(e.message[0]=='\0');
#endif
    order.price=std::numeric_limits<double>::max();
    CHECK(ctp_order_insert(h,&order,sizeof(order))==CTP_INVALID);
    order.price=3500;
    CHECK(ctp_order_insert(h,&order,sizeof(order))==0);
    e=pop(h,CTP_ORDER,CTP_TRADER);
    CHECK(e.volume_remaining==2); CHECK(e.order_status=='3'); CHECK(e.limit_price==3500);
    CHECK(ctp_order_insert(h,&order,sizeof(order))==CTP_INVALID);
    order.volume=0; CHECK(ctp_order_insert(h,&order,sizeof(order))==CTP_INVALID);
    order.volume=1; std::memset(order.instrument,'x',sizeof(order.instrument));
    CHECK(ctp_order_insert(h,&order,sizeof(order))==CTP_INVALID);
    ctp_cancel cancel{}; cancel.request_id=5; cancel.front_id=cancel.session_id=1;
    std::strcpy(cancel.instrument,"rb0001"); std::strcpy(cancel.order_ref,"1");
    CHECK(ctp_order_cancel(h,&cancel,sizeof(cancel))==0);
    CHECK(pop(h,CTP_ORDER,CTP_TRADER).order_status=='5');
    CHECK(ctp_order_cancel(h,&cancel,sizeof(cancel))==CTP_INVALID);
    CHECK(ctp_query(h,CTP_QUERY_POSITION,"",6)==0);
    e=pop(h,CTP_POSITION,CTP_TRADER); CHECK(e.is_last==1); CHECK(e.request_id==6);
    CHECK(ctp_query(h,CTP_QUERY_ORDER,"",7)==0);
    e=pop(h,CTP_ORDER,CTP_TRADER); CHECK(e.reserved1==1); CHECK(e.request_id==7);
    CHECK(ctp_query(h,CTP_QUERY_TRADE,"",8)==0);
    e=pop(h,CTP_TRADE,CTP_TRADER); CHECK(e.reserved1==1); CHECK(e.request_id==8);
    char text[6]; CHECK(ctp_last_error(h,text,sizeof(text))>0); CHECK(text[5]=='\0');
    // Public calls on a handle are serialized; mock_push models the internal
    // callback path so it can exercise queue copy/ordering on a producer thread.
    constexpr int count=10000;
    std::atomic<bool> good{true};
    std::thread producer([&] {
        for(int i=0;i<count;++i) {
            ctp_event v{}; v.type=CTP_TRADE; v.source=CTP_TRADER; v.volume=i;
            if(ctp_mock_push(h,&v,sizeof(v))!=0) good=false;
        }
    });
    for(int i=0;i<count;++i) {
        CHECK(ctp_poll(h,&e,sizeof(e),10000)==1); CHECK(e.type==CTP_TRADE); CHECK(e.volume==i);
    }
    producer.join(); CHECK(good); CHECK(ctp_poll(h,&e,sizeof(e),1)==0);
    CHECK(ctp_depth_event_size()==520);
    CHECK(ctp_set_full_depth(h,1)==0);
    ctp_depth_event de{}; de.update_millisec=500; de.volume=123; de.ask_volume5=45;
    de.last_price=3500.0; de.open_price=3490.0; de.pre_settlement_price=3480.0;
    de.average_price=3495.5; de.bid_price5=3495.0; de.bid_price1=3499.0; de.ask_price1=3501.0;
    de.bid_volume1=10; de.ask_volume1=12;
    std::strcpy(de.instrument,"rb2701"); std::strcpy(de.action_day,"20261207");
    std::strcpy(de.exchange_inst_id,"rb2701_ex");
    CHECK(ctp_mock_push_depth(h,&de,sizeof(de))==0);
    ctp_depth_event de_out{};
    CHECK(ctp_poll_depth(h,&de_out,sizeof(de_out),100)==1);
    CHECK(de_out.open_price==3490.0); CHECK(de_out.pre_settlement_price==3480.0);
    CHECK(de_out.average_price==3495.5); CHECK(de_out.bid_price5==3495.0);
    CHECK(de_out.ask_volume5==45);
    CHECK(std::strcmp(de_out.action_day,"20261207")==0);
    CHECK(std::strcmp(de_out.exchange_inst_id,"rb2701_ex")==0);
    CHECK(ctp_poll_depth(h,&de_out,sizeof(de_out),1)==0);
    ctp_destroy(h); ctp_destroy(nullptr);
    std::cout << "CTP bridge ABI, lifecycle, requests, validation and 10000-event queue checks passed\n";
}
