/* RecipeLab: Direct 1:1 port of voxivoid/recipe-lab-sony-pmca (77 recipes, 12 brands)
 * for Sony A7 III (ILCE-7M3 FW 4.04) Mod Loader v2 (SMOD v2 + ACTION + RLC1).
 *
 * Activated from MENU -> Mods -> Recipe Lab:
 * - Closes MENU automatically back to Live View.
 * - Left / Right : previous / next recipe (applies live via native viewUnified2 APIs).
 * - Up / Down    : jump to previous / next Brand Group (Sony, Fuji Sim, Kodak, ...).
 * - Center       : lock chosen recipe & disarm key capture (recipe persists across reboot).
 * - MENU         : disarm key capture & open MENU normally.
 */
#include <stdint.h>
#include "../cinema_common/astra_picker.h"
#include "recipe_lab_data.h"

#define RL_MAGIC        0x524c4142u /* "RLAB" */

/* Event IDs (verified on ILCE-7M3 4.04) */
/* Verified event identifiers used by the picker. */
#define KEY_ENTER_PRESS 0x15010062u
#define KEY_ENTER_REL   0x15010061u
#define KEY_UP_PRESS    0x15010072u
#define KEY_UP_REL      0x15010071u
#define KEY_DOWN_PRESS  0x15010082u
#define KEY_DOWN_REL    0x15010081u
#define KEY_RIGHT_PRESS 0x15010092u
#define KEY_RIGHT_REL   0x15010091u
#define KEY_LEFT_PRESS  0x150100a2u
#define KEY_LEFT_REL    0x150100a1u
#define KEY_MENU_EVENT  0x15010112u


/* Reference addresses in reference_layout_ilce7m3.txt (viewUnified2.so base = 0x1436c000).
 * Every word in vu_api falls inside viewUnified2.so's reference range, so pack_mod_v2.py
 * emits RLC1 entries and core.bin relocates them at load time against /proc/self/maps.
 *
 * NOTE: PLT entries in viewUnified2.so are ARM mode (bit 0 = 0).
 *       Internal functions (ParamInt_ctor, getModelSingleton) are Thumb mode (bit 0 = 1).
 */
#define VU_REF_BASE     0x1436c000u

typedef void *(*fn_new_t)(uint32_t size);
typedef void  (*fn_plist_ctor_t)(void *self, uint32_t flag);
typedef void  (*fn_plist_add_t)(void *self, uint32_t key, void *param);
typedef void  (*fn_pint_ctor_t)(void *self, int32_t val);
typedef int   (*fn_req_exec_t)(const char *model, uint32_t cmd_id, void *plist);
typedef void *(*fn_get_model_t)(void);
typedef int   (*fn_model_set_t)(void *model, uint32_t item_id, uint32_t val);

struct vu_api_table {
    uint32_t op_new;            /* +0x15867c ARM PLT _Znwj */
    uint32_t plist_ctor;        /* +0x15d230 ARM PLT ParamList::ParamList(int) */
    uint32_t plist_add;         /* +0x15c7b8 ARM PLT ParamList::add(ulong, ParamBase*) */
    uint32_t req_exec;          /* +0x15aa58 ARM PLT CmnViewModelIfWrapper::requestModelExecute */
    uint32_t pint_ctor;         /* +0x1617cd Thumb   ParamInt::ParamInt(int) */
    uint32_t get_model;         /* +0x161951 Thumb   getModelSingleton() */
    uint32_t model_name;        /* +0x63fc55 rodata  "@M00B" */
};

extern const struct vu_api_table rl_vu_api __attribute__((visibility("hidden")));

