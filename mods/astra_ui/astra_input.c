/* Hardware event gate. Input is forwarded by default, including unknown,
 * invalid and sensor records. Navigation is consumed by the render callback. */
#include "astra_ui.h"
#include "astra_telemetry.h"
#include "../ui_test_common/test_io.h"
#include "../ui_test_common/pr_hub.h"
#include "../cinema_common/astra_mbox.h"

#define KEY_MENU 0x15010110u
#define KEY_FN 0x15010120u
#define KEY_S1 0x15010020u
#define KEY_PLAYBACK 0x150100f0u
#define KEY_TOUCH 0x11013001u
#define KEY_JOY_PUSH 0x15010460u
#define KEY_JOY_LEFT 0x150104b0u
#define KEY_JOY_RIGHT 0x150104c0u
#define KEY_JOY_DOWN 0x150104d0u
#define KEY_JOY_UP 0x150104e0u
#define KEY_JOY_8WAY 0x150104f0u
#define USB_STATE 0x15040010u
#define MENU_HOLD_MS 3000u
#define S ((struct astra_state *)(void *)__smod_bss)
extern uint8_t __smod_bss[] __attribute__((visibility("hidden")));
extern void astra_input_original(void *, void *, const uint32_t *) __attribute__((visibility("hidden")));

static int is_press(uint32_t n, uint32_t o) { return n == 1u && o == 0u; }
static int is_release(uint32_t n, uint32_t o) { return n == 0u && o == 1u; }
static void set_view(struct astra_state *s, uint32_t view);

int astra_should_skip(void)
{
    struct astra_state *s = S;
    uint32_t usb = __atomic_load_n(&s->usb, __ATOMIC_ACQUIRE);
    return __atomic_load_n(&s->active, __ATOMIC_ACQUIRE) &&
           __atomic_load_n(&s->skip_enabled, __ATOMIC_ACQUIRE) &&
           !__atomic_load_n(&s->stock_menu_open, __ATOMIC_ACQUIRE) &&
           (!usb || ASTRA_USB_CUSTOM_ON(s)) &&
           !__atomic_load_n(&s->stock_escape, __ATOMIC_ACQUIRE) &&
           !__atomic_load_n(&s->playback, __ATOMIC_ACQUIRE) &&
           !__atomic_load_n(&s->clr_left, __ATOMIC_ACQUIRE);
}

static void native_ui(struct astra_state *s, uint32_t *flag, uint32_t value)
{
    __atomic_store_n(flag, value, __ATOMIC_RELEASE);
    __atomic_store_n(&s->clr_left, 4u, __ATOMIC_RELEASE);
    if (__atomic_load_n(&s->view, __ATOMIC_ACQUIRE) != ASTRA_LIVE) set_view(s, ASTRA_LIVE);
    astra_wake(s);
}

/* Retain exact IDs in mask slots so unrelated releases cannot collide. */
static void hold_add(struct astra_state *s, uint32_t id)
{
    uint32_t mask = s->swallow_rel_mask;
    for (unsigned i = 0; i < 32u; ++i)
        if ((mask & (1u << i)) && s->held_ids[i] == id) return;
    for (unsigned i = 0; i < 32u; ++i) {
        if (!(mask & (1u << i))) {
            s->held_ids[i] = id;
            s->swallow_rel_mask = mask | (1u << i);
            return;
        }
    }
}

static int hold_take(struct astra_state *s, uint32_t id)
{
    for (unsigned i = 0; i < 32u; ++i) {
        uint32_t bit = 1u << i;
        if ((s->swallow_rel_mask & bit) && s->held_ids[i] == id) {
            s->swallow_rel_mask &= ~bit;
            return 1;
        }
    }
    return 0;
}

static int hold_contains(const struct astra_state *s, uint32_t id)
{
    uint32_t mask = s->swallow_rel_mask;
    for (unsigned i = 0; i < 32u; ++i)
        if ((mask & (1u << i)) && s->held_ids[i] == id) return 1;
    return 0;
}

