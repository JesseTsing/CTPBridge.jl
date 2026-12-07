#include "ctp_bridge.h"
#include <cstdio>
int main() {
    std::puts("creating vendor adapter"); std::fflush(stdout);
    void *h=ctp_create(0,"flow/sdk-probe/");
    if(!h) {char e[1024]{};ctp_last_error(nullptr,e,sizeof(e));std::puts(e);return 1;}
    char md[256]{},td[256]{};
    int code=ctp_sdk_versions(h,md,sizeof(md),td,sizeof(td));
    std::printf("versions result=%d MD=%s trader=%s\n",code,md,td);std::fflush(stdout);
    std::puts("probing actual factories, SPI registration, loopback Init and release");std::fflush(stdout);
    code=ctp_sdk_probe(h);
    std::printf("probe result=%d\n",code);std::fflush(stdout);
    ctp_destroy(h);
    std::puts("destroyed adapter");
    return code?1:0;
}