struct rl_state {
    /* Reserved fields preserve the established state layout. */
    uint32_t magic;
    uint32_t armed;
    uint32_t reserved_skip_first_menu;
    uint32_t reserved_swallow_enter_rel;
    uint32_t idx;
    uint32_t reserved_osd_a;
    uint32_t reserved_osd_b;
    uint32_t reserved_osd_pa;
    uint32_t reserved_keeper;
    uint32_t reserved_kstack;
    uint32_t reserved_idle;
    uint32_t reserved_mode_evt;
    uint32_t reserved_own_lock;
    uint32_t reserved_own_pa[4];
    uint32_t reserved_own_va[4];
    uint32_t fs_ro;       /* read-only /dev/mem map of Film Sims 3D's SHM page (PE guard), never unmapped */
    uint32_t pr_ok;       /* 1 = libObj.so GraphicsEngine::postRender holds 4.04 bytes */
    uint32_t gfxeng;      /* GraphicsEngine* where we registered postRender callback */
    uint32_t reserved_prev_pr_cb;
    struct picker_state picker;
    uint32_t pr_in_chain; /* 1 while rl_post_render_cb is linked in the postRender chain */
};

_Static_assert(sizeof(struct rl_state) <= 576, "rl_state must fit --bss 576 (build script)");
extern uint8_t __smod_bss[] __attribute__((visibility("hidden")));
#define RL_STATE ((volatile struct rl_state *)__smod_bss)
extern const uint32_t rl_obj_api[] __attribute__((visibility("hidden")));

extern uint32_t rl_original_event_push(void *mgr, void *ev, uint32_t notify)
    __attribute__((visibility("hidden")));
/* ---------------- Freestanding Linux ARM syscalls ---------------- */

static long sc3(long n, long a, long b, long c) {
    register long r0 __asm__("r0") = a, r1 __asm__("r1") = b, r2 __asm__("r2") = c;
    register long r7 __asm__("r7") = n;
    __asm__ volatile("svc #0" : "+r"(r0) : "r"(r1), "r"(r2), "r"(r7) : "memory");
    return r0;
}

static long sc6(long n, long a, long b, long c, long d, long e, long f) {
    register long r0 __asm__("r0") = a, r1 __asm__("r1") = b, r2 __asm__("r2") = c,
                  r3 __asm__("r3") = d, r4 __asm__("r4") = e, r5 __asm__("r5") = f;
    register long r7 __asm__("r7") = n;
    __asm__ volatile("svc #0" : "+r"(r0) : "r"(r1), "r"(r2), "r"(r3), "r"(r4), "r"(r5), "r"(r7) : "memory");
    return r0;
}

static void log_line(const char *tag, uint32_t v) {
    char buf[48];
    int n = 0;
    while (tag[n] && n < 24) { buf[n] = tag[n]; n++; }
    buf[n++] = ' ';
    for (int s = 28; s >= 0; s -= 4) {
        unsigned d = (v >> s) & 0xfu;
        buf[n++] = (char)(d < 10u ? '0' + d : 'a' + d - 10u);
    }
    buf[n++] = '\n';
    int fd = (int)sc3(5, (long)"/tmp_bt/mods/recipe_lab.log", 0x441, 0644);
    if (fd >= 0) {
        sc3(4, fd, (long)buf, n);
        sc3(6, fd, 0, 0);
    }
}

/* ---------------- Picture Effect guard (2026-12-09) ----------------
 * Camera: a restart while stepping to Picture Effect recipes (GR Retro / GR Hi-Contrast B&W) under a live Film Sims
 * 3D look; plain colour and B&W style recipes under a look did not crash. While FS3D's SHM says a look is ACTIVE,
 * the Picture Effect recipes are skipped. RL also publishes whether its current recipe uses a Picture Effect in
 * /tmp_bt/mods/rl_pe ('1'/'0'), and FS3D will not apply a look while it reads '1'. */
#define RL_PE_FLAG  "/tmp_bt/mods/rl_pe"
#define FS_SHM_PA   0x04860000u
#define FS_MAGIC    0x5A50434Cu  /* "ZPCL" */
#define FS_ACTIVE   1u

