#ifndef ASTRA_PICKER_H
#define ASTRA_PICKER_H
#include "cinema_pr_hub.h"
#include "astra_mbox.h"
#include "astra_font.h"

struct picker_state {
    uint32_t head, tail, lock, last_ms, activity, pending, wake_ok, enter_release, pb_ok;
    uint32_t menu_ok, stock_wait, upm_ok, upm_id, upm_awake;
    uint32_t events[16];
};
struct picker_color { uint8_t r,g,b,a; };
struct picker_rect { int16_t x,y,w,h; };
struct picker_paint { void *canvas; void (*fill)(void *, const struct picker_color *, const struct picker_rect *); unsigned calls; };
struct picker_palette { struct picker_color bg, edge, primary, muted, warn; };
static const struct picker_palette picker_palettes[4]={
    {{10,12,16,255},{36,41,50,255},{244,246,250,255},{172,180,194,255},{245,158,11,255}},
    {{8,11,18,196},{255,255,255,65},{250,252,255,255},{142,160,184,255},{245,158,11,255}},
    {{246,247,249,255},{206,212,222,255},{14,17,23,255},{134,144,160,255},{157,61,0,255}},
    {{10,12,16,255},{36,41,50,255},{244,246,250,255},{172,180,194,255},{245,158,11,255}}
};
/* Bounded ASCII formatting for the on-screen status line. */
static inline unsigned picker_put(char *out,unsigned cap,unsigned n,char c) {
    if (n+1u<cap) { out[n++]=c; out[n]=0; }
    return n;
}
static inline unsigned picker_num(char *out,unsigned cap,unsigned n,unsigned v) {
    char digits[10]; unsigned k=0;
    do { digits[k++]=(char)('0'+v%10u); v/=10u; } while (v && k<10u);
    while (k) n=picker_put(out,cap,n,digits[--k]);
    return n;
}
static inline unsigned picker_label(char *out,unsigned cap,unsigned n,const char *src) {
    while (*src && n+1u<cap) n=picker_put(out,cap,n,*src++);
    return n;
}
static inline void picker_title(char *out,unsigned cap,const char *label,unsigned idx,unsigned last) {
    unsigned n=0; out[0]=0; n=picker_label(out,cap,n,label);
    n=picker_label(out,cap,n,"   ");
    if (!idx) { picker_label(out,cap,n,"STOCK"); return; }
    n=picker_num(out,cap,n,idx); n=picker_label(out,cap,n," / ");
    picker_num(out,cap,n,last);
}
static inline unsigned picker_signed(char *out,unsigned cap,unsigned n,int v) {
    n=picker_put(out,cap,n,v<0?'-':'+');
    return picker_num(out,cap,n,(unsigned)(v<0?-v:v));
}
static inline uint32_t picker_now(void) {
    long t[2]={0,0};
    if (pr_sc3(263,1,(long)t,0)<0) return 0;
    return (uint32_t)t[0]*1000u+(uint32_t)t[1]/1000000u;
}
static inline int picker_fp(uint32_t p,const uint8_t *fp,unsigned n) {
    const volatile uint8_t *v=(const volatile uint8_t *)(uintptr_t)(p&~1u);
    for (unsigned i=0;i<n;i++) if (v[i]!=fp[i]) return 0;
    return 1;
}
static inline int picker_wake_init(const uint32_t *api) {
    static const uint8_t pend[16]={4,0x4b,0x80,0xb5,0x7b,0x44,0,0xaf,0x18,0x78,0,0x38,0x18,0xbf,1,0x20};
    static const uint8_t wake[16]={0x98,0xb5,1,0x22,0x0d,0x4c,0,0xaf,0x0d,0x4b,0x7c,0x44,0x0d,0x49,0xe3,0x58};
    uint32_t p=api[7]&~1u;
    return picker_fp(api[7],pend,16) && *(const volatile uint32_t *)(uintptr_t)(p+0x14u)==0x00cde780u && picker_fp(api[8],wake,16);
}
static inline int picker_playback_init(const uint32_t *api) {
    static const uint8_t fp[16]={0x80,0xb5,0x00,0xaf,0x6d,0xf6,0x94,0xed,0x40,0x28,0x0b,0xd0,0x03,0xdc,0x10,0x28};
    return picker_fp(api[9],fp,16);
}
static inline void picker_env_init(volatile struct picker_state *q,const uint32_t *api) {
    static const uint8_t menu[20]={4,0x4b,5,0x4a,0x7b,0x44,0x80,0xb5,0,0xaf,0x9b,0x58,0x18,0x68,0xc0,0xf3,0x40,0,0x80,0xbd};
    static const uint8_t upm[4][16]={
      {0x80,0xb5,3,0x46,0,0xaf,0x0a,0x46,0x49,0xb1,0,0x21,0x2a,0x20,0x11,0x60},
      {0x80,0xb5,2,0x46,0,0xaf,0x4a,0x20,0,0x21,0x0d,0xf4,0x42,0xe2,0xbd,0xe8},
      {0x80,0xb5,0x84,0xb0,0,0x23,2,0x46,2,0x90,4,0xaf,5,0x49,6,0x48},
      {0x80,0xb5,0x84,0xb0,0,0x23,2,0x46,2,0x90,4,0xaf,5,0x49,6,0x48}};
    q->menu_ok=picker_fp(api[14],menu,20);
    q->upm_ok=1;
    for (unsigned i=0;i<4;i++) if (!picker_fp(api[10+i],upm[i],16)) q->upm_ok=0;
}
static inline int picker_stock(volatile struct picker_state *q,const uint32_t *api,
                               volatile struct astra_mbox *m) {
    if (m && m->astra_active) return 0;
    if (!q->menu_ok) return 1;
    return !!((uint32_t (*)(void))(uintptr_t)api[14])();
}
static inline void picker_awake(volatile struct picker_state *q,const uint32_t *api,int want) {
    if (!q->upm_ok) return;
    typedef uint32_t (*upm_t)(uint32_t);
    if (want) {
        if (!q->upm_id) {
            uint32_t id=0;
            if (!((uint32_t (*)(uint32_t,uint32_t *))(uintptr_t)api[10])(0,&id)) q->upm_id=id;
        }
        if (q->upm_id && !q->upm_awake) { ((upm_t)(uintptr_t)api[12])(q->upm_id); q->upm_awake=1; }
    } else if (q->upm_awake) {
        ((upm_t)(uintptr_t)api[13])(q->upm_id); q->upm_awake=0;
    }
}
static inline void picker_stop(volatile struct picker_state *q,const uint32_t *api) {
    picker_awake(q,api,0);
    if (q->upm_id) { ((uint32_t (*)(uint32_t))(uintptr_t)api[11])(q->upm_id); q->upm_id=0; }
}
static inline void picker_wake(const uint32_t *api,uint32_t ok) {
    if (!ok) return;
    *(volatile uint8_t *)(uintptr_t)((api[7]&~1u)+0xcde788u)=1u;
    ((void (*)(void))(uintptr_t)api[8])();
}
/* Producers run in EventManager's mutex. Never apply settings or log here. */
static inline int picker_push(volatile struct picker_state *q,uint32_t v) {
    uint32_t h=__atomic_load_n(&q->head,__ATOMIC_RELAXED);
    uint32_t t=__atomic_load_n(&q->tail,__ATOMIC_ACQUIRE);
    if (h-t>=16u) return 0;
    q->events[h&15u]=v;
    __atomic_store_n(&q->head,h+1u,__ATOMIC_RELEASE);
    return 1;
}
static inline int picker_pop(volatile struct picker_state *q,uint32_t *v) {
    uint32_t t=__atomic_load_n(&q->tail,__ATOMIC_RELAXED);
    if (t==__atomic_load_n(&q->head,__ATOMIC_ACQUIRE)) return 0;
    *v=q->events[t&15u];
    __atomic_store_n(&q->tail,t+1u,__ATOMIC_RELEASE);
    return 1;
}
static inline int picker_claim(volatile struct astra_mbox *m,unsigned owner) {
    if (!m) return 1;
    uint8_t expected=0;
    return __atomic_compare_exchange_n(&m->modal_owner,&expected,(uint8_t)owner,0,__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE) || expected==owner;
}
static inline int picker_input(volatile struct picker_state *q,volatile uint32_t *armed,
        volatile struct astra_mbox *m,unsigned owner,uint32_t id) {
    if (m && m->astra_active && (m->astra_view!=0u || (m->modal_owner && m->modal_owner!=owner))) return 0;
    if (!*armed) {
        if (q->enter_release && id==0x15010061u) { q->enter_release=0u; return 1; }
        return 0;
    }
    if (id==0x15010072u || id==0x15010082u || id==0x15010092u || id==0x150100a2u ||
        id==0x150104e2u || id==0x150104d2u || id==0x150104c2u || id==0x150104b2u) {
        uint32_t mapped = id==0x150104e2u ? 0x15010072u
                        : id==0x150104d2u ? 0x15010082u
                        : id==0x150104c2u ? 0x15010092u
                        : id==0x150104b2u ? 0x150100a2u : id;
        if (!picker_push(q,mapped)) return 0;
        q->activity=1u;
        return 1;
    }
    if (id==0x15010071u || id==0x15010081u || id==0x15010091u || id==0x150100a1u ||
        id==0x150104e1u || id==0x150104d1u || id==0x150104c1u || id==0x150104b1u) return 1;
    if (id==0x15010062u || id==0x15010462u) {
        q->enter_release=1u; *armed=0u; astra_mbox_release(m,(uint8_t)owner); return 1;
    }
    if (id==0x15070050u || (id&0xfffff000u)==0x11012000u ||
        (id&0xffff000fu)==0x15010002u || id==0x15010112u) {
        *armed=0u; astra_mbox_release(m,(uint8_t)owner);
    }
    return 0;
}
static inline void picker_open(volatile struct picker_state *q,volatile uint32_t *armed,
        volatile struct astra_mbox *m,unsigned owner,const uint32_t *api) {
    if (!picker_claim(m,owner)) return;
    q->tail=q->head; q->enter_release=0u; q->last_ms=picker_now(); q->activity=0u;
    *armed=1u; picker_wake(api,q->wake_ok);
}
static inline void picker_timeout(volatile struct picker_state *q,volatile uint32_t *armed,
        volatile struct astra_mbox *m,unsigned owner,uint32_t now) {
    if (q->activity) { q->activity=0u; q->last_ms=now; }
    if (*armed && (now-q->last_ms>=10000u || (m && m->astra_active && m->astra_view!=0u))) {
        *armed=0u; astra_mbox_release(m,(uint8_t)owner);
    }
}
#define PICKER_MAX_CALLS 680u
static inline void picker_box(struct picker_paint *p,int x,int y,int w,int h,const struct picker_color *c) {
    if (p->calls>=PICKER_MAX_CALLS || x<0 || y<0 || w<=0 || h<=0 || x+w>640 || y+h>480) return;
    struct picker_rect r={(int16_t)x,(int16_t)y,(int16_t)w,(int16_t)h};
    p->fill(p->canvas,c,&r); ++p->calls;
}
static inline int picker_width(const char *s,int size) {
    const uint8_t *adv=size==2?astra_lg_adv:size==1?astra_md_adv:astra_xs_adv;
    int space=size==2?ASTRA_LG_SPACE:size==1?ASTRA_MD_SPACE:ASTRA_XS_SPACE,w=0;
    if (!s) return 0;
    for (unsigned k=0;s[k] && k<32u;k++) {
        unsigned c=(unsigned char)s[k];
        w+=c>=ASTRA_FONT_FIRST && c<ASTRA_FONT_FIRST+ASTRA_FONT_COUNT?adv[c-ASTRA_FONT_FIRST]:space;
    }
    return w;
}
static inline void picker_text(struct picker_paint *p,int x,int y,int right,const char *s,int size,const struct picker_color *c) {
    if (!s) return;
    const uint8_t *adv=size==2?astra_lg_adv:size==1?astra_md_adv:astra_xs_adv;
    const uint16_t *off=size==2?astra_lg_off:size==1?astra_md_off:astra_xs_off;
    const uint32_t *rect=size==2?astra_lg_rects:size==1?astra_md_rects:astra_xs_rects;
    int cap=size==2?ASTRA_LG_CAP_OFF:size==1?ASTRA_MD_CAP_OFF:ASTRA_XS_CAP_OFF;
    int space=size==2?ASTRA_LG_SPACE:size==1?ASTRA_MD_SPACE:ASTRA_XS_SPACE;
    struct picker_color aa_c={c->r,c->g,c->b,(uint8_t)(((unsigned)c->a*112u)>>8)};
    for (unsigned k=0;s[k] && k<32u;k++) {
        unsigned ch=(unsigned char)s[k];
        if (ch<ASTRA_FONT_FIRST || ch>=ASTRA_FONT_FIRST+ASTRA_FONT_COUNT) { x+=space; continue; }
        unsigned g=ch-ASTRA_FONT_FIRST;
        unsigned core=0u;
        for (unsigned j=off[g];j<off[g+1];j++) if (!(rect[j]&0x80000000u)) ++core;
        if (x+adv[g]>right || p->calls+core>PICKER_MAX_CALLS) break;
        int do_aa=(size==2) && (p->calls+(off[g+1]-off[g])<=PICKER_MAX_CALLS);
        for (unsigned j=off[g];j<off[g+1];j++) {
            uint32_t r=rect[j];
            int is_aa=(r&0x80000000u)!=0u;
            if (is_aa && !do_aa) continue;
            picker_box(p,x+(int)(r&255u),y-cap+(int)((r>>8)&255u),(int)((r>>16)&255u),(int)((r>>24)&127u),is_aa?&aa_c:c);
        }
        x+=adv[g];
    }
}
static inline void picker_draw(const uint32_t *api,volatile struct astra_mbox *m,
        const char *title,const char *hint,const char *prev,const char *current,const char *next,int warn) {
    void *canvas=((void *(*)(void))(uintptr_t)api[2])();
    if (!canvas) return;
    unsigned top=m && m->astra_active?m->safe_top_y:0u;
    unsigned bot=m && m->astra_active?m->safe_bot_y:480u;
    if (bot>480u || bot<68u || top>bot-68u) return;
    int y=(int)bot-68;
    unsigned theme=m && m->astra_active && m->theme_id<4u?m->theme_id:0u;
    const struct picker_palette *c=&picker_palettes[theme];
    uint32_t scene=(*(const volatile uint8_t *)((const uint8_t *)canvas+0x404u))&1u;
    ((void (*)(int16_t,int16_t,uint16_t,uint16_t))(uintptr_t)api[3])(0,0,640,480);
    if (!scene) ((void (*)(const void *))(uintptr_t)api[4])((const void *)0);
    struct picker_paint p={canvas,(void (*)(void *,const struct picker_color *,const struct picker_rect *))(uintptr_t)api[6],0};
    static const struct picker_color accents[8]={
        {16,185,129,255},{37,99,235,255},{255,107,0,255},{56,189,248,255},
        {245,158,11,255},{244,63,94,255},{168,85,247,255},{226,234,246,255}};
    const struct picker_color *edge=theme==3u && m ? &accents[m->custom_accent&7u] : &c->edge;
    picker_box(&p,0,y,640,68,&c->bg); picker_box(&p,0,y,640,1,edge);
    int cur_sz=2, w=picker_width(current,2);
    if (w>316) { cur_sz=1; w=picker_width(current,1); }
    int x=(640-w)/2;
    if (x<160) x=160;
    picker_text(&p,x,cur_sz==2?y+35:y+37,480,current,cur_sz,&c->primary);
    picker_text(&p,16,y+10,300,title,0,&c->muted);
    int hx=624-picker_width(hint,0); if (hx<310) hx=310;
    picker_text(&p,hx,y+10,624,hint,0,warn?&c->warn:&c->muted);
    picker_text(&p,16,y+40,152,prev,0,&c->muted);
    int nx=624-picker_width(next,0); if (nx<488) nx=488;
    picker_text(&p,nx,y+40,624,next,0,&c->muted);
    if (!scene) ((void (*)(void))(uintptr_t)api[5])();
}
#endif
