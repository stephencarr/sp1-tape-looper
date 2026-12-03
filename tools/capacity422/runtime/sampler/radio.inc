/* The existing CYBT firmware exposes the application GATT characteristic in
 * role 4. Bring up only that role, using the upstream SPU2 UART handshake. */
#include "ownership.h"

static const struct device *const sampler_radio=DEVICE_DT_GET(DT_NODELABEL(uart0));
static uint8_t radio_dma[2][256] __aligned(4);
static bool dma_claimed[2],radio_started;
static uint32_t radio_at,radio_last_select,radio_cookie;
static atomic_t radio_fault,radio_status;
K_MSGQ_DEFINE(radio_requests,24,3,1);

static void radio_byte(uint8_t b)
{
    static uint8_t header[5],payload[40];
    static unsigned used,remaining,offset,op;
    if (remaining) {
        if(offset<sizeof(payload)) payload[offset]=b;
        offset++;
        if (--remaining) return;
        if (op==0x7e30 && offset==24) k_msgq_put(&radio_requests,payload,K_NO_WAIT);
        if (op==0x7e00 && offset==40 && sys_get_le32(payload)==0x31555053 &&
            sys_get_le32(payload+4)==2 && sys_get_le32(payload+8)==1) {
            if (sys_get_le32(payload+20) || sys_get_le32(payload+24)) atomic_set(&radio_fault,1);
            else atomic_set(&radio_status,sys_get_le32(payload+12)==4 &&
                            sys_get_le32(payload+16)==radio_cookie ? 2 : 1);
        }
        return;
    }
    if (!used && b!=0x19) return;
    header[used++]=b;
    if (used==5) {
        used=0; op=sys_get_le16(header+1); remaining=sys_get_le16(header+3); offset=0;
        if (remaining>4096) remaining=0;
    }
}

static void radio_rx(const struct device *dev,struct uart_event *ev,void *unused)
{
    switch(ev->type){
    case UART_RX_RDY:
        for(size_t i=0;i<ev->data.rx.len;i++) radio_byte(ev->data.rx.buf[ev->data.rx.offset+i]);
        break;
    case UART_RX_BUF_REQUEST:
        for(unsigned i=0;i<2;i++) if (!dma_claimed[i]) {
            dma_claimed[i]=true;
            if (uart_rx_buf_rsp(dev,radio_dma[i],256)<0) atomic_set(&radio_fault,1);
            break;
        }
        break;
    case UART_RX_BUF_RELEASED:
        for(unsigned i=0;i<2;i++) if(ev->data.rx_buf.buf==radio_dma[i]) dma_claimed[i]=false;
        break;
    case UART_RX_STOPPED: case UART_RX_DISABLED: atomic_set(&radio_fault,1); break;
    default: break;
    }
}

static void radio_frame(unsigned op,const uint8_t *data,unsigned n)
{
    uint8_t hdr[]={0x19,op,op>>8,n,n>>8};
    for(unsigned i=0;i<5;i++) uart_poll_out(sampler_radio,hdr[i]);
    for(unsigned i=0;i<n;i++) uart_poll_out(sampler_radio,data[i]);
}

static void sampler_radio_off(void)
{
    if (!radio_started) return;
    radio_started=false;
    uart_rx_disable(sampler_radio);
    NRF_P0->OUTCLR=1u<<10; NRF_P1->OUTCLR=2;
}

static void sampler_radio_start(void)
{
    if (NRF_UARTE0->ENABLE || NRF_P1->PIN_CNF[5]!=2 || (NRF_P1->OUT&32)) return;
    if (((NRF_P0->PIN_CNF[10]|NRF_P1->PIN_CNF[1])&1) &&
        !source_retained_safe(NRF_P0->PIN_CNF[10],NRF_P1->PIN_CNF[1],
                              NRF_P0->OUT&1024,NRF_P1->OUT&2)) return;
    NRF_P0->OUTCLR=1u<<10; NRF_P0->PIN_CNF[10]=1;
    NRF_UARTE0->PSEL.RTS=0xffffffffu;
    if (device_init(sampler_radio)<0 || !device_is_ready(sampler_radio) ||
        NRF_UARTE0->PSEL.RTS!=0xffffffffu || (NRF_UARTE0->CONFIG&1) ||
        uart_callback_set(sampler_radio,radio_rx,NULL)<0) return;
    /* The unified radio uses a fresh cookie to reject stale role reports. */
    if (NRF_RNG->INTENSET || NRF_RNG->SHORTS) return;
    uint32_t old_config=NRF_RNG->CONFIG;
    NRF_RNG->CONFIG=1; NRF_RNG->EVENTS_VALRDY=0; NRF_RNG->TASKS_START=1;
    uint32_t deadline=k_uptime_get_32()+250;
    for(unsigned i=0;i<4;i++){
        while(!NRF_RNG->EVENTS_VALRDY && (int32_t)(deadline-k_uptime_get_32())>0) k_msleep(1);
        if (!NRF_RNG->EVENTS_VALRDY) break;
        radio_cookie=(radio_cookie<<8)|NRF_RNG->VALUE;
        NRF_RNG->EVENTS_VALRDY=0;
    }
    NRF_RNG->TASKS_STOP=1; NRF_RNG->CONFIG=old_config;
    if (!radio_cookie || radio_cookie>0xffff0000u) return;
    dma_claimed[0]=true;
    NRF_P1->OUTSET=2; NRF_P1->PIN_CNF[1]=1;
    if (uart_rx_enable(sampler_radio,radio_dma[0],256,2000)<0) { NRF_P1->OUTCLR=2; return; }
    radio_started=true; radio_at=k_uptime_get_32();
}

static void sampler_radio_service(void)
{
    if (!radio_started) return;
    uint32_t now=k_uptime_get_32(),age=now-radio_at;
    int status=atomic_get(&radio_status);
    if (atomic_get(&radio_fault) || (age>20000 && status!=2)) { sampler_radio_off(); return; }
    if (age>=100) NRF_P0->OUTSET=1u<<10;
    if (age>=150) NRF_P1->OUTCLR=2;
    if (status==1 && age>=1000 && now-radio_last_select>=500) {
        uint8_t msg[20]={'S','P','U','2',2,4};
        sys_put_le32(radio_cookie,msg+8); sys_put_le32(NRF_FICR->DEVICEID[0]^0x29u,msg+12);
        sys_put_le32(NRF_FICR->DEVICEID[1],msg+16);
        radio_frame(0x7e00,msg,sizeof(msg)); radio_last_select=now;
    }
    uint8_t request[24],reply[96];
    if (status==2 && k_msgq_get(&radio_requests,request,K_NO_WAIT)==0) {
        unsigned n=sampler_request(request,reply);
        if (n) radio_frame(0x7e30,reply,n);
    }
}
