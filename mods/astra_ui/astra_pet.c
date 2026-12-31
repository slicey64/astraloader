/* Optional pet. SD writes require a mounted, writable /dev/mmca1 filesystem.
 * File I/O occurs on activation, popup close and OFF only. */
#include "astra_ui.h"
#include "../cinema_common/cinema_sys.h"

#define PET_MAGIC 0x31505441u
#define PET_VERSION 1u
/* Linux ARM UAPI values differ from asm-generic for these flags. */
#define PET_NOFOLLOW 00100000
#define PET_DIRECTORY 00040000
#define PET_NONBLOCK 00004000
#define PET_CREATE 00000100
#define PET_EXCL 00000200
#define PET_WRONLY 1
#define PET_AT_FDCWD (-100)
struct pet_file {
    uint32_t magic, version, hunger, happiness, age_mins, photos, last_save_sec, checksum;
};
_Static_assert(sizeof(struct pet_file)==32u, "pet file size");

static uint32_t checksum(const struct pet_file *p)
{
    const uint8_t *b=(const uint8_t *)(const void *)p;
    uint32_t h=2166136261u;
    for (unsigned i=0; i<28u; ++i) h=(h^b[i])*16777619u;
    return h;
}

static int equal_field(const char *a, const char *b)
{
    while (*a && *b && *a==*b) { ++a; ++b; }
    return !*a && !*b;
}

/* Linux mount table fields use octal escapes. Reject escaped paths and
 * incomplete lines. Only the exact SD device and writable FAT/exFAT qualify. */
static int mount_line(char *line, char path[192])
{
    char *fields[4]; unsigned n=0u;
    char *p=line;
    while (*p && n<4u) {
        while (*p==' ') ++p;
        if (!*p) break;
        fields[n++]=p;
        while (*p && *p!=' ' && *p!='\n') ++p;
        if (*p) *p++=0;
    }
    if (n!=4u || (!equal_field(fields[0],"/dev/mmcb1") && !equal_field(fields[0],"/dev/mmca1")) ||
        (!equal_field(fields[2],"vfat") && !equal_field(fields[2],"exfat"))) return 0;
    const char *opts=fields[3];
    if (opts[0]!='r' || opts[1]!='w' || (opts[2] && opts[2]!=',')) return 0;
    const char *m=fields[1];
    if (*m!='/' || !m[1]) return 0;
    unsigned i=0u;
    while (m[i] && i<191u) {
        if (m[i]=='\\' || (m[i]=='.' && m[i+1]=='.')) return 0;
        path[i]=m[i]; ++i;
    }
    if (m[i]) return 0;
    path[i]=0; return 1;
}

static int pet_dir(void)
{
    int fd=(int)cs_sc3(5,(long)"/proc/mounts",0,0);
    if (fd<0) return -1;
    char chunk[512], line[512], path[192];
    unsigned n=0u; int overflow=0, dir=-1;
    for (unsigned reads=0; reads<64u && dir<0; ++reads) {
        long got=cs_sc3(3,fd,(long)chunk,sizeof(chunk));
        if (got<=0) break;
        for (long i=0; i<got; ++i) {
            char c=chunk[i];
            if (c=='\n') {
                line[n]=0;
                if (!overflow && mount_line(line,path)) {
                    dir=(int)cs_sc3(5,(long)path,PET_DIRECTORY|PET_NOFOLLOW,0);
                    if (dir>=0) break;
                }
                n=0u; overflow=0;
            } else if (n<sizeof(line)-1u) line[n++]=c;
            else overflow=1;
        }
    }
    cs_sc3(6,fd,0,0);
    return dir;
}

void astra_pet_load(struct astra_state *s, uint32_t now)
{
    s->pet_hunger=80u; s->pet_happiness=80u; s->pet_last_age_ms=now;
    int dir=pet_dir();
    if (dir<0) return;
    int fd=(int)cs_sc6(322,dir,(long)"ASTRA_PET.DAT",PET_NOFOLLOW|PET_NONBLOCK,0,0,0);
    if (fd>=0) {
        struct pet_file p;
        long got=cs_sc3(3,fd,(long)&p,sizeof(p));
        cs_sc3(6,fd,0,0);
        if (got==(long)sizeof(p) && p.magic==PET_MAGIC &&
            (p.version & 0xffffu)==PET_VERSION &&
            p.checksum==checksum(&p) && p.hunger<=100u && p.happiness<=100u) {
            s->pet_hunger=p.hunger; s->pet_happiness=p.happiness;
            s->pet_age_mins=p.age_mins; s->pet_photos=p.photos;
            s->pet_last_save_sec=p.last_save_sec;
            uint32_t st=(p.version >> 16) & 0x0fffu;
            unsigned sp=st & 3u, col=(st >> 4) & 7u, hat=(st >> 8) & 7u;
            if (col >= 5u) col = 0u;
            if (hat >= 7u) hat = 0u;
            s->pet_style = sp | (col << 4) | (hat << 8);
        }
    }
    cs_sc3(6,dir,0,0);
}

