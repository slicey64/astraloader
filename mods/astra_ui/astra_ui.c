/* AstraUI lifecycle. GPU callbacks run synchronously on Sony's UI thread. */
#include "astra_ui.h"
#include "astra_telemetry.h"
#include "../ui_test_common/pr_hub.h"
#include "../ui_test_common/test_io.h"
#include "../cinema_common/astra_mbox.h"

#define ASTRA_LOG "/tmp_bt/mods/astra_ui.log"
#define ASTRA_SLOT 0u
#define ASTRA_SCENE_OFF 0x404u
extern uint8_t __smod_bss[] __attribute__((visibility("hidden")));
extern const uint32_t astra_obj_api[] __attribute__((visibility("hidden")));
extern void astra_registry_init(struct astra_state *s) __attribute__((visibility("hidden")));
__attribute__((used)) void astra_post_render(void);

static struct astra_state *state(void) { return (struct astra_state *)(void *)__smod_bss; }

static void publish_ui(struct astra_state *s, int active)
{
    uint8_t *ge=(uint8_t *)(uintptr_t)s->ge;
    volatile struct astra_mbox *m=astra_mbox_of(pr_hub_find(ge));
    if (!m) return;
    if (!active) { __atomic_store_n(&m->astra_active,0u,__ATOMIC_RELEASE); return; }
    /* Only adapt the Live View HUD to 3:2 when OpenGate7M3 actually holds the
     * 3:2 sensor tables (m->og_live != 0). Never feed astra_pet_live_flags()
     * back in here (it reads s->og_live, which would self-latch ON forever!). */
    int og_live = (m->og_live != 0u);
    uint8_t new_live = og_live ? 1u : 0u;
    /* og_top: 0 = standard 16:9 (54/54 bars, or LV Desqueeze Off),
     *         1 = Open Gate Top 3:2 (0/54 bar, dsq_want == 2),
     *         2 = Open Gate Centred 3:2 (slim 26/26 bars, dsq_want == 1). */
    uint8_t new_top = !og_live ? 0u : (m->og_dsq_want == 2u ? 1u : (m->og_dsq_want == 1u ? 2u : 0u));
    if (s->og_live != new_live || s->og_top != new_top) {
        test_log_tag(ASTRA_LOG, "OG_HUD",
                     ((uint32_t)(!!s->mode) << 16) | ((uint32_t)m->og_on << 12) |
                     ((uint32_t)new_live << 8) | ((uint32_t)m->og_dsq_want << 4) | new_top);
    }
    s->og_live = new_live;
    s->og_top = new_top;
    m->astra_view=(uint8_t)s->view; m->video_mode=(uint8_t)!!s->mode;
    m->recording=(uint8_t)!!s->recording; m->theme_id=(uint8_t)ASTRA_THEME(s);
    m->custom_accent=(uint8_t)ASTRA_CUSTOM_ACC(s);
    m->safe_top_y=(uint16_t)(s->mode ? (s->og_top==1u ? 0u : (s->og_top==2u ? 26u : 55u)) : 0u);
    m->safe_bot_y=(uint16_t)((s->mode && s->og_top==2u) ? 454u : 426u);
    __atomic_store_n(&m->astra_active,1u,__ATOMIC_RELEASE);
}

void astra_wake(struct astra_state *s)
{
    if (!__atomic_load_n(&s->active, __ATOMIC_ACQUIRE)) return;
    if (!__atomic_load_n(&s->usb, __ATOMIC_ACQUIRE)) {
        int stock = astra_telemetry_menu_open(s);
        if (stock < 0) return;
        if (stock) {
            publish_ui(s,0);
            __atomic_store_n(&s->stock_menu_open, 1u, __ATOMIC_RELEASE);
            __atomic_store_n(&s->view, ASTRA_LIVE, __ATOMIC_RELEASE);
            return;
        }
        if (__atomic_exchange_n(&s->stock_menu_open, 0u, __ATOMIC_ACQ_REL)) {
            __atomic_store_n(&s->stock_escape, 0u, __ATOMIC_RELEASE);
            __atomic_store_n(&s->nav_reset, 1u, __ATOMIC_RELEASE);
            __atomic_store_n(&s->clr_left, 4u, __ATOMIC_RELEASE);
        }
    }
    __atomic_store_n(&s->dirty, 1u, __ATOMIC_RELEASE);
    astra_telemetry_wake(s, cs_now_ms());
}

static void redraw(void) { ((void (*)(void))(uintptr_t)astra_obj_api[7])(); }