static int fs3d_look_active(volatile struct rl_state *s) {
    if (!s->fs_ro) {
        int fd = (int)sc3(5, (long)"/dev/mem", 0x101000 /* O_RDONLY|O_SYNC */, 0);
        if (fd < 0) return 0;
        long m = sc6(192, 0, 0x1000, 1 /* PROT_READ */, 1 /* MAP_SHARED */, fd, (long)(FS_SHM_PA >> 12));
        sc3(6, fd, 0, 0);
        if ((m < 0 && m > -4096) || !m) return 0;
        s->fs_ro = (uint32_t)m;
    }
    const volatile uint32_t *w = (const volatile uint32_t *)(uintptr_t)s->fs_ro;
    return w[0] == FS_MAGIC && w[2] == FS_ACTIVE;   /* magic, mode */
}

/* idx, or the next recipe without a Picture Effect in direction dir when a look is active. */
static uint32_t pe_guard(volatile struct rl_state *s, uint32_t idx, int dir) {
    if (idx >= RL_NUM_RECIPES || !RL_RECIPES[idx].pe || !fs3d_look_active(s)) return idx;
    uint32_t from = idx;
    for (uint32_t n = 0; n < RL_NUM_RECIPES && RL_RECIPES[idx].pe; n++)
        idx = dir < 0 ? (idx == 0u ? RL_NUM_RECIPES - 1u : idx - 1u) : (idx + 1u >= RL_NUM_RECIPES ? 0u : idx + 1u);
    log_line("pe_skip", from);
    return idx;
}

static void pe_flag(uint32_t on) {
    int fd = (int)sc3(5, (long)RL_PE_FLAG, 0x241 /* O_WRONLY|O_CREAT|O_TRUNC */, 0644);
    if (fd < 0) return;
    char c = on ? '1' : '0';
    sc3(4, fd, (long)&c, 1);
    sc3(6, fd, 0, 0);
}

/* ---------------- Native A7 III 4.04 Recipe Applier ---------------- */

static void *make_param_int(const volatile struct vu_api_table *api, int32_t val) {
    fn_new_t op_new = (fn_new_t)(uintptr_t)api->op_new;
    fn_pint_ctor_t pint_ctor = (fn_pint_ctor_t)(uintptr_t)api->pint_ctor;
    void *p = op_new(0x14u);
    if (p) pint_ctor(p, val);
    return p;
}

static void *make_param_list(const volatile struct vu_api_table *api) {
    fn_new_t op_new = (fn_new_t)(uintptr_t)api->op_new;
    fn_plist_ctor_t plist_ctor = (fn_plist_ctor_t)(uintptr_t)api->plist_ctor;
    void *pl = op_new(0x14u);
    if (pl) plist_ctor(pl, 0u);
    return pl;
}

