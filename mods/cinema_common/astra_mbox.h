#ifndef ASTRA_MBOX_H
#define ASTRA_MBOX_H
#include <stdint.h>
#define ASTRA_MBOX_OFF 0x200u
#define ASTRA_MBOX_MAGIC 0x31545341u
#define ASTRA_MBOX_INIT 0x4153494eu
/* Pack metadata returned dynamically by FilmSims3D / RecipeLab over AST1. */
#define ASTRA_PACK_FLAG_SD  1u
#define ASTRA_PACK_FLAG_ALL 2u
struct astra_pack_info {
    char name[24];
    char desc[44];
    uint16_t count;
    uint16_t flags;
};

/* Shared little-endian ABI. Function pointers are Thumb addresses and are
 * valid only while their owning mod is published and the UI thread is active. */
struct astra_mbox {
    uint32_t magic, version;
    uint8_t astra_active, astra_view, video_mode, recording;
    uint8_t theme_id, custom_accent;
    uint16_t safe_top_y, safe_bot_y;
    uint8_t modal_owner, pad0;
    uint8_t fs3d_on, fs3d_armed;
    uint16_t fs3d_idx, fs3d_count, fs3d_flags;
    char fs3d_name[28];
    uint32_t fs3d_open_fn, fs3d_set_fn;
    uint8_t rl_on, rl_armed;
    uint16_t rl_idx, rl_count, rl_flags;
    char rl_group[12], rl_name[28];
    uint32_t rl_open_fn, rl_set_fn;
    uint8_t og_on, og_live, og_dsq_want, og_via6k;
    uint8_t fc_on, fc_palette, fc_legend, pad1;
    /* Pack-based film preset extension (v1 backwards-compatible, zero-init). */
    uint8_t fs3d_pack_idx, fs3d_pack_count, fs3d_want_pack, fs3d_pack_flags;
    uint32_t fs3d_pack_info_fn, fs3d_set_pack_fn;
    uint8_t rl_pack_idx, rl_pack_count, rl_want_pack, rl_pack_flags;
    uint32_t rl_pack_info_fn, rl_set_pack_fn;
};
_Static_assert(sizeof(struct astra_mbox)<=0x200u, "AST1 overflow");
static inline volatile struct astra_mbox *astra_mbox_find(volatile void *hub)
{
    if (!hub) return (volatile struct astra_mbox *)0;
    volatile struct astra_mbox *m=(volatile struct astra_mbox *)((uintptr_t)hub+ASTRA_MBOX_OFF);
    return m->magic==ASTRA_MBOX_MAGIC && m->version==1u ? m : (volatile struct astra_mbox *)0;
}
static inline volatile struct astra_mbox *astra_mbox_of(volatile void *hub)
{
    volatile struct astra_mbox *m=astra_mbox_find(hub);
    if (m || !hub) return m;
    m=(volatile struct astra_mbox *)((uintptr_t)hub+ASTRA_MBOX_OFF);
    uint32_t expected=0u;
    if (!__atomic_compare_exchange_n(&m->magic,&expected,ASTRA_MBOX_INIT,0,__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE))
        return astra_mbox_find(hub);
    /* A newly allocated PRH1 page is zero-filled. */
    m->version=1u;
    __atomic_store_n(&m->magic,ASTRA_MBOX_MAGIC,__ATOMIC_RELEASE);
    return m;
}
static inline void astra_mbox_text(volatile char *dst, const char *src, unsigned cap)
{
    unsigned i=0u;
    if (src) while (i+1u<cap && src[i]) { dst[i]=src[i]; ++i; }
    if (cap) dst[i]=0;
}
static inline void astra_mbox_release(volatile struct astra_mbox *m, uint8_t owner)
{
    if (m && m->modal_owner==owner) {
        __atomic_store_n(&m->modal_owner,0u,__ATOMIC_RELEASE);
    }
}
#endif