__attribute__((used)) void astra_post_render(void)
{
    struct astra_state *s = state();
    if (!__atomic_load_n(&s->active, __ATOMIC_ACQUIRE)) return;
    uint32_t now = cs_now_ms();
    uint32_t usb = __atomic_load_n(&s->usb, __ATOMIC_ACQUIRE);
    if (!usb && (s->stock_menu_open || s->stock_escape || now-s->last_stock_poll>=125u)) {
        s->last_stock_poll=now;
        int stock=astra_telemetry_menu_open(s);
        if (stock>0) {
            s->stock_menu_open=1u;
            publish_ui(s,0);
            return;
        }
        if (stock==0 && s->stock_menu_open) {
            s->stock_menu_open=0u;
            s->stock_escape=0u;
            s->nav_reset=1u;
            s->dirty=1u;
            astra_telemetry_request(s);
        }
    }
    uint32_t prev_ms = s->tick_ms;
    uint32_t gap_ms = (s->draw_count && now >= prev_ms) ? (now - prev_ms) : 0u;
    s->tick_ms = now;
    uint32_t view = __atomic_load_n(&s->view, __ATOMIC_ACQUIRE);

    /* Throttle playback polling to 250ms and skip while Menu is open. */
    if (!usb && view != ASTRA_MENU) {
        int pb = astra_telemetry_playback_poll(s, now);
        uint32_t old = __atomic_load_n(&s->playback, __ATOMIC_ACQUIRE);
        if (pb > 0 && old != 2u) {
            __atomic_store_n(&s->playback, 2u, __ATOMIC_RELEASE);
            __atomic_store_n(&s->clr_left, 4u, __ATOMIC_RELEASE);
            __atomic_store_n(&s->view, ASTRA_LIVE, __ATOMIC_RELEASE);
        } else if ((pb == 0 && old == 2u) || (old == 1u && now - s->playback_ms >= 1500u)) {
            __atomic_store_n(&s->playback, 0u, __ATOMIC_RELEASE);
            __atomic_store_n(&s->dirty, 1u, __ATOMIC_RELEASE);
        }
    }
    if (usb) {
        __atomic_store_n(&s->tail, __atomic_load_n(&s->head, __ATOMIC_ACQUIRE), __ATOMIC_RELEASE);
    } else astra_input_drain(s);

    /* Reserve heavy redraw() strictly for clr_left > 0 teardown handback to Sony. */
    __atomic_store_n(&s->dirty, 0u, __ATOMIC_RELEASE);
    if (__atomic_load_n(&s->clr_left, __ATOMIC_ACQUIRE)) {
        __atomic_sub_fetch(&s->clr_left, 1u, __ATOMIC_ACQ_REL);
        redraw();
        astra_telemetry_request(s);
        return;
    }
    int usb_custom = usb && ASTRA_USB_CUSTOM_ON(s) &&
                     !__atomic_load_n(&s->stock_escape, __ATOMIC_ACQUIRE);
    if ((usb && !usb_custom) ||
        __atomic_load_n(&s->stock_escape, __ATOMIC_ACQUIRE) ||
        __atomic_load_n(&s->playback, __ATOMIC_ACQUIRE)) {
        publish_ui(s,0);
        astra_telemetry_keepalive(s, now, 0);
        return;
    }

    view = __atomic_load_n(&s->view, __ATOMIC_ACQUIRE);
    if (usb_custom) {
        /* Safe USB mode: never poll SD/camera models; refresh battery %, clock, and /proc/diskstats only. */
        publish_ui(s, 0);
        astra_telemetry_keepalive(s, now, 0);
        astra_telemetry_poll_usb(s, now);
    } else {
        volatile struct astra_mbox *mb = astra_mbox_find(pr_hub_find((uint8_t *)(uintptr_t)s->ge));
        astra_telemetry_keepalive(s, now, view != ASTRA_LIVE || (mb && mb->modal_owner != 0));
        astra_telemetry_poll(s, now);
        publish_ui(s,!(s->usb || s->stock_escape || s->playback));
        astra_menu_frame(s, now);
        astra_pet_tick(s, now);
    }

    void *canvas = ((void *(*)(void))(uintptr_t)astra_obj_api[2])();
    if (!canvas) return;
    uint32_t draw_start = cs_now_ms();
    unsigned in_scene = (*(const volatile uint8_t *)((const uint8_t *)canvas + ASTRA_SCENE_OFF)) & 1u;
    ((void (*)(int16_t,int16_t,uint16_t,uint16_t))(uintptr_t)astra_obj_api[3])(0, 0, 640, 480);

    /* Clear with transparent RGBA in Live/Fn AND in Liquid Glass translucent menu
     * so live view cleanly shows through without stale-frame ghosting. */
    view = __atomic_load_n(&s->view, __ATOMIC_ACQUIRE);
    int need_clear = !usb_custom && ((view != ASTRA_MENU) || (ASTRA_THEME(s) == ASTRA_THEME_LIQUID_GLASS));
    const struct astra_color transparent = {0,0,0,0};
    if (!in_scene) ((void (*)(const void *))(uintptr_t)astra_obj_api[4])(
        need_clear ? (const void *)&transparent : (const void *)0);
    else if (view != ASTRA_MENU && !s->scene_warned) {
        s->scene_warned = 1u;
        test_log_tag(ASTRA_LOG, "SCENE_ALREADY_OPEN", 1u);
    }
    astra_draw(s, canvas, (astra_fill_fn)(uintptr_t)astra_obj_api[6]);
    if (s->flash) {
        astra_menu_after_draw(s);
        astra_wake(s);
    }
    if (!in_scene) ((void (*)(void))(uintptr_t)astra_obj_api[5])();
    uint32_t draw_end = cs_now_ms();
    uint32_t draw_ms = draw_end >= draw_start ? (draw_end - draw_start) : 0u;
    astra_telemetry_note_timing(s, draw_ms, gap_ms);
    ++s->draw_count;
    astra_telemetry_pace(s, draw_end);
}

