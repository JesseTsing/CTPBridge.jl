#ifndef LIBSTRATEGY_CTP_VENDOR_H
#define LIBSTRATEGY_CTP_VENDOR_H
#include <stddef.h>
#include "ctp_bridge.h"
#ifdef __cplusplus
extern "C" {
#endif
/* C boundary between MSVC-built vendor virtual calls and a possibly MinGW-built
 * queue/runtime. Only POD values, opaque handles and C function pointers cross. */
typedef void (*ctp_vendor_event_fn)(void *, const ctp_event *);
typedef void (*ctp_vendor_depth_fn)(void *, const ctp_depth_event *);
typedef void *(*ctp_vendor_alloc_fn)(size_t);
typedef void (*ctp_vendor_free_fn)(void *);
void *ctp_vendor_create(const char *md_dll, const char *trader_dll,
    const char *flow_path, ctp_vendor_event_fn event, void *context,
    ctp_vendor_alloc_fn allocate, ctp_vendor_free_fn deallocate);
void ctp_vendor_destroy(void *handle);
/* Probe initializes fresh API instances with a loopback-only front, then
 * releases them. Mini 1.5.8 cannot safely Release an API before Init. No
 * credentials or external front are used; the context is reset for later use. */
int ctp_vendor_probe(void *handle);
int ctp_vendor_versions(void *handle, char *md, uint32_t md_capacity,
    char *trader, uint32_t trader_capacity);
int ctp_vendor_connect(void *handle, int source, const char *front);
int ctp_vendor_login(void *handle, int source, const char *broker,
    const char *user, const char *password, int request_id);
int ctp_vendor_authenticate(void *handle, const char *broker, const char *user,
    const char *app_id, const char *auth_code, int request_id);
int ctp_vendor_settlement(void *handle, int request_id);
int ctp_vendor_subscribe(void *handle, const char *const *instruments,
    int count, int unsubscribe);
int ctp_vendor_query(void *handle, int kind, const char *instrument, int request_id);
int ctp_vendor_insert(void *handle, const ctp_order *order);
int ctp_vendor_cancel(void *handle, const ctp_cancel *order);
int ctp_vendor_last_error(void *handle, char *buffer, uint32_t capacity);
void ctp_vendor_set_depth_cb(void *handle, ctp_vendor_depth_fn depth_cb, int enable);
#ifdef __cplusplus
}
#endif
#endif

