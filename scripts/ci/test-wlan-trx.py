#!/usr/bin/env python3
"""Exercise the actual WLAN statistics code with userspace hardware stubs."""
from pathlib import Path
import os
import re
import subprocess
import sys
import tempfile


def main(tree):
    wlan = Path(tree) / "drivers/misc/mediatek/connectivity/wlan/core/gen4m"
    stats = (wlan / "mgmt/stats.c").read_text()
    header = (wlan / "include/mgmt/stats.h").read_text()
    vendor = (wlan / "os/linux/gl_vendor.c").read_text()
    types = header[header.index("enum ENUM_STATS_TX_TLV_TAG_ID_T"):header.index("/*******************************************************************************", header.index("struct STATS_TLV_HDLR_T"))]
    handlers = ["statsTxQueueHdlr", "statsTxTlvBss0Hdlr", "statsTxTimeHdlr", "statsRxReorderDropHdlr", "statsCgsB0IdleSlotHdlr", "statsCgsAirLatHdlr"]
    prototypes = "\n".join("int " + name + "(struct GLUE_INFO *, struct STATS_TRX_TLV_T *, uint32_t);" for name in handlers)
    prototypes += "\n" + "\n".join(re.findall(r"uint32_t stats\w+\(void\);", header))
    tables = stats[stats.index("static struct STATS_TLV_HDLR_T apfnTxTbl"):stats.index("/*******************************************************************************", stats.index("static struct STATS_TLV_HDLR_T apfnTxTbl"))]
    impl = stats[stats.index("uint32_t\nstatsGetTlvU2Len"):stats.index("#endif /* CFG_SUPPORT_STATISTICS */")]
    vendor_impl = vendor[vendor.index("int mtk_cfg80211_vendor_get_trx_stats("):vendor.index("#endif /* KERNEL_VERSION(3, 16, 0) <= LINUX_VERSION_CODE */", vendor.index("int mtk_cfg80211_vendor_get_trx_stats("))]
    stubs = r'''
#include <assert.h>
#include <errno.h>
#include <stdint.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#define TX_TIME_CAT_NUM 5
#define AIR_LAT_LVL_NUM 4
#define AIR_LAT_CAT_NUM 5
#define CFG_SUPPORT_TX_LATENCY_STATS 1
#define TRUE 1
#define FALSE 0
#define WLAN_STATUS_SUCCESS 0
#define MEDIA_STATE_CONNECTED 1
#define AIS_DEFAULT_INDEX 0
#define HIF_TX_MSDU_TOKEN_NUM 128
#define RX_REORDER_BEHIND_DROP_COUNT 0
#define STATS_LLS_TAG_PPDU_LATENCY 1
#define PLE_HIF_PG_INFO 0x8114
#define VIR_MEM_TYPE 0
#define WIFI_ATTRIBUTE_STATS_TX 1
#define WIFI_ATTRIBUTE_STATS_RX 2
#define WIFI_ATTRIBUTE_STATS_CGS 3
#define unlikely(x) (x)
#define max(a,b) ((a)>(b)?(a):(b))
#define DBGLOG(...) do {} while (0)
#define kalMemZero memset_zero
#define memset_zero(p,n) memset(p,0,n)
#define kalMemCopy memcpy
#define GLUE_GET_REF_CNT(x) (x)
#define RX_GET_CNT(p,n) (*(p))
struct GLUE_INFO;
struct REG { uint32_t u4Addr, u4Mask, u4Shift; };
struct PLE_TOP_CR { struct REG rHifPgInfo, rHifPgInfoHifSrcCnt, rHifPgInfoHifRsvCnt; };
struct BUS_INFO { struct PLE_TOP_CR *prPleTopCr; };
struct CHIP { struct BUS_INFO *bus_info; };
struct WIFI_LINK_QUALITY_INFO { uint64_t u8TxRetryCount, u8TxRtsFailCount, u8TxAckFailCount, u8IdleSlotCount; };
struct TX_LATENCY_STATS { uint32_t au4ConnsysLatency[5], au4FailConnsysLatency[5]; };
struct ADAPTER { struct CHIP *chip_info; struct WIFI_LINK_QUALITY_INFO rLinkQualityInfo; uint64_t rRxCtrl; struct {struct TX_LATENCY_STATS rCounting;} rMsduReportStats; };
struct GLUE_INFO { struct ADAPTER *prAdapter; unsigned u4ReadyFlag; struct {struct {uint32_t u4UsedCnt;} rTokenInfo;} rHifInfo; };
struct CMD_ACCESS_REG { uint32_t u4Address, u4Data; };
struct PARAM_GET_LINK_QUALITY_INFO { unsigned char ucBssIdx; struct WIFI_LINK_QUALITY_INFO *prLinkQualityInfo; };
struct CMD_GET_STATS_LLS { uint32_t u4Tag; };
struct EVENT_STATS_LLS_TX_LATENCY { uint32_t arLatencyLevel[4], arLatencyMpduCntPerLevel[5]; };
enum { wlanoidQueryMcrRead, wlanoidGetLinkQualityInfo, wlanQueryLinkStats };
static int mcr_fail, alloc_fail, skb_fail, nla_fail, nla_calls;
static int buffers, skbs, replies, reads, connected = 1;
static uint32_t expected_addr = PLE_HIF_PG_INFO;
static uint32_t expected_used = 0x123, expected_reserved = 0x456;
static uint32_t register_value = 0x01230456;
static uint32_t kalIoctl(struct GLUE_INFO *g, int oid, void *p, unsigned len, int a, int b, int c, uint32_t *out) {
    if (oid == wlanoidQueryMcrRead) {
        struct CMD_ACCESS_REG *r = p;
        ++reads;
        assert(r->u4Address == expected_addr);
        if (mcr_fail) return 1;
        r->u4Data = register_value;
    } else if (oid == wlanoidGetLinkQualityInfo) {
        struct PARAM_GET_LINK_QUALITY_INFO *q = p;
        *q->prLinkQualityInfo = (struct WIFI_LINK_QUALITY_INFO){11,22,33,44};
    } else {
        struct EVENT_STATS_LLS_TX_LATENCY *q = p;
        memset(q,0,sizeof(*q));
        q->arLatencyLevel[0] = 55;
        *out = sizeof(*q);
    }
    return 0;
}
static int kalGetMediaStateIndicated(struct GLUE_INFO *g, int n) { return connected; }
static void *kalMemAlloc(unsigned n, int t) { if (alloc_fail) return NULL; ++buffers; return malloc(n); }
static void kalMemFree(void *p, unsigned n, int t) { --buffers; free(p); }
struct wiphy { struct GLUE_INFO *glue; };
struct wireless_dev { int iftype; };
struct sk_buff { unsigned cap,len; unsigned char data[512]; };
#define WIPHY_PRIV(w,g) ((g)=(w)->glue)
static unsigned nla_total_size(unsigned n) { return (n+4+3)&~3; }
static struct sk_buff *cfg80211_vendor_cmd_alloc_reply_skb(struct wiphy *w,unsigned n) {
    if (skb_fail) return NULL;
    struct sk_buff *s = calloc(1,sizeof(*s)); s->cap=n; ++skbs; return s;
}
static void kfree_skb(struct sk_buff *s) { if (s) { --skbs; free(s); } }
static int nla_put(struct sk_buff *s, unsigned type,unsigned n,void *p) {
    ++nla_calls;
    if (nla_calls==nla_fail || s->len+nla_total_size(n)>s->cap) return -1;
    uint16_t hdr[2] = {n+4,type};
    memcpy(s->data+s->len,hdr,4); memcpy(s->data+s->len+4,p,n);
    s->len+=nla_total_size(n); return 0;
}
static void verify_reply(struct sk_buff *s);
static int cfg80211_vendor_cmd_reply(struct sk_buff *s) { verify_reply(s); ++replies; kfree_skb(s); return 0; }
'''
    checks = r'''
static void verify_reply(struct sk_buff *s) {
    unsigned pos=0;
    for(unsigned type=1;type<=3;type++) {
        uint16_t h[2]; memcpy(h,s->data+pos,4);
        assert(h[1]==type);
        unsigned n=h[0]-4, cursor=0;
        unsigned count = type==1?3:type==2?1:2;
        unsigned lengths[3] = {0};
        if(type==1) { lengths[0]=statsTxGetQueuetLen();lengths[1]=statsTxGetPerBssLen();lengths[2]=statsTxGetTimeLen(); }
        if(type==2) lengths[0]=statsGetTlvU8Len();
        if(type==3) {lengths[0]=statsGetTlvU8Len();lengths[1]=statsCgsGetAirLatLen();}
        for(unsigned tag=0;tag<count;tag++) {
            struct STATS_TRX_TLV_T *t=(void*)(s->data+pos+4+cursor);
            uint32_t words[2];memcpy(words,t,8);
            assert(words[0]==tag && words[1]==lengths[tag]);
            if(type==1 && tag==0) {
                struct STATS_TX_QUEUE_STAT_T q; memcpy(&q,(char*)t+8,sizeof(q));
                assert(q.u4MsduTokenUsed==7 && q.u4MsduTokenRsvd==121);
                assert(q.u4PleHifUsed==expected_used && q.u4PleHifRsvd==expected_reserved);
            }
            if(type==1 && tag==1) {
                struct STATS_TX_PER_BSS_STAT_T q;memcpy(&q,(char*)t+8,sizeof(q));
                assert(q.u8Retry==(connected?11:0) && q.u8RtsFail==(connected?22:0) && q.u8AckFail==(connected?33:0));
            }
            if(type==2) { uint64_t v;memcpy(&v,(char*)t+8,8);assert(v==77); }
            if(type==3 && tag==0) {uint64_t v;memcpy(&v,(char*)t+8,8);assert(v==88);}
            cursor+=lengths[tag];
        }
        assert(cursor==n);pos+=nla_total_size(n);
    }
    assert(pos==s->len && pos==s->cap);
}
static void reset_faults(void) {mcr_fail=alloc_fail=skb_fail=nla_fail=nla_calls=0;}
static void expect(struct wiphy *w,struct wireless_dev *v,int want) {
    int before=replies;
    assert(mtk_cfg80211_vendor_get_trx_stats(w,v,NULL,0)==want);
    assert(buffers==0 && skbs==0);
    assert(replies==before+(want==0));
}
int main(void) {
    struct PLE_TOP_CR regs={{.u4Addr=0x18000114},{.u4Mask=0xff00,.u4Shift=8},{.u4Mask=0xff,.u4Shift=0}};
    struct BUS_INFO bus={0};struct CHIP chip={&bus};
    struct ADAPTER adapter={.chip_info=&chip,.rLinkQualityInfo={.u8IdleSlotCount=88},.rRxCtrl=77};
    struct GLUE_INFO glue={.prAdapter=&adapter,.u4ReadyFlag=1,.rHifInfo.rTokenInfo.u4UsedCnt=7};
    struct wiphy w={&glue};struct wireless_dev v={0};
    expect(NULL,&v,-EINVAL);expect(&w,NULL,-EINVAL);
    w.glue=NULL;expect(&w,&v,-EFAULT);w.glue=&glue;
    glue.prAdapter=NULL;expect(&w,&v,-ENODEV);glue.prAdapter=&adapter;
    glue.u4ReadyFlag=0;expect(&w,&v,-ENODEV);glue.u4ReadyFlag=1;
    adapter.chip_info=NULL;expect(&w,&v,-ENODEV);adapter.chip_info=&chip;
    chip.bus_info=NULL;expect(&w,&v,-ENODEV);chip.bus_info=&bus;
#if defined(SOC2_1X1) || defined(SOC2_2X2)
    for(int i=0;i<32;i++) {reset_faults();expect(&w,&v,0);}
    reset_faults();mcr_fail=1;expect(&w,&v,-EIO);
#else
    expect(&w,&v,-EOPNOTSUPP);assert(reads==0);
#endif
    reset_faults();bus.prPleTopCr=&regs;expected_addr=0x18000114;
    expected_used=0x12;expected_reserved=0x34;register_value=0x1234;
    expect(&w,&v,0);reset_faults();connected=0;expect(&w,&v,0);connected=1;
    reset_faults();mcr_fail=1;expect(&w,&v,-EIO);
    reset_faults();alloc_fail=1;expect(&w,&v,-ENOMEM);
    reset_faults();skb_fail=1;expect(&w,&v,-ENOMEM);
    for(int i=1;i<=3;i++) {reset_faults();nla_fail=i;expect(&w,&v,-EMSGSIZE);}
    assert(buffers==0 && skbs==0);
    return 0;
}
'''
    with tempfile.TemporaryDirectory() as temp:
        src = Path(temp) / "trx.c"
        src.write_text(stubs + types + prototypes + "\n" + tables + impl + vendor_impl + checks)
        for chip in [None, "SOC2_1X1", "SOC2_2X2"]:
            for lls in [0, 1]:
                binary = Path(temp) / ("trx-%s-%d" % (chip,lls))
                in_ci = os.environ.get("GITHUB_ACTIONS") == "true"
                args = ["gcc" if in_ci else "clang", "-std=gnu99", "-Werror", "-O1", "-DCFG_SUPPORT_LLS=%d"%lls]
                if chip:
                    args += ["-D" + chip]
                if in_ci:
                    args += ["-fsanitize=address,undefined", "-fno-sanitize-recover=all"]
                subprocess.run(args + [str(src),"-o",str(binary)],check=True)
                subprocess.run([str(binary)],check=True)
                print("WLAN TRX regression passed: chip=%s, LLS=%s"%(chip,lls))


if __name__ == "__main__":
    main(sys.argv[1])