void astra_pet_save(struct astra_state *s, uint32_t now, int force)
{
    if (!s || !s->pet_dirty || (!force && now-s->pet_last_save_ms<60000u)) return;
    int dir=pet_dir();
    if (dir<0) return;
    /* Exclusive temporary file and same-directory rename protect the old data. */
    int fd=(int)cs_sc6(322,dir,(long)"ASTRA_PET.TMP",
                      PET_WRONLY|PET_CREATE|PET_EXCL|PET_NOFOLLOW|PET_NONBLOCK,0600,0,0);
    if (fd>=0) {
        uint32_t ver = PET_VERSION | ((s->pet_style & 0x0fffu) << 16);
        struct pet_file p={PET_MAGIC,ver,s->pet_hunger,s->pet_happiness,
                           s->pet_age_mins,s->pet_photos,now/1000u,0u};
        p.checksum=checksum(&p);
        int ok=cs_sc3(4,fd,(long)&p,sizeof(p))==(long)sizeof(p) && cs_sc3(118,fd,0,0)==0;
        cs_sc3(6,fd,0,0);
        if (ok) ok=cs_sc6(329,dir,(long)"ASTRA_PET.TMP",dir,(long)"ASTRA_PET.DAT",0,0)==0;
        if (ok) {
            s->pet_dirty=0u; s->pet_last_save_ms=now; s->pet_last_save_sec=p.last_save_sec;
        } else cs_sc6(328,dir,(long)"ASTRA_PET.TMP",0,0,0,0);
    }
    cs_sc3(6,dir,0,0);
}

void astra_pet_tick(struct astra_state *s, uint32_t now)
{
    uint32_t shots=__atomic_exchange_n(&s->pet_shots_pending,0u,__ATOMIC_ACQ_REL);
    if (!s->pet_enabled) {
        s->pet_shutter_down=s->pet_record_known=0u; s->pet_last_age_ms=now; return;
    }
    if (shots) {
        s->pet_photos+=shots;
        s->pet_hunger=s->pet_hunger>95u ? 100u : s->pet_hunger+5u;
        s->pet_happiness=s->pet_happiness>92u ? 100u : s->pet_happiness+8u;
        s->pet_dirty=1u;
    }
    if (s->valid & ASTRA_VALID_REC) {
        if (s->pet_record_known && s->pet_recording && !s->recording) {
            s->pet_happiness=s->pet_happiness>80u ? 100u : s->pet_happiness+20u;
            s->pet_dirty=1u;
        }
        s->pet_recording=s->recording; s->pet_record_known=1u;
    }
    uint32_t elapsed=now-s->pet_last_age_ms;
    if (elapsed>=60000u) {
        uint32_t mins=0u;
        while (elapsed>=60000u) { elapsed-=60000u; ++mins; }
        s->pet_age_mins+=mins; s->pet_last_age_ms=now-elapsed;
        s->pet_hunger=s->pet_hunger>mins ? s->pet_hunger-mins : 0u;
        s->pet_dirty=1u;
    }
    /* Throttled 60-second idle autosave (strictly off during recording, USB, or playback). */
    if (s->pet_dirty && !s->usb && !s->recording && !s->playback &&
        now - s->pet_last_save_ms >= 60000u) {
        astra_pet_save(s, now, 0);
    }
}

/* Milestone unlock curve: Auto (0) & None (6) are always unlocked; hats 1..5
 * unlock progressively via shutter count (pet_photos) or active minutes (pet_age_mins). */
int astra_pet_hat_unlocked(const struct astra_state *s, unsigned hat)
{
    if (!s) return hat == 0u || hat == 6u;
    switch (hat) {
    case 0u: case 6u: return 1;
    case 1u: return s->pet_photos >= 5u   || s->pet_age_mins >= 5u;  /* Cap */
    case 2u: return s->pet_photos >= 15u  || s->pet_age_mins >= 15u; /* Shades */
    case 3u: return s->pet_photos >= 35u  || s->pet_age_mins >= 30u; /* Bow */
    case 4u: return s->pet_photos >= 60u  || s->pet_age_mins >= 45u; /* Cinema */
    case 5u: return s->pet_photos >= 100u || s->pet_age_mins >= 60u; /* Crown */
    default: return 0;
    }
}