static void enqueue(struct astra_state *s, const uint32_t e[6], uint32_t now)
{
    uint32_t zero = 0;
    if (!__atomic_compare_exchange_n(&s->producer_lock, &zero, 1u, 0,
                                     __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) return;
    uint32_t head = __atomic_load_n(&s->head, __ATOMIC_RELAXED);
    uint32_t tail = __atomic_load_n(&s->tail, __ATOMIC_ACQUIRE);
    if (head - tail < ASTRA_RING_SIZE) {
        struct astra_event *p = &s->ring[head & (ASTRA_RING_SIZE - 1u)];
        p->id = e[0]; p->value = e[1]; p->new_state = e[2]; p->old_state = e[3];
        p->extra[0] = e[4]; p->extra[1] = e[5]; p->ms = now;
        p->generation = __atomic_load_n(&s->generation, __ATOMIC_ACQUIRE);
        __atomic_store_n(&s->head, head + 1u, __ATOMIC_RELEASE);
        __atomic_store_n(&s->dirty, 1u, __ATOMIC_RELEASE);
    }
    __atomic_store_n(&s->producer_lock, 0u, __ATOMIC_RELEASE);
}

static int custom_index(uint32_t id)
{
    switch (id) {
    case 0x150103a0u: case 0x150102e0u: return 0;
    case 0x150103b0u: return 1;
    case 0x150103e0u: return 2;
    case 0x15010140u: return 3;
    default: return -1;
    }
}

static uint32_t map_nav_id(uint32_t id)
{
    switch (id) {
    case 0x15010060u: case KEY_JOY_PUSH:  return 0x15010060u;
    case 0x15010070u: case KEY_JOY_UP:    return 0x15010070u;
    case 0x15010080u: case KEY_JOY_DOWN:  return 0x15010080u;
    case 0x15010090u: case KEY_JOY_RIGHT: return 0x15010090u;
    case 0x150100a0u: case KEY_JOY_LEFT:  return 0x150100a0u;
    default: return 0u;
    }
}

static uint32_t joy_8way_dir(uint32_t n, uint32_t o, uint32_t repeat)
{
    /* Verified FW 4.04 viewUnified2.so 0x293fbc & 0x9180d0:
     * bit 0 = UP (0x150104e0), bit 1 = DOWN (0x150104d0),
     * bit 2 = LEFT (0x150104b0), bit 3 = RIGHT (0x150104c0). */
    uint32_t m = n & 0x1fu;
    if (!m && (n & 0x1f00u)) m = (n >> 8) & 0x1fu;
    uint32_t om = o & 0x1fu;
    if (!om && (o & 0x1f00u)) om = (o >> 8) & 0x1fu;
    if ((m & 3u) == 3u || (m & 0xcu) == 0xcu) return 0u;
    uint32_t edge = m & ~om;
    if (!edge && m && m == om && repeat) edge = m;
    if (edge & 1u) return 0x15010070u;
    if (edge & 2u) return 0x15010080u;
    if (edge & 4u) return 0x150100a0u;
    if (edge & 8u) return 0x15010090u;
    return 0u;
}

static int modal(uint32_t id)
{
    /* The entire 0x1507 family is sensor data and must pass through. */
    return (id & 0xffff0000u) == 0x15010000u || id == KEY_TOUCH;
}

static void set_view(struct astra_state *s, uint32_t view)
{
    __atomic_store_n(&s->nav_reset, 1u, __ATOMIC_RELEASE);
    __atomic_add_fetch(&s->generation, 1u, __ATOMIC_ACQ_REL);
    __atomic_store_n(&s->view, view, __ATOMIC_RELEASE);
    __atomic_store_n(&s->dirty, 1u, __ATOMIC_RELEASE);
    astra_wake(s);
}

void astra_menu_exit(struct astra_state *s) { set_view(s,ASTRA_LIVE); }

void astra_open_stock_menu(struct astra_state *s)
{
    if (!s) return;
    s->menu_down = 0u;
    s->menu_forwarded = 0u;
    native_ui(s, &s->stock_escape, 1u);
    if (s->saved_r0 && s->saved_r1 && s->saved_event[0] == KEY_MENU) {
        uint32_t ev[6];
        for (unsigned i = 0; i < 6u; ++i) ev[i] = s->saved_event[i];
        astra_input_original((void *)(uintptr_t)s->saved_r0, (void *)(uintptr_t)s->saved_r1, ev);
        ev[2] = 0u;
        ev[3] = 1u;
        astra_input_original((void *)(uintptr_t)s->saved_r0, (void *)(uintptr_t)s->saved_r1, ev);
    }
}

/* 1 replays the original call; 0 consumes the input. */
int astra_input(void *self, void *dispatcher, const uint32_t *event)
{
    struct astra_state *s = S;
    uint32_t e[6];
    if (!__atomic_load_n(&s->active, __ATOMIC_ACQUIRE) || !test_read_event(event, e)) return 1;
    uint32_t id = e[0], n = e[2], o = e[3];
    int press = is_press(n, o), release = is_release(n, o);
    /* Handle USB_STATE BEFORE stock_menu_open so Jiritsu service mode / log pulls
     * or multi-state USB transitions (e.g. 1<->2, 2->0) never desync custom USB UI. */
    if (id == USB_STATE && n != o) {
        int conn = (n != 0u);
        uint32_t was_usb = __atomic_exchange_n(&s->usb, conn ? 1u : 0u, __ATOMIC_ACQ_REL);
        __atomic_store_n(&s->stock_menu_open, 0u, __ATOMIC_RELEASE);
        if (conn) {
            if (!was_usb) astra_usb_on_connect(s, cs_now_ms());
            if (ASTRA_USB_STOCK(s)) __atomic_store_n(&s->clr_left, 4u, __ATOMIC_RELEASE);
            else __atomic_store_n(&s->stock_escape, 0u, __ATOMIC_RELEASE);
            s->menu_down = s->menu_forwarded = s->swallow_rel_mask = 0;
            __atomic_add_fetch(&s->generation, 1u, __ATOMIC_ACQ_REL);
            __atomic_store_n(&s->view, ASTRA_LIVE, __ATOMIC_RELEASE);
            __atomic_store_n(&s->nav_reset, 1u, __ATOMIC_RELEASE);
            __atomic_store_n(&s->dirty, 1u, __ATOMIC_RELEASE);
        } else {
            __atomic_store_n(&s->stock_escape, 0u, __ATOMIC_RELEASE);
            __atomic_store_n(&s->dirty, 1u, __ATOMIC_RELEASE);
        }
        astra_wake(s);
        return 1;
    }
    if (__atomic_load_n(&s->stock_menu_open, __ATOMIC_ACQUIRE)) return 1;
    if (__atomic_load_n(&s->usb, __ATOMIC_ACQUIRE)) {
        if (id == KEY_MENU && press && ASTRA_USB_CUSTOM_ON(s) &&
            !__atomic_load_n(&s->stock_escape, __ATOMIC_ACQUIRE)) {
            native_ui(s, &s->stock_escape, 1u);
        }
        return 1;
    }
    if (s->view==ASTRA_LIVE && s->ge) {
        volatile struct astra_mbox *m=astra_mbox_find(pr_hub_find((uint8_t *)(uintptr_t)s->ge));
        if (m && __atomic_load_n(&m->modal_owner,__ATOMIC_ACQUIRE)) return 1;
    }
    uint32_t now = cs_now_ms();
    /* S2 is the full shutter event. S1 alone never feeds the pet. */
    if (id == 0x15010030u) {
        if (press && s->pet_enabled && (s->valid & ASTRA_VALID_MODE) && !s->mode)
            __atomic_store_n(&s->pet_shutter_down, 1u, __ATOMIC_RELEASE);
        if (release && __atomic_exchange_n(&s->pet_shutter_down, 0u, __ATOMIC_ACQ_REL)) {
            __atomic_add_fetch(&s->pet_shots_pending, 1u, __ATOMIC_ACQ_REL);
            astra_wake(s);
        }
        return 1;
    }
    if (id == KEY_PLAYBACK && press) {
        s->playback_ms = now;
        native_ui(s, &s->playback, 1u);
        return 1;
    }
    if (s->menu_down && !s->menu_forwarded && !__atomic_load_n(&s->stock_escape, __ATOMIC_ACQUIRE) &&
        now - s->menu_ms >= MENU_HOLD_MS) {
        s->menu_forwarded = 1u;
        native_ui(s, &s->stock_escape, 1u);
        astra_input_original((void *)(uintptr_t)s->saved_r0, (void *)(uintptr_t)s->saved_r1, s->saved_event);
    }
    if (__atomic_load_n(&s->stock_escape, __ATOMIC_ACQUIRE) && id == KEY_MENU && s->menu_forwarded) {
        if (release) s->menu_down = s->menu_forwarded = 0;
        return 1;
    }
    if (__atomic_load_n(&s->stock_escape, __ATOMIC_ACQUIRE) && id == KEY_MENU) {
        if (press) s->menu_down = 1u;
        if (release && s->menu_down) {
            s->menu_down = s->menu_forwarded = 0;
            __atomic_store_n(&s->stock_escape, 0u, __ATOMIC_RELEASE);
            astra_wake(s);
        }
        return 1;
    }
    if (__atomic_load_n(&s->stock_escape, __ATOMIC_ACQUIRE) ||
        __atomic_load_n(&s->playback, __ATOMIC_ACQUIRE)) return 1;
    if (id == KEY_S1 || id == 0x15010250u || id == 0x150102b0u) {
        if (__atomic_load_n(&s->view, __ATOMIC_ACQUIRE) != ASTRA_LIVE) set_view(s, ASTRA_LIVE);
        if (s->menu_down && !s->menu_forwarded) {
            hold_add(s, KEY_MENU);
            s->menu_down = 0;
        }
        return 1;
    }
    if (id == KEY_MENU) {
        if (release && hold_take(s, id)) return 0;
        if (press) {
            if (!s->menu_down) {
                s->saved_r0 = (uint32_t)(uintptr_t)self;
                s->saved_r1 = (uint32_t)(uintptr_t)dispatcher;
                for (unsigned i = 0; i < 6u; ++i) s->saved_event[i] = e[i];
                s->menu_ms = now; s->menu_down = 1u; s->menu_forwarded = 0;
            }
            return 0;
        }
        if (release && s->menu_down) {
            int pass = s->menu_forwarded != 0;
            s->menu_down = s->menu_forwarded = 0;
            if (!pass) {
                if (__atomic_load_n(&s->view, __ATOMIC_ACQUIRE) == ASTRA_MENU &&
                    (s->popup || s->rail_focus)) {
                    enqueue(s, e, now);
                    astra_wake(s);
                } else set_view(s, __atomic_load_n(&s->view, __ATOMIC_ACQUIRE) == ASTRA_MENU ? ASTRA_LIVE : ASTRA_MENU);
            }
            return pass;
        }
        return 1;
    }
    /* Touch MOVE and UP must reach the menu scroll engine while held. */
    if (id == KEY_TOUCH && hold_contains(s, KEY_TOUCH)) {
        if (n == 0u) {
            hold_take(s, KEY_TOUCH);
            enqueue(s, e, now);
            astra_wake(s);
            return 0;
        }
        if ((n & 0x80000001u) == 0x80000001u) {
            enqueue(s, e, now);
            astra_wake(s);
            return 0;
        }
        return 0;
    }
    if ((release || (n == 0u && o != 0u)) && hold_take(s, id)) return 0;
    if (id != KEY_JOY_8WAY && hold_contains(s, id)) {
        /* Allow hardware hold-repeat on D-pad/joystick directions while held. */
        uint32_t nav = map_nav_id(id);
        if (nav && nav != 0x15010060u && n == 1u && o == 1u && e[5] != 0u) {
            uint32_t mapped[6] = { nav, e[1], 1u, 0u, e[4], e[5] };
            enqueue(s, mapped, now);
            astra_wake(s);
        }
        return 0;
    }
    if (id == KEY_FN) {
        if (ASTRA_FN_ASTRA_ON(s)) {
            if (press) {
                hold_add(s, id);
                set_view(s, __atomic_load_n(&s->view, __ATOMIC_ACQUIRE) == ASTRA_FN ? ASTRA_LIVE : ASTRA_FN);
                return 0;
            }
            return 0;
        }
        /* Default: pass Fn straight through to Sony's native Fn menu! */
        if (__atomic_load_n(&s->view, __ATOMIC_ACQUIRE) != ASTRA_LIVE) set_view(s, ASTRA_LIVE);
        return 1;
    }
    int custom = custom_index(id);
    uint32_t view = __atomic_load_n(&s->view, __ATOMIC_ACQUIRE);
    if (view == ASTRA_LIVE && custom >= 0 && press &&
        __atomic_load_n(&s->custom_buttons[custom], __ATOMIC_ACQUIRE)) {
        hold_add(s, id);
        enqueue(s, e, now);
        astra_wake(s);
        return 0;
    }
    if (view == ASTRA_LIVE || !modal(id)) return 1;
    if (id == KEY_JOY_8WAY) {
        uint32_t dir = joy_8way_dir(n, o, e[5]);
        if (dir) {
            uint32_t mapped[6] = { dir, 0u, 1u, 0u, 0u, e[5] };
            enqueue(s, mapped, now);
            astra_wake(s);
        }
        return 0;
    }
    if (press || (id == KEY_TOUCH && n == 1u)) hold_add(s, id);
    uint32_t nav = map_nav_id(id);
    if ((nav && press) || (id == KEY_TOUCH && n == 1u)) {
        uint32_t mapped[6] = { nav ? nav : id, e[1], e[2], e[3], e[4], e[5] };
        enqueue(s, mapped, now);
        astra_wake(s);
    }
    return 0;
}

static unsigned div_small(unsigned val, unsigned step, unsigned *rem)
{
    unsigned q = 0u;
    while (val >= step) { val -= step; ++q; }
    if (rem) *rem = val;
    return q;
}

static void navigate(struct astra_state *s, uint32_t id, int step)
{
    uint32_t view = __atomic_load_n(&s->view, __ATOMIC_ACQUIRE);
    if (view == ASTRA_MENU) {
        astra_menu_navigate(s,id,step);
    } else if (view == ASTRA_FN) {
        if (id == 0x15010060u) astra_registry_activate_binding(s, s->fn_slots[s->fn_slot & 7u]);
        else {
            unsigned delta = 0;
            if (id == 0x15010070u || id == 0x15010080u) delta = 4u;
            else if (id == 0x150100a0u) delta = 7u;
            else delta = 1u;
            s->fn_slot = (s->fn_slot + delta) & 7u;
        }
    }
}

static void touch(struct astra_state *s, uint32_t xy, unsigned phase)
{
    unsigned x = xy >> 16, y = xy & 0xffffu;
    if (x >= 640u || y >= 480u) return;
    uint32_t view = __atomic_load_n(&s->view, __ATOMIC_ACQUIRE);
    if (view == ASTRA_MENU) {
        astra_menu_touch_event(s, x, y, phase);
    } else if (view == ASTRA_FN && phase == 0u && y >= ASTRA_FN_Y) {
        unsigned col = div_small(x, ASTRA_FN_W, 0);
        unsigned row = div_small(y - ASTRA_FN_Y, ASTRA_FN_H, 0);
        if (col < 4u && row < 2u) {
            s->fn_slot = (row << 2) + col;
            astra_registry_activate_binding(s, s->fn_slots[s->fn_slot]);
        }
    }
}

void astra_input_drain(struct astra_state *s)
{
    if (!s) return;
    if (__atomic_exchange_n(&s->nav_reset, 0u, __ATOMIC_ACQ_REL)) {
        s->fn_slot=0u;
        astra_menu_reset(s);
    }
    uint32_t tail = __atomic_load_n(&s->tail, __ATOMIC_RELAXED);
    uint32_t head = __atomic_load_n(&s->head, __ATOMIC_ACQUIRE);
    while (tail != head) {
        struct astra_event e = s->ring[tail & (ASTRA_RING_SIZE - 1u)];
        ++tail;
        __atomic_store_n(&s->tail, tail, __ATOMIC_RELEASE);
        if (e.generation != __atomic_load_n(&s->generation, __ATOMIC_ACQUIRE)) continue;
        uint32_t view = __atomic_load_n(&s->view, __ATOMIC_ACQUIRE);
        if (!__atomic_load_n(&s->usb, __ATOMIC_ACQUIRE) && view == ASTRA_LIVE) {
            int custom = custom_index(e.id);
            if (custom >= 0 && is_press(e.new_state, e.old_state))
                astra_registry_activate_binding(s, __atomic_load_n(&s->custom_buttons[custom], __ATOMIC_ACQUIRE));
        } else if (!__atomic_load_n(&s->usb, __ATOMIC_ACQUIRE) && view != ASTRA_LIVE) {
            if (e.id == KEY_TOUCH) {
                unsigned phase = (e.new_state == 1u) ? 0u : ((e.new_state == 0u) ? 2u : 1u);
                touch(s, e.value, phase);
            } else {
                navigate(s, e.id, (int32_t)e.new_state > 0 ? 1 : -1);
            }
            __atomic_store_n(&s->dirty, 1u, __ATOMIC_RELEASE);
        }
    }
}