static void apply_recipe(uint32_t idx) {
    if (idx >= RL_NUM_RECIPES) return;
    const RecipeEntry *r = &RL_RECIPES[idx];
    pe_flag(r->pe != 0u);     /* before the camera switches the effect on */
    const volatile struct vu_api_table *api = &rl_vu_api;
    fn_plist_add_t plist_add = (fn_plist_add_t)(uintptr_t)api->plist_add;
    fn_req_exec_t req_exec = (fn_req_exec_t)(uintptr_t)api->req_exec;
    fn_get_model_t get_model = (fn_get_model_t)(uintptr_t)api->get_model;
    const char *mname = (const char *)(uintptr_t)api->model_name;

    /* 1. Picture Effect (cmd 0x5b, key 0x2b4): always set (0 = Off for Creative Style recipes) */
    {
        void *pl = make_param_list(api);
        if (pl) {
            void *p_pe = make_param_int(api, (int32_t)r->pe);
            if (p_pe) plist_add(pl, 0x2b4u, p_pe);
            req_exec(mname, 0x5bu, pl);
        }
    }

    /* 2. Creative Style (cmd 0x26): 0x17f=style, 0x182=con, 0x185=sat, 0x188=sharp */
    {
        void *pl = make_param_list(api);
        if (pl) {
            int32_t sat = (r->style == 6u || r->style == 14u) ? 0 : (int32_t)r->sat;
            void *p_st = make_param_int(api, (int32_t)r->style);
            void *p_cn = make_param_int(api, (int32_t)r->con);
            void *p_sa = make_param_int(api, sat);
            void *p_sh = make_param_int(api, (int32_t)r->sharp);
            if (p_st) plist_add(pl, 0x17fu, p_st);
            if (p_cn) plist_add(pl, 0x182u, p_cn);
            if (p_sa) plist_add(pl, 0x185u, p_sa);
            if (p_sh) plist_add(pl, 0x188u, p_sh);
            req_exec(mname, 0x26u, pl);
        }
    }

    /* 3. White Balance (cmd 0x12): 0x136=mode, 0x13f=kelvin/100, 0x139=ab, 0x13c=-gm */
    if (r->wb_mode != 0u) {
        void *pl = make_param_list(api);
        if (pl) {
            void *p_md = make_param_int(api, (int32_t)r->wb_mode);
            void *p_ab = make_param_int(api, (int32_t)r->ab);
            void *p_gm = make_param_int(api, -(int32_t)r->gm);
            if (p_md) plist_add(pl, 0x136u, p_md);
            if (r->wb_mode == 14u && r->kelvin100 >= 25u && r->kelvin100 <= 99u) {
                void *p_k = make_param_int(api, (int32_t)r->kelvin100);
                if (p_k) plist_add(pl, 0x13fu, p_k);
            }
            if (p_ab) plist_add(pl, 0x139u, p_ab);
            if (p_gm) plist_add(pl, 0x13cu, p_gm);
            req_exec(mname, 0x12u, pl);
        }
    }

    /* 4. DRO (Model->vtable[+0x44](0x27, val)): 0=Off, 1=Auto, 2..6=Lv1..Lv5 */
    {
        void *model = get_model();
        if (model) {
            uint32_t *vt = *(uint32_t **)model;
            if (vt && vt[0x44u / 4u]) {
                fn_model_set_t mset = (fn_model_set_t)(uintptr_t)vt[0x44u / 4u];
                uint32_t dro_val = (r->dro == 0u) ? 0u : (r->dro == 6u ? 1u : (uint32_t)r->dro + 1u);
                mset(model, 0x27u, dro_val);
            }
        }
    }
}

/* ---------------- Compact 5x7 font & translucent OSD pill banner ---------------- */

