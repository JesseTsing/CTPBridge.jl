#include "ctp_bridge.h"
#include <stddef.h>
typedef char event_size_check[(sizeof(ctp_event)==688) ? 1 : -1];
typedef char order_size_check[(sizeof(ctp_order)==152) ? 1 : -1];
typedef char cancel_size_check[(sizeof(ctp_cancel)==160) ? 1 : -1];
typedef char double_offset_check[(offsetof(ctp_event,last_price)==96) ? 1 : -1];
typedef char text_offset_check[(offsetof(ctp_event,instrument)==224) ? 1 : -1];