/* ---------------- Persistent AstraUI Settings & Shooting Profiles (SD Root) ----------------
 * Atomic TMP -> fsync -> renameat on writable Slot 1/2 FAT32/exFAT via pet_dir().
 * Persists UI theme, HUD layout, Shutter Angle, Anamorphic, Guides, Matte, Clip Alert,
 * Safe Guard, Fn slots, and Custom Buttons across battery pulls. Never auto-enables mods. */
#define CFG_MAGIC   0x31435341u /* "ASC1" */
#define CFG_VERSION 1u

struct astra_cfg_file {
    uint32_t magic, version;
    uint32_t grid, waveform, red_frame, ev_meter, opacity;
    uint32_t fn_slots[ASTRA_FN_SLOTS];
    uint32_t custom_buttons[4];
    uint32_t checksum;
};
_Static_assert(sizeof(struct astra_cfg_file) == 80u, "astra_cfg_file size");

static uint32_t cfg_checksum(const struct astra_cfg_file *c)
{
    const uint8_t *b = (const uint8_t *)(const void *)c;
    uint32_t h = 2166136261u;
    for (unsigned i = 0u; i < 76u; ++i) h = (h ^ b[i]) * 16777619u;
    return h;
}

static const char cfg_names[4][14] = {
    "ASTRA_CFG.DAT", "ASTRA_P1.DAT", "ASTRA_P2.DAT", "ASTRA_P3.DAT"
};
static const char *cfg_filename(unsigned profile)
{
    return cfg_names[profile < 4u ? profile : 0u];
}

int astra_cfg_load(struct astra_state *s, unsigned profile)
{
    if (!s || profile > 3u) return 0;
    int dir = pet_dir();
    if (dir < 0) return 0;
    int ok = 0;
    int fd = (int)cs_sc6(322, dir, (long)cfg_filename(profile), PET_NOFOLLOW | PET_NONBLOCK, 0, 0, 0);
    if (fd >= 0) {
        struct astra_cfg_file c;
        long got = cs_sc3(3, fd, (long)&c, sizeof(c));
        cs_sc3(6, fd, 0, 0);
        if (got == (long)sizeof(c) && c.magic == CFG_MAGIC &&
            c.version == CFG_VERSION && c.checksum == cfg_checksum(&c)) {
            s->grid      = c.grid;
            s->waveform  = c.waveform;
            s->red_frame = c.red_frame;
            s->ev_meter  = c.ev_meter;
            s->opacity   = (c.opacity & ~(3u << 18)) | ((profile & 3u) << 18);
            for (unsigned i = 0u; i < ASTRA_FN_SLOTS; ++i) s->fn_slots[i] = c.fn_slots[i];
            for (unsigned i = 0u; i < 4u; ++i) s->custom_buttons[i] = c.custom_buttons[i];
            ok = 1;
        }
    }
    cs_sc3(6, dir, 0, 0);
    return ok;
}

int astra_cfg_save(struct astra_state *s, unsigned profile)
{
    if (!s || profile > 3u || s->usb || s->recording) return 0;
    int dir = pet_dir();
    if (dir < 0) return 0;
    int ok = 0;
    int fd = (int)cs_sc6(322, dir, (long)"ASTRA_CFG.TMP",
                         PET_WRONLY | PET_CREATE | PET_EXCL | PET_NOFOLLOW | PET_NONBLOCK, 0600, 0, 0);
    if (fd >= 0) {
        struct astra_cfg_file c;
        c.magic     = CFG_MAGIC;
        c.version   = CFG_VERSION;
        c.grid      = s->grid;
        c.waveform  = s->waveform;
        c.red_frame = s->red_frame;
        c.ev_meter  = s->ev_meter;
        c.opacity   = (s->opacity & ~(3u << 18)) | ((profile & 3u) << 18);
        for (unsigned i = 0u; i < ASTRA_FN_SLOTS; ++i) c.fn_slots[i] = s->fn_slots[i];
        for (unsigned i = 0u; i < 4u; ++i) c.custom_buttons[i] = s->custom_buttons[i];
        c.checksum  = cfg_checksum(&c);
        ok = cs_sc3(4, fd, (long)&c, sizeof(c)) == (long)sizeof(c) && cs_sc3(118, fd, 0, 0) == 0;
        cs_sc3(6, fd, 0, 0);
        if (ok) {
            ok = cs_sc6(329, dir, (long)"ASTRA_CFG.TMP", dir, (long)cfg_filename(profile), 0, 0) == 0;
            if (ok) s->opacity = c.opacity;
        }
        if (!ok) cs_sc6(328, dir, (long)"ASTRA_CFG.TMP", 0, 0, 0, 0);
    }
    cs_sc3(6, dir, 0, 0);
    return ok;
}

void astra_cfg_mark_dirty(struct astra_state *s)
{
    if (!s) return;
    /* Persist quietly on next non-recording settings commit / OFF. */
    (void)astra_cfg_save(s, 0u);
}
