#ifndef LIBSTRATEGY_CTP_BRIDGE_H
#define LIBSTRATEGY_CTP_BRIDGE_H

#include <stdint.h>
#if defined(_WIN32)
# if defined(CTP_BRIDGE_BUILD)
#  define CTP_API __declspec(dllexport)
# else
#  define CTP_API __declspec(dllimport)
# endif
#else
# define CTP_API __attribute__((visibility("default")))
#endif
#ifdef __cplusplus
extern "C" {
#endif

/* ABI v1 uses the platform C calling convention, naturally aligned fixed-width
 * scalars and NUL-terminated byte strings. No SDK structs cross this boundary.
 * CTP's text encoding is preserved (typically GB18030 for StatusMsg/ErrorMsg).
 * Serialize public calls on each handle; in particular never destroy a handle
 * while another thread is using it. SDK callbacks are internally synchronized.
 */
enum { CTP_ABI_VERSION = 1, CTP_MD = 1, CTP_TRADER = 2 };
enum ctp_event_type {
    CTP_CONNECTED = 1, CTP_DISCONNECTED = 2, CTP_LOGIN = 3,
    CTP_SETTLEMENT = 4, CTP_SUBSCRIPTION = 5, CTP_DEPTH = 6,
    CTP_ORDER = 7, CTP_TRADE = 8, CTP_ERROR = 9, CTP_INSTRUMENT = 10,
    CTP_ACCOUNT = 11, CTP_POSITION = 12, CTP_HEARTBEAT = 13,
    CTP_ORDER_INSERT_RESPONSE = 14, CTP_ORDER_CANCEL_RESPONSE = 15,
    CTP_AUTHENTICATED = 16
};
enum ctp_query_type { CTP_QUERY_INSTRUMENT = 1, CTP_QUERY_ACCOUNT = 2,
    CTP_QUERY_POSITION = 3, CTP_QUERY_ORDER = 4, CTP_QUERY_TRADE = 5 };
enum ctp_result {
    CTP_OK = 0, CTP_INVALID = -1000, CTP_EXCEPTION = -1001,
    CTP_UNSUPPORTED = -1002, CTP_NOT_READY = -1003,
    CTP_QUEUE_FAILED = -1004, CTP_ABI_MISMATCH = -1005
};

typedef struct ctp_event {
    int32_t type, source, request_id, is_last, error_id, front_id, session_id;
    int32_t millisec, volume, bid_volume, ask_volume, volume_traded;
    int32_t volume_remaining, position, today_position, yd_position;
    int32_t volume_multiple, direction, offset, order_status, position_date;
    int32_t hedge_flag, reserved0, reserved1;
    double last_price, bid_price, ask_price, limit_price, trade_price;
    double turnover, open_interest, balance, available, margin, price_tick;
    double upper_limit, lower_limit, pre_close, commission, position_profit;
    char instrument[64], exchange[16], trading_day[16], update_time[16];
    char order_ref[32], order_sys_id[32], trade_id[32], message[256];
} ctp_event;
typedef struct ctp_depth_event {
    int32_t update_millisec;
    int32_t volume;
    int32_t bid_volume1;
    int32_t ask_volume1;
    int32_t bid_volume2;
    int32_t ask_volume2;
    int32_t bid_volume3;
    int32_t ask_volume3;
    int32_t bid_volume4;
    int32_t ask_volume4;
    int32_t bid_volume5;
    int32_t ask_volume5;
    int32_t reserved0;
    int32_t reserved1;
    double last_price;
    double pre_settlement_price;
    double pre_close_price;
    double pre_open_interest;
    double open_price;
    double highest_price;
    double lowest_price;
    double turnover;
    double open_interest;
    double close_price;
    double settlement_price;
    double upper_limit_price;
    double lower_limit_price;
    double pre_delta;
    double curr_delta;
    double average_price;
    double banding_upper_price;
    double banding_lower_price;
    double bid_price1;
    double ask_price1;
    double bid_price2;
    double ask_price2;
    double bid_price3;
    double ask_price3;
    double bid_price4;
    double ask_price4;
    double bid_price5;
    double ask_price5;
    char instrument[88];
    char exchange_id[16];
    char exchange_inst_id[88];
    char trading_day[16];
    char action_day[16];
    char update_time[16];
} ctp_depth_event;
/* reserved0: unsubscribe flag for subscriptions, OrderSubmitStatus for orders
 * (ASCII '4' = insertion rejected). reserved1: 1 for queried order/trade
 * snapshots, 0 for unsolicited order/trade notifications. For position rows,
 * pre_close carries aggregate SDK OpenCost; for depth it carries PreClosePrice. */

/* direction/offset/time_condition/volume_condition are CTP ASCII character
 * codes represented as int32_t (e.g. buy='0', open='0', GFD='3', AV='1').
 * A zero time/volume condition selects GFD / any-volume. */
typedef struct ctp_order {
    int32_t request_id, volume, direction, offset, time_condition;
    int32_t volume_condition, reserved0, reserved1;
    double price;
    char instrument[64], exchange[16], order_ref[32];
} ctp_order;
typedef struct ctp_cancel {
    int32_t request_id, front_id, session_id, action_ref;
    char instrument[64], exchange[16], order_ref[32], order_sys_id[32];
} ctp_cancel;

CTP_API uint32_t ctp_abi_version(void);
CTP_API uint32_t ctp_event_size(void);
CTP_API uint32_t ctp_order_size(void);
CTP_API uint32_t ctp_cancel_size(void);
CTP_API int32_t ctp_has_live_backend(void);
/* mock=1 is deterministic and never connects to a network. A build without
 * vendor libraries refuses mock=0 rather than silently falling back. */
CTP_API void *ctp_create(int32_t mock, const char *flow_path);
CTP_API void ctp_destroy(void *handle);
/* Windows adapter diagnostic: constructs/registers/initializes/releases SDK
 * APIs using only a local loopback endpoint. No external front or login. */
CTP_API int32_t ctp_sdk_probe(void *handle);
CTP_API int32_t ctp_sdk_versions(void *handle,char *md,uint32_t md_size,char *trader,uint32_t trader_size);
CTP_API int32_t ctp_connect(void *handle, int32_t source, const char *front);
CTP_API int32_t ctp_login(void *handle, int32_t source, const char *broker,
    const char *user, const char *password, int32_t request_id);
CTP_API int32_t ctp_authenticate(void *handle, const char *broker,
    const char *user, const char *app_id, const char *auth_code, int32_t request_id);
CTP_API int32_t ctp_settlement_confirm(void *handle, int32_t request_id);
CTP_API int32_t ctp_subscribe(void *handle, const char *const *instruments,
    int32_t count, int32_t unsubscribe);
CTP_API int32_t ctp_query(void *handle, int32_t kind, const char *instrument,
    int32_t request_id);
CTP_API int32_t ctp_order_insert(void *handle, const ctp_order *order, uint32_t size);
CTP_API int32_t ctp_order_cancel(void *handle, const ctp_cancel *order, uint32_t size);
/* Returns 1 for one copied event, 0 for an empty queue, or a negative error.
 * Poll with timeout_ms=0 from Julia's event loop. CTP threads only copy into an
 * unbounded synchronized queue; they never enter the Julia runtime. Allocation
 * failure becomes a sticky fatal CTP_QUEUE_FAILED result, never silent loss. */
CTP_API int32_t ctp_poll(void *handle, ctp_event *event, uint32_t size, int32_t timeout_ms);
/* Error text is thread-local and describes the last failed public call.
 * Returns full text length, copies at most capacity-1 bytes, always terminates. */
CTP_API int32_t ctp_last_error(void *handle, char *buffer, uint32_t capacity);
CTP_API int32_t ctp_mock_push(void *handle, const ctp_event *event, uint32_t size);
CTP_API uint32_t ctp_depth_event_size(void);
CTP_API int32_t ctp_set_full_depth(void *handle, int32_t enable);
CTP_API int32_t ctp_poll_depth(void *handle, ctp_depth_event *event, uint32_t size, int32_t timeout_ms);
CTP_API int32_t ctp_mock_push_depth(void *handle, const ctp_depth_event *event, uint32_t size);

#ifdef __cplusplus
}
static_assert(sizeof(ctp_event) == 688, "ctp_event ABI mismatch");
static_assert(sizeof(ctp_depth_event) == 520, "ctp_depth_event ABI mismatch");
static_assert(sizeof(ctp_order) == 152, "ctp_order ABI mismatch");
static_assert(sizeof(ctp_cancel) == 160, "ctp_cancel ABI mismatch");
#endif
#endif