__attribute__((used)) void astra_life(int on)
{
    struct astra_state *s = state();
    if (!on) {
        publish_ui(s,0);
        astra_pet_save(s, cs_now_ms(), 1);
        (void)astra_cfg_save(s, 0u);
        uint8_t *ge = (uint8_t *)(uintptr_t)s->ge;
        uint32_t was_active = __atomic_load_n(&s->active, __ATOMIC_ACQUIRE);
        uint32_t max_draw = astra_telemetry_max_draw_ms(s);
        uint32_t max_gap = astra_telemetry_max_gap_ms(s);
        __atomic_store_n(&s->active, 0u, __ATOMIC_RELEASE);
        __atomic_store_n(&s->skip_enabled, 0u, __ATOMIC_RELEASE);
        __atomic_store_n(&s->clr_left, 4u, __ATOMIC_RELEASE);
        __sync_synchronize();
        if (was_active) for (unsigned i = 0; i < 4u; ++i) {
            redraw(); astra_telemetry_request(s);
        }
        if (ge) {
            volatile struct pr_hub *hub = pr_hub_find(ge);
            if (hub && hub->slots[ASTRA_SLOT] == ((uint32_t)(uintptr_t)&astra_post_render | 1u))
                pr_hub_unregister(ge, ASTRA_SLOT);
            else pr_nap_20ms();
        } else pr_nap_20ms();
        astra_telemetry_stop(s);
        test_log_tag(ASTRA_LOG, "MAX_DRAW_MS", max_draw);
        test_log_tag(ASTRA_LOG, "MAX_GAP_MS", max_gap);
        test_log_tag(ASTRA_LOG, "OFF", s->draw_count);
        return;
    }
    for (unsigned i = 0; i < sizeof(*s); ++i) ((uint8_t *)s)[i] = 0;
    astra_registry_init(s);
    (void)astra_cfg_load(s, 0u);
    astra_pet_load(s, cs_now_ms());
    unsigned flags = astra_telemetry_init(s);
    test_log_tag(ASTRA_LOG, "FW", flags);
    if ((flags & ASTRA_FW_REQUIRED) != ASTRA_FW_REQUIRED) {
        test_log_tag(ASTRA_LOG, "INIT_FAIL", flags);
        return;
    }
    int stock = astra_telemetry_menu_open(s);
    if (stock < 0) { test_log_tag(ASTRA_LOG, "MENU_STATUS_FAIL", 0); return; }
    s->stock_menu_open = (uint32_t)stock;
    astra_registry_probe(s);
    if (astra_telemetry_playback(s)>0) { s->playback=2u; s->clr_left=4u; }
    uint8_t *ge = ((uint8_t *(*)(void))(uintptr_t)astra_obj_api[0])();
    volatile struct pr_hub *hub = ge ? pr_hub_get_or_create(ge) : (volatile struct pr_hub *)0;
    if (!hub || hub->slots[ASTRA_SLOT]) { test_log_tag(ASTRA_LOG, "SLOT_FAIL", 0); return; }
    s->ge = (uint32_t)(uintptr_t)ge;
    if (!pr_hub_register(ge, ASTRA_SLOT, (uint32_t)(uintptr_t)&astra_post_render | 1u)) {
        s->ge = 0;
        test_log_tag(ASTRA_LOG, "SLOT_FAIL", 0);
        return;
    }
    __atomic_store_n(&s->skip_enabled, 1u, __ATOMIC_RELEASE);
    __atomic_store_n(&s->active, 1u, __ATOMIC_RELEASE);
    publish_ui(s,!s->stock_menu_open && !s->playback);
    astra_wake(s);
    test_log_tag(ASTRA_LOG, "ON", flags);
}