/* GPU-only picker. Settings are applied on the UI callback, outside EventManager's mutex. */
extern void rl_post_render_cb(void);
static volatile struct astra_mbox *rl_mbox(volatile struct rl_state *s) {
    return astra_mbox_find(pr_hub_find((uint8_t *)(uintptr_t)s->gfxeng));
}
static void rl_publish(volatile struct rl_state *s,volatile struct astra_mbox *m);
static void rl_open(void) {
    volatile struct rl_state *s=RL_STATE;
    if (s->magic!=RL_MAGIC) return;
    volatile struct astra_mbox *m=rl_mbox(s);
    picker_open(&s->picker,&s->armed,m,1u,rl_obj_api);
    rl_publish(s,m);
}
static void rl_set(uint32_t idx) {
    volatile struct rl_state *s=RL_STATE;
    if (s->magic!=RL_MAGIC || idx>=RL_NUM_RECIPES) return;
    __atomic_store_n(&s->picker.pending,idx+1u,__ATOMIC_RELEASE);
    picker_wake(rl_obj_api,s->picker.wake_ok);
}
static void rl_publish(volatile struct rl_state *s,volatile struct astra_mbox *m) {
    if (!m) return;
    m->rl_idx=(uint16_t)s->idx; m->rl_count=RL_NUM_RECIPES;
    m->rl_flags=(uint16_t)(RL_RECIPES[s->idx].pe?1u:0u);
    astra_mbox_text(m->rl_group,RL_GROUP_NAMES[RL_RECIPES[s->idx].group],sizeof(m->rl_group));
    astra_mbox_text(m->rl_name,RL_RECIPES[s->idx].name,sizeof(m->rl_name));
    m->rl_open_fn=(uint32_t)(uintptr_t)&rl_open|1u; m->rl_set_fn=(uint32_t)(uintptr_t)&rl_set|1u;
    m->rl_armed=(uint8_t)!!s->armed;
    __atomic_store_n(&m->rl_on,1u,__ATOMIC_RELEASE);
}
static void rl_clear(volatile struct astra_mbox *m) {
    if (!m) return;
    m->rl_open_fn=0; m->rl_set_fn=0; m->rl_armed=0; m->rl_on=0;
    astra_mbox_release(m,1u);
}
__attribute__((used)) void rl_post_render_cb(void) {
    volatile struct rl_state *s=RL_STATE;
    if (s->magic!=RL_MAGIC) return;
    volatile struct astra_mbox *m=rl_mbox(s);
    if (picker_stock(&s->picker,rl_obj_api,m)) {
        s->picker.stock_wait=1;
        picker_awake(&s->picker,rl_obj_api,0);
        rl_publish(s,m);
        return;
    }
    uint32_t now=picker_now(), id, next=s->idx;
    if (s->picker.stock_wait) { s->picker.stock_wait=0; s->picker.last_ms=now; }
    picker_timeout(&s->picker,&s->armed,m,1u,now);
    if (!s->picker.pb_ok || ((uint32_t (*)(void))(uintptr_t)rl_obj_api[9])()) {
        s->armed=0; astra_mbox_release(m,1u);
    }
    while (picker_pop(&s->picker,&id)) {
        int dir=1;
        if (id==KEY_LEFT_PRESS) { next=next?next-1u:RL_NUM_RECIPES-1u; dir=-1; }
        else if (id==KEY_RIGHT_PRESS) next=(next+1u)%RL_NUM_RECIPES;
        else if (id==KEY_UP_PRESS || id==KEY_DOWN_PRESS) {
            uint32_t g=RL_RECIPES[next].group;
            g=id==KEY_UP_PRESS?(g?g-1u:RL_NUM_GROUPS-1u):(g+1u)%RL_NUM_GROUPS;
            next=RL_GROUP_START[g];
        }
        next=pe_guard(s,next,dir);
    }
    uint32_t pending=__atomic_exchange_n(&s->picker.pending,0u,__ATOMIC_ACQ_REL);
    if (pending && pending<=RL_NUM_RECIPES) next=pe_guard(s,pending-1u,1);
    if (next!=s->idx || pending) { apply_recipe(next); s->idx=next; }
    picker_awake(&s->picker,rl_obj_api,s->armed && !(m && m->astra_active));
    rl_publish(s,m);
    if (!s->armed || (m && m->astra_active && (m->astra_view || m->modal_owner!=1u))) return;
    uint32_t prev=s->idx?s->idx-1u:RL_NUM_RECIPES-1u, after=(s->idx+1u)%RL_NUM_RECIPES;
    const RecipeEntry *r=&RL_RECIPES[s->idx];
    char title[32],hint[64]; unsigned n=0;
    picker_title(title,sizeof(title),RL_GROUP_NAMES[r->group],s->idx,RL_NUM_RECIPES-1u);
    hint[0]=0; n=picker_label(hint,sizeof(hint),n,"ST ");
    n=picker_signed(hint,sizeof(hint),n,r->sat); n=picker_put(hint,sizeof(hint),n,'/');
    n=picker_signed(hint,sizeof(hint),n,r->con); n=picker_put(hint,sizeof(hint),n,'/');
    n=picker_signed(hint,sizeof(hint),n,r->sharp); n=picker_label(hint,sizeof(hint),n,"  ");
    if (r->wb_mode==14u) {
        n=picker_num(hint,sizeof(hint),n,(unsigned)r->kelvin100*100u);
        n=picker_label(hint,sizeof(hint),n,"K ");
        n=picker_signed(hint,sizeof(hint),n,r->ab);
        n=picker_label(hint,sizeof(hint),n,"A ");
        n=picker_signed(hint,sizeof(hint),n,r->gm);
        n=picker_label(hint,sizeof(hint),n,"G ");
    } else n=picker_label(hint,sizeof(hint),n,r->wb_mode==1u?"AWB ":"WB KEEP ");
    n=picker_label(hint,sizeof(hint),n,r->dro==6u?"DRO AUTO":"DRO ");
    if (r->dro!=6u) picker_num(hint,sizeof(hint),n,r->dro);
    picker_draw(rl_obj_api,m,title,hint,
        RL_RECIPES[prev].name,RL_RECIPES[s->idx].name,RL_RECIPES[after].name,0);
}
uint32_t rl_event_push(void *mgr,void *ev,uint32_t notify) {
    volatile struct rl_state *s=RL_STATE;
    if (s->magic==RL_MAGIC && ev) {
        uint32_t id=*(const volatile uint32_t *)((uintptr_t)ev+4u);
        if (picker_stock(&s->picker,rl_obj_api,rl_mbox(s))) return rl_original_event_push(mgr,ev,notify);
        uint32_t was_armed=s->armed;
        int consume=picker_input(&s->picker,&s->armed,rl_mbox(s),1u,id);
        if (consume || (was_armed && !s->armed)) picker_wake(rl_obj_api,s->picker.wake_ok);
        if (consume) return 0u;
    }
    return rl_original_event_push(mgr,ev,notify);
}
void rl_life(int on) {
    volatile struct rl_state *s=RL_STATE;
    if (!on) {
        picker_stop(&s->picker,rl_obj_api);
        rl_clear(rl_mbox(s)); s->armed=0; s->magic=0; __sync_synchronize();
        if (s->gfxeng && s->pr_in_chain) pr_hub_unregister((uint8_t *)(uintptr_t)s->gfxeng,PR_HUB_SLOT_RL);
        s->pr_in_chain=0; apply_recipe(0u); log_line("rl_off",s->idx); return;
    }
    uint32_t idx=(s->magic==RL_MAGIC && s->idx<RL_NUM_RECIPES)?s->idx:11u;
    for (unsigned i=0;i<sizeof(*s);i++) ((volatile uint8_t *)s)[i]=0;
    s->idx=pe_guard(s,idx,1); s->magic=RL_MAGIC;
    static const uint8_t fp[16]={0x90,0xf8,0x31,0x32,0xb0,0xb5,0x05,0x46,0x00,0xaf,0x9b,0xb1,0xd0,0xf8,0x2c,0x32};
    s->pr_ok=picker_fp(rl_obj_api[1],fp,16);
    if (!s->pr_ok) { s->magic=0; log_line("fp_fail",0); return; }
    s->picker.wake_ok=picker_wake_init(rl_obj_api);
    s->picker.pb_ok=picker_playback_init(rl_obj_api);
    picker_env_init(&s->picker,rl_obj_api);
    uint8_t *ge=((uint8_t *(*)(void))(uintptr_t)rl_obj_api[0])();
    s->gfxeng=(uint32_t)(uintptr_t)ge;
    if (!ge || !pr_hub_register(ge,PR_HUB_SLOT_RL,(uint32_t)(uintptr_t)&rl_post_render_cb|1u)) {
        s->magic=0; log_line("slot_fail",0); return;
    }
    s->pr_in_chain=1; (void)astra_mbox_of(pr_hub_find(ge)); apply_recipe(s->idx); rl_open(); log_line("rl_on",s->idx);
}
