/* lab_hub.h: eight more overlay places for our own mods. The shared hub (cinema_pr_hub.h) has eight and all are given
 * away; slot 7 belongs to LCD Check, a test tool that is not in any pack. This puts a second hub page of the same shape
 * into slot 7. Same rules: the page is permanent, one store switches a place on or off, OFF waits 20 ms for a running draw.
 * Places: 0 Frame Lab, 1 Focus Lab, 2 in-camera Multi Shot, 3 RAW Probe, 4 Expo Lab, 5 Pre-Capture, 6 Wi-Fi Sync, 7 Motion Log. */
#ifndef LAB_HUB_H
#define LAB_HUB_H
#include "cinema_pr_hub.h"

#define LAB_HUB_MAGIC     0x3142414cu  /* "LAB1" */
#define LAB_HUB_IN_SLOT   7u
#define LAB_SLOT_FRAME    0u
#define LAB_SLOT_FOCUS    1u
#define LAB_SLOT_MULTI    2u
#define LAB_SLOT_RAW 3u
#define LAB_SLOT_EXPO 4u
#define LAB_SLOT_PRE      5u
#define LAB_SLOT_WIFI 6u
#define LAB_SLOT_MOTION 7u

static inline volatile struct pr_hub *lab_hub_find(uint8_t *ge)
{
    volatile struct pr_hub *h = pr_hub_find(ge);
    uint32_t cur = h ? h->slots[LAB_HUB_IN_SLOT] : 0u;
    if (cur < 0x00010000u || (cur & 0xfffu) != (PR_HUB_CODE_OFF | 1u)) return (volatile struct pr_hub *)0;
    volatile struct pr_hub *x = (volatile struct pr_hub *)(uintptr_t)(cur & ~0xfffu);
    return x->magic == LAB_HUB_MAGIC ? x : (volatile struct pr_hub *)0;
}

/* 0 = not possible (slot 7 is somebody else's, or no memory). */
static inline int lab_hub_register(uint8_t *ge, uint32_t place, uint32_t cb_thumb)
{
    if (!ge || place >= PR_HUB_MAX_SLOTS) return 0;
    volatile struct pr_hub *h = pr_hub_get_or_create(ge), *x = lab_hub_find(ge);
    if (!h) return 0;
    if (!x) {
        if (h->slots[LAB_HUB_IN_SLOT]) return 0;
        long m = pr_sc6(192L, 0, 4096, 7, 0x22, -1, 0);
        if ((m < 0 && m > -4096) || !m) return 0;
        x = (volatile struct pr_hub *)(uintptr_t)m;
        x->magic = LAB_HUB_MAGIC;
        x->prev_cb = 0u;
        for (uint32_t i = 0u; i < PR_HUB_MAX_SLOTS; i++) x->slots[i] = 0u;
        const volatile uint16_t *from = (const volatile uint16_t *)((uintptr_t)h + PR_HUB_CODE_OFF);
        volatile uint16_t *to = (volatile uint16_t *)((uintptr_t)m + PR_HUB_CODE_OFF);
        for (uint32_t i = 0u; i < 14u; i++) to[i] = from[i];         /* the dispatcher finds its table from its own address */
        __sync_synchronize();
        pr_cacheflush((uint32_t)m + PR_HUB_CODE_OFF, (uint32_t)m + PR_HUB_CODE_OFF + 28u);
        h->slots[LAB_HUB_IN_SLOT] = ((uint32_t)m + PR_HUB_CODE_OFF) | 1u;
        __sync_synchronize();
    }
    x->slots[place] = cb_thumb;
    __sync_synchronize();
    *(volatile uint8_t *)(ge + PR_GFXENG_EN_OFF) = 1u;
    __sync_synchronize();
    return 1;
}

static inline void lab_hub_unregister(uint8_t *ge, uint32_t place)
{
    volatile struct pr_hub *x = ge && place < PR_HUB_MAX_SLOTS ? lab_hub_find(ge) : (volatile struct pr_hub *)0;
    if (!x) return;
    x->slots[place] = 0u;
    __sync_synchronize();
    pr_nap_20ms();
}

/* Who moves the lens or takes pictures right now: one word in the page (0 = nobody), so that two of our mods never do it at
 * once. lab_claim before you start (0 = it is yours, also when it was already; else the number of the one who has it),
 * lab_release at the end and in OFF. Without a page no other lab mod is on, so there is nobody to ask. */
#define LAB_OWNER_OFF     0x800u
#define LAB_WHO_SHOT      1u
#define LAB_WHO_FOCUS     2u
#define LAB_WHO_MULTI     3u
#define LAB_WHO_PRE       4u

static inline volatile uint32_t *lab_owner(uint8_t *ge)
{
    volatile struct pr_hub *x = ge ? lab_hub_find(ge) : (volatile struct pr_hub *)0;
    return x ? (volatile uint32_t *)((uintptr_t)x + LAB_OWNER_OFF) : (volatile uint32_t *)0;
}

static inline uint32_t lab_claim(uint8_t *ge, uint32_t who)
{
    volatile uint32_t *o = lab_owner(ge);
    uint32_t was = o ? __sync_val_compare_and_swap(o, 0u, who) : 0u;
    return was == who ? 0u : was;
}

static inline void lab_release(uint8_t *ge, uint32_t who)
{
    volatile uint32_t *o = lab_owner(ge);
    if (o && *o == who) (void)__sync_val_compare_and_swap(o, who, 0u);
}

/* What the box says when lab_claim gave the number of another mod. */
static inline const char *lab_busy(uint32_t who)
{
    return who == LAB_WHO_SHOT ? "NOT NOW: SHOT LAB IS RUNNING" : who == LAB_WHO_FOCUS ? "NOT NOW: FOCUS LAB IS RUNNING" :
           who == LAB_WHO_MULTI ? "NOT NOW: MULTI SHOT IS RUNNING" : who == LAB_WHO_PRE ? "NOT NOW: PRE-CAPTURE IS RUNNING" :
           "NOT NOW: ANOTHER MOD IS RUNNING";
}
#endif
