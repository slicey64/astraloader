/* SPDX-License-Identifier: GPL-3.0-only */
/* wobble_fix.c -> WobbleFix.mod ("Wobble Fix"). Sony A7 III (ILCE-7M3), firmware 4.04, SMOD v2, 0 hooks, RAM only.
 * GPL-3.0-only: built on lab_kit.h; reading the packets and telling the chip are Motion Log's ways (../motion_log_fast).
 *
 * After some power-ons the stabiliser swings the sensor by itself, 21 to 23 times a second (notes/wobble_fix.md). This mod
 *   1. shows the swing on the live picture. It only reads for that;
 *   2. with "Motors: Calm" gives the motors' control loop six calmer numbers, so that the swing should die out.
 *
 * WHERE THE NUMBERS STAND. The stabiliser chip has four sets of motor numbers in its settings page 19: strength, integral, forward
 * term and damping, three bytes each (up/down 1, up/down 2, left/right). It takes set 0 for long lenses, set 1 for the jump to the
 * centre and set 2 for everything else up to 450 mm. Only set 2 is changed, and only the integral (20 22 15 -> 6 6 4, what
 * Sony's set 1 has) and the forward term (10 8 6 -> 14 14 10). Strength and damping stay Sony's.
 *
 * HOW THEY GET THERE. Sony's program keeps a copy of every page and sends what differs from what it sent last, four bytes per
 * picture (0x6386d6fc); after the start it stands parked behind the last page. As Motion Log does it (it ran on the real
 * camera on 27 Dec 2026): the copy is changed, the sender is put to that page, the list of pages ends right behind it meanwhile.
 * The chip takes a set over only when the number of the set changes. So: page 5 says "set 1" (Sony's own, complete), then the
 * six numbers go, then page 5 says "choose yourself" again. The chip never runs with half a set. About half a second.
 * The chip gets the copies anew at every start, so after the battery was out there are only Sony's numbers.
 *
 * "OFF" says OFF only when the chip has Sony's numbers again. Without a picture the chip cannot be told: then the MODS page says
 * so ("leave the menu"), the thread does it as soon as the picture is back, and the next press ends the mod.
 *
 * SAFETY NET. With the calm numbers, a buzz (more than 7 um, about 120 times a second, for two seconds) or a report of the chip's own
 * motor protection brings Sony's numbers back by itself.
 *
 * Log: /tmp_bt/mods/wobble_fix.log
 */
#define KIT_NAME    "Wobble Fix"
#define KIT_TAG     "WOBBLE"
#define KIT_LOG     "/tmp_bt/mods/wobble_fix.log"
#define KIT_PLACE   8u                 /* the free word of the table of overlays */
#define KIT_STEP_MS 1                  /* Linux makes about 10 of it, as in Motion Log: hardly a packet is missed */

enum { CFG_MOTORS, CFG_SHOW };
enum { REST, FORCE, NUMBERS, FREE, PARK };         /* the way from one set of numbers to the other */
#define WIN 64u

struct my {
    unsigned packets, set, place, list;            /* views of the camera core's memory; the last three are written */
    unsigned stage, told, came, begun;
    unsigned pics;                                 /* pictures whose first packet has come: camera and chip have talked */
    int      in;                                   /* what the chip has: 0 Sony's numbers, 1 the calm ones, 2 some of each, -1 not known */
    unsigned leave, refused, tripped, cfg, waits, runs, guest;
    unsigned sum[4], tail[4], maybe[4];
    int      at[4][2];                             /* the sensor's place in each packet: up/down, left/right */
    int      x[6];                                 /* the last six turns of the sensor, real minus wanted */
    unsigned n, seen, all, sq[WIN];                /* swing: squares of the last 64 pictures */
    unsigned px, most, valid;                      /* 1/100 pixel */
    unsigned bn, bs[2], bad, buzz;                 /* buzz, 1/10 um */
    unsigned last, chain;                          /* the newest packet, and how many came before it without a gap */
    unsigned code, shown_ms, lines;
    unsigned l_n, l_sum, l_most, l_buzz, l_k;      /* for a line of the log every ten seconds */
    int      l_at[2];
};
#define kit_start kit_start_by_itself              /* the kit's own ON and OFF; ours at the end of this file asks first */
#include "../cinema_common/lab_kit.h"
#undef kit_start
#define HERE ((uint32_t)(uintptr_t)&kit_draw)

/* ---------------- the camera core's memory (av-cam 4.04, address minus 0x60000000) ---------------- */
#define PA_PACKETS 0x040bd000u         /* +0x9b0: the chip's four packets of 128 bytes, new once per picture */
#define PA_SET     0x0467e000u         /* 3 pages */
#define SET_BYTES  0x3000u
#define COPY5      0x1f57u
#define SENT5      0x1a57u
#define COPY19     0x2257u
#define SENT19     0x1257u
#define PA_PLACE   0x04751000u         /* +0x28e offset, +0x290 page of the sender */
#define PA_LIST    0x046fb000u         /* +0x9f4 where the copies are, +0xa50 where the sent ones are, one word per page */
#define PARKED     22u
#define CHOICE     0x7cu               /* page 5: four bytes, the last one: 0 = the chip chooses the set, 0x11 = set 1 */
#define FIRST      0xa2u               /* page 19: set 1 */
#define SECOND     0xd8u               /* page 19: set 2 */
static const uint8_t SET1[12] = { 15, 13, 18, 6, 6, 4, 8, 8, 8, 0xe9, 0xee, 0xee };
static const uint8_t SET2[2][12] = { { 12, 14, 8, 20, 22, 15, 10,  8,  6, 0xef, 0xef, 0xf4 },      /* Sony */
                                     { 12, 14, 8,  6,  6,  4, 14, 14, 10, 0xef, 0xef, 0xf4 } };    /* calm */
static const uint16_t LIST_AT[7] = { 0xa08, 0xa40, 0xa4c, 0xa64, 0xa9c, 0xa0c, 0xa44 };            /* copies 5, 19, end; sent 5, 19; copies 6, 20 */
static const uint32_t LIST_IS[7] = { 0x6467ff57u, 0x64680257u, 0u, 0x6467fa57u, 0x6467f257u, 0x64680157u, 0x6467f857u };
#define LIST_6     5u
#define LIST_20    6u

static uint32_t byte(uint32_t at) { return rd8(M->set + at); }
static void put_byte(uint32_t at, uint32_t v) { *(volatile uint8_t *)(uintptr_t)(M->set + at) = (uint8_t)v; __sync_synchronize(); }
static uint32_t entry(uint32_t i) { return rd32(M->list + LIST_AT[i]); }
static void entry_put(uint32_t i, uint32_t v) { wr32(M->list + LIST_AT[i], v); __sync_synchronize(); }
static uint32_t sender(void) { return rd16(M->place + 0x290u); }
static void sender_at(uint32_t page)
{
    *(volatile uint16_t *)(uintptr_t)(M->place + 0x28eu) = 0u;
    __sync_synchronize();
    *(volatile uint16_t *)(uintptr_t)(M->place + 0x290u) = (uint16_t)page;
    __sync_synchronize();
}
/* As Sony's program leaves its place when everything has gone out: page 22, offset 0xffff. */
static int parked(void) { return sender() == PARKED && rd16(M->place + 0x28eu) == 0xffffu; }
static void park(uint32_t now)
{
    *(volatile uint16_t *)(uintptr_t)(M->place + 0x290u) = (uint16_t)PARKED;
    __sync_synchronize();
    *(volatile uint16_t *)(uintptr_t)(M->place + 0x28eu) = 0xffffu;
    __sync_synchronize();
    M->told = now;
}
static void tell(uint32_t page, uint32_t now) { M->told = now; M->came = 0u; sender_at(page); }          /* came: 0 = not yet, else M->pics + 1 then */

static uint32_t view_rw(uint32_t pa, uint32_t bytes)                   /* cached, like the core's own */
{
    int fd = (int)cs_sc3(CS_NR_OPEN, (long)"/dev/mem", CS_O_RDONLY_CLOEXEC | 2, 0);
    if (fd < 0) return 0u;
    long m = cs_sc6(CS_NR_MMAP2, 0, (long)bytes, 3, 1, fd, (long)(pa >> 12));
    cs_sc3(CS_NR_CLOSE, fd, 0, 0);
    return cs_is_err(m) ? 0u : (uint32_t)m;
}

static void line(const char *a, const char *b)                         /* one line of the log */
{
    char t[KIT_TEXT + 1u];
    if (M->lines++ >= 400u) return;
    uint32_t k = t_add(t, t_add(t, 0u, a), b);
    t[k++] = '\n';
    int fd = (int)cs_sc3(CS_NR_OPEN, (long)KIT_LOG, CS_O_LOGAPPEND, 0644);
    if (fd < 0) return;
    cs_sc3(CS_NR_WRITE, fd, (long)t, (long)k);
    cs_sc3(CS_NR_CLOSE, fd, 0, 0);
}
static void four(const char *tag, uint32_t at) { cs_log(KIT_LOG, tag, byte(at) << 24 | byte(at + 1u) << 16 | byte(at + 2u) << 8 | byte(at + 3u)); }

/* ---------------- from one set of numbers to the other ---------------- */
static int all_are(uint32_t at, const uint8_t *want, uint32_t n)
{
    for (uint32_t i = 0u; i < n; i++) if (byte(at + i) != want[i]) return 0;
    return 1;
}
static int which(uint32_t at) { return all_are(at + SECOND, SET2[0], 12u) ? 0 : all_are(at + SECOND, SET2[1], 12u) ? 1 : -1; }
static int numbers(void)
{
    int copy = which(COPY19), sent = which(SENT19);
    return copy < 0 || sent < 0 ? -1 : copy == sent ? copy : 2;
}
/* 0 = as in every 4.04 and nobody is using the sender; 1 = somebody is; from 2 on: not what this mod knows.
 * On the way back to Sony also while Motion Log records with the fast gyro: its list ends before page 6 and the sender stands there. */
static uint32_t not_ready(uint32_t want)
{
    static const uint8_t NONE_OF[4] = { 0, 0, 0, 0 };
    for (uint32_t i = 0u; i < LIST_6; i++) if (entry(i) != LIST_IS[i]) return 2u;
    if (!all_are(COPY19 + FIRST, SET1, 12u) || !all_are(SENT19 + FIRST, SET1, 12u)) return 3u;
    if (numbers() < 0) return 4u;
    if (entry(LIST_20) != LIST_IS[LIST_20]) return 2u;
    M->guest = !want && !entry(LIST_6) && sender() == 6u;
    if (!M->guest && (!entry(LIST_6) || sender() != PARKED)) return 1u;            /* Motion Log, or the camera has just started */
    if (!M->guest && entry(LIST_6) != LIST_IS[LIST_6]) return 2u;
    return all_are(COPY5 + CHOICE, NONE_OF, 4u) && all_are(SENT5 + CHOICE, NONE_OF, 4u) ? 0u : 5u;
}

/* The page has been handed out, and camera and chip have talked three times since. The sender then stands behind it, further behind when
 * Motion Log has just given its list back. If Sony's program wrote its old place over ours in the same moment, once more. */
static int arrived(uint32_t page, uint32_t now)
{
    volatile struct my *m = M;
    uint32_t c = page == 5u ? COPY5 + CHOICE : COPY19 + SECOND, s = page == 5u ? SENT5 + CHOICE : SENT19 + SECOND, at = sender();
    int same = at > page;
    for (uint32_t i = 0u; same && i < (page == 5u ? 4u : 12u); i++) same = byte(c + i) == byte(s + i);
    if (!same) {
        m->came = 0u;
        if (at != page && now - m->told > 50u) tell(page, now);
        return 0;
    }
    if (!m->came) m->came = m->pics + 1u;
    return m->pics + 1u - m->came >= 3u;
}

static void refuse(uint32_t why)
{
    if (M->refused == why) return;
    M->refused = why;
    cs_log(KIT_LOG, "wf_refused", why);
    for (uint32_t i = 0u; i < 12u; i += 4u) { four("  copy19", COPY19 + SECOND + i); four("  sent19", SENT19 + SECOND + i); four("  set1", COPY19 + FIRST + i); }
    four("  copy5", COPY5 + CHOICE);
    four("  sent5", SENT5 + CHOICE);
    for (uint32_t i = 0u; i < 7u; i++) cs_log(KIT_LOG, "  list", entry(i));
    cs_log(KIT_LOG, "  sender", sender());
}

static void lists_back(void)
{
    if (!M->guest) entry_put(LIST_6, LIST_IS[LIST_6]);
    entry_put(LIST_20, LIST_IS[LIST_20]);
}

static void change(uint32_t now)
{
    volatile struct my *m = M;
    uint32_t want = !m->leave && !m->tripped && !m->refused && S->cfg[CFG_MOTORS] == 1u, why;
    switch (m->stage) {
    case REST:
        m->in = numbers();
        if ((uint32_t)m->in == want) return;
        if (want && (!front() || (path_now() != 2u && path_now() != 8u) || finger())) return;       /* the calm ones only with a live picture, not in a recording */
        if (m->in < 0) { if (want) refuse(4u); return; }               /* not ours: hands off */
        why = not_ready(want);
        if (why == 1u) { if (!m->waits++) line("waiting for the sender", 0); return; }
        if (!why && want && m->runs++ >= 20u) why = 7u;                /* somebody puts Sony's numbers back again and again */
        if (why) { refuse(why); return; }
        m->waits = 0u;
        m->begun = now;
        entry_put(LIST_6, 0u);
        entry_put(LIST_20, 0u);
        for (uint32_t i = 0u; i < 12u; i++) put_byte(COPY19 + SECOND + i, SET2[want][i]);
        put_byte(COPY5 + CHOICE + 3u, 0x11u);
        if (which(COPY19) != (int)want || byte(COPY5 + CHOICE + 3u) != 0x11u) {        /* nothing has been told yet: everything back as it was */
            put_byte(COPY5 + CHOICE + 3u, 0u);
            for (uint32_t i = 0u; i < 12u; i++) put_byte(COPY19 + SECOND + i, byte(SENT19 + SECOND + i));
            lists_back();
            refuse(6u);
            return;
        }
        tell(5u, now);
        if (!m->tripped) m->shown_ms = now - 500u;                     /* the line on the screen changes at once */
        m->stage = FORCE;
        return;
    case FORCE:
        if (!arrived(5u, now)) return;
        tell(19u, now);
        m->stage = NUMBERS;
        return;
    case NUMBERS:
        if (!arrived(19u, now)) return;
        put_byte(COPY5 + CHOICE + 3u, 0u);
        tell(5u, now);
        m->stage = FREE;
        return;
    case FREE:
        if (!arrived(5u, now)) return;
        if (m->guest && entry(LIST_6)) m->guest = 0u;                  /* Motion Log's recording has ended meanwhile */
        m->told = now;
        if (!m->guest) park(now);                                      /* else it stands at 6 again, where Motion Log left it */
        m->stage = PARK;
        return;
    default:                                                           /* parked for five pictures: Sony's program has seen it */
        if (!m->guest && !parked()) { park(now); return; }
        if (now - m->told < 80u) return;
        lists_back();
        m->stage = REST;
        m->in = numbers();
        m->most = m->n = 0u;
        if (!m->tripped) m->shown_ms = now - 500u;
        cs_log(KIT_LOG, m->in == 1 ? "wf_calm_numbers_in ms" : m->in ? "wf_unknown_numbers" : "wf_sony_numbers_in ms", now - m->begun);
        if (m->leave) say(2u * NOTE_MS, "SONY MOTORS AGAIN - NOW SWITCH THE MOD OFF", 0);
        else if (!S->cfg[CFG_SHOW] && !m->tripped) say(NOTE_MS, m->in == 1 ? "CALM MOTORS" : "SONY MOTORS", 0);
        return;
    }
}

/* ---------------- what the sensor does ---------------- */
static uint32_t root(uint32_t v)
{
    uint32_t r = 0u, b = 1u << 30;
    while (b > v) b >>= 2;
    for (; b; b >>= 2) { if (v >= r + b) { v -= r + b; r = (r >> 1) + b; } else r >>= 1; }
    return r;
}
static int within(int v, int most) { return v > most ? most : v < -most ? -most : v; }

/* The chip's packets; says which ones are new. The check is Sony's own (all half-words together give 0x0f0f); see motion_log.c. */
static uint32_t fetch(uint32_t w[4][32])
{
    volatile struct my *m = M;
    uint32_t what = 0u;
    for (uint32_t k = 0u; k < 4u; k++) {
        uint32_t sum = 1u, x = 0u;
        for (uint32_t i = 0u; i < 32u; i++) {
            x ^= w[k][i] = rd32(m->packets + 0x9b0u + 128u * k + 4u * i);
            sum = (sum ^ w[k][i]) * 0x01000193u;
        }
        if (sum == m->sum[k] || ((x ^ x >> 16) & 0xffffu) != 0x0f0fu) continue;
        if (w[k][31] >> 16 == m->tail[k] && m->maybe[k] != sum) { m->maybe[k] = sum; continue; }       /* maybe half old: only if it stays */
        m->sum[k] = sum;
        m->tail[k] = w[k][31] >> 16;
        what |= 1u << k;
    }
    return what;
}
static int half(const uint32_t *w, uint32_t at) { const uint8_t *q = (const uint8_t *)w; return (int16_t)(q[at] << 8 | q[at + 1u]); }

/* The swing: turn of the sensor, real minus wanted, once per picture. These six terms leave nothing of slow movement, half of 15 and
 * of 27 swings a second, and make 16.6 of what swings 22 times. The corner of a photo (21.6 mm from the middle) then goes
 * root(sum / 32) / 100 pixels to and fro: a step is 0.1831 um at 47.35 mm, a pixel 5.9 um. In six clips of the real camera
 * (t/wobfix/meter4.py): 0.3 to 2.8 without the wobble; with it 8 and 10 in the middle, up to 20. */
static void swing(int e, uint32_t now)
{
    volatile struct my *m = M;
    int y = within((e - m->x[5] - 4 * (m->x[0] - m->x[4]) + 5 * (m->x[1] - m->x[3])) / 6, 5000);
    if (now - m->seen > 200u) m->n = 0u;
    m->seen = now;
    for (uint32_t i = 5u; i; i--) m->x[i] = m->x[i - 1u];
    m->x[0] = e;
    if (!m->n) { for (uint32_t i = 0u; i < WIN; i++) m->sq[i] = 0u; m->all = 0u; m->valid = 0u; }
    uint32_t i = m->n++ & (WIN - 1u), q = m->n > 34u ? (uint32_t)(y * y) : 0u;        /* half a second of rest after every interruption */
    m->all += q - m->sq[i];
    m->sq[i] = q;
    if (m->n < 34u + WIN || (m->n & 15u)) return;
    m->px = root(m->all >> 5);
    m->valid = 1u;
    if (m->px > m->most) m->most = m->px;
    if (m->px > m->l_most) m->l_most = m->px;
    m->l_sum += m->px;
    m->l_n++;
}

/* A buzz: of the last four places, 240 a second, a - 3b + 3c - d. That is 8 times the size of anything that changes sides from one to
 * the next. Only when none of the four is missing: about one packet in fifty is, and then the wobble itself would look like a buzz. */
static void buzzing(uint32_t what)
{
    volatile struct my *m = M;
    uint32_t last = 0u, first = 0u, runs = 0u, n = 0u;
    for (uint32_t k = 0u; k < 4u; k++) {
        if (!(what >> k & 1u)) continue;
        n++;
        if (!(what >> ((k + 1u) & 3u) & 1u)) { last = k; runs++; }
        if (!(what >> ((k + 3u) & 3u) & 1u)) first = k;
    }
    m->chain = runs != 1u ? 0u : m->chain && first == ((m->last + 1u) & 3u) ? m->chain + n : n;
    m->last = last;
    if (m->chain < 4u) return;
    for (uint32_t a = 0u; a < 2u; a++) {
        int y = within(m->at[(last + 1u) & 3u][a] - 3 * m->at[(last + 2u) & 3u][a] + 3 * m->at[(last + 3u) & 3u][a] - m->at[last][a], 8000);
        m->bs[a] += (uint32_t)(y * y);
    }
    if (++m->bn < WIN) return;
    m->buzz = root((m->bs[0] > m->bs[1] ? m->bs[0] : m->bs[1]) >> 5) * 23u / 100u;
    m->bn = m->bs[0] = m->bs[1] = 0u;
    m->bad = m->buzz > 70u ? m->bad + 1u : 0u;
    if (m->buzz > m->l_buzz) m->l_buzz = m->buzz;
}

static void back_to_sony(const char *why)
{
    M->tripped = 1u;
    line("back to Sony: ", why);
    say(2u * NOTE_MS, why, " - BACK TO SONY MOTORS");
    M->shown_ms = cs_now_ms() + NOTE_MS;
}

static uint32_t t_tenth(char *t, uint32_t k, uint32_t v) { return t_num(t, t_add(t, t_num(t, k, v / 10u), "."), v % 10u); }
static uint32_t t_sign(char *t, uint32_t k, int v) { return t_num(t, v < 0 ? t_add(t, k, " -") : t_add(t, k, " "), (uint32_t)(v < 0 ? -v : v)); }

/* "calm most 0.8 mean 0.4 px, place 12 -30 um, buzz 0.6" */
static void ten_seconds(void)
{
    volatile struct my *m = M;
    char t[KIT_TEXT];
    uint32_t k = t_add(t, 0u, m->in == 1 ? "calm most " : m->in ? "other most " : "sony most ");
    k = t_tenth(t, k, (m->l_most + 5u) / 10u);
    k = t_tenth(t, t_add(t, k, " mean "), (m->l_sum / m->l_n + 5u) / 10u);
    k = t_add(t, k, " px, place");
    for (uint32_t a = 0u; a < 2u; a++) k = t_sign(t, k, m->l_k ? m->l_at[a] / (int)m->l_k * 183 / 1000 : 0);
    (void)t_tenth(t, t_add(t, k, " um, buzz "), m->l_buzz);
    line(t, 0);
    m->l_n = m->l_sum = m->l_most = m->l_buzz = m->l_k = 0u;
    m->l_at[0] = m->l_at[1] = 0;
}

static void measure(uint32_t now, uint32_t w[4][32], uint32_t what)
{
    volatile struct my *m = M;
    uint32_t path = path_now(), code;
    if (!what) return;
    if (!front() || (path != 2u && path != 8u && path != 9u) || m->stage != REST || S->down & BIT(K_S2)) {
        m->n = m->valid = m->bn = m->bs[0] = m->bs[1] = m->bad = m->chain = 0u;
        m->seen = now;
        return;
    }
    for (uint32_t k = 0u; k < 4u; k++) for (uint32_t a = 0u; what >> k & 1u && a < 2u; a++) {
        m->at[k][a] = half(w[k], 0x30u + 2u * a);
        m->l_at[a] += m->at[k][a];
        if (a) m->l_k++;
    }
    buzzing(what);
    /* packet 1: wanted turn at 0x48, real one at 0x4c. A fast record can lie there (its second place: from 0x34 on, as many as byte 5 says) */
    if (what & 2u && ((const uint8_t *)w[1])[5] <= 10u) swing((half(w[1], 0x4cu) & 0xffff) - (half(w[1], 0x48u) & 0xffff), now);
    if (what & 8u) {
        code = ((const uint8_t *)w[3])[0x1d];                          /* the chip's motor protection; 0 = nothing */
        if (code != m->code) {
            note_down("wf_protection", code);
            m->code = code;
            if (code && m->in == 1 && !m->tripped) back_to_sony("MOTOR PROTECTION");
        }
    }
    if (m->bad >= 3u && m->in == 1 && !m->tripped) back_to_sony("BUZZ");
    if (m->l_n >= 38u) ten_seconds();
}

static void show(uint32_t now)
{
    volatile struct my *m = M;
    uint32_t path = path_now(), box = shared()->shown, k;
    char t[KIT_TEXT];
    if (!S->cfg[CFG_SHOW] || !front() || (int32_t)(now - m->shown_ms) < 500 || (box && box != KIT_BOX)) return;
    if (path != 2u && path != 8u && path != 9u) return;
    m->shown_ms = now;
    if (m->leave) return;
    if (m->stage != REST) k = t_add(t, 0u, now - m->begun < 3000u ? "ONE MOMENT" : "WAITING FOR THE STABILISER");
    else if (now - m->seen > 1000u) k = t_add(t, 0u, "NO NUMBERS IN THIS MODE");
    else {
        k = m->valid ? t_add(t, t_tenth(t, 0u, (m->px + 5u) / 10u), " PX") : t_add(t, 0u, "MEASURING");
        if (m->most) k = t_tenth(t, t_add(t, k, "   MOST "), (m->most + 5u) / 10u);
        k = t_add(t, k, m->in == 1 ? "   CALM" : m->in ? "   OTHER NUMBERS" : "   SONY");
        if (m->refused) k = t_add(t, k, " (CALM REFUSED)");
        else if (m->tripped) k = t_add(t, k, " (WENT BACK)");
    }
    (void)k;
    say(1500u, t, 0);
}

/* ---------------- the kit's calls ---------------- */
static uint32_t kit_begin(void)
{
    volatile struct my *m = M;
    m->packets = view_mem(PA_PACKETS, 0x1000u);
    m->set = view_rw(PA_SET, SET_BYTES);
    m->place = view_rw(PA_PLACE, 0x1000u);
    m->list = view_rw(PA_LIST, 0x1000u);
    m->cfg = S->cfg[CFG_MOTORS];
    m->seen = m->shown_ms = cs_now_ms();
    if (m->packets && m->set && m->place && m->list) return 0u;
    unview(&m->packets, 0x1000u);
    unview(&m->set, SET_BYTES);
    unview(&m->place, 0x1000u);
    unview(&m->list, 0x1000u);
    return 0x8fu;                                                      /* "Wobble Fix: no start" */
}
static uint32_t kit_ui(uint32_t w, uint32_t a) { (void)w; (void)a; return 1u; }
static int kit_hello(void) { return 1; }

static void kit_step(uint32_t now)
{
    volatile struct my *m = M;
    uint32_t w[4][32], what = fetch(w);
    m->pics += what & 1u;
    if (m->cfg != S->cfg[CFG_MOTORS]) { m->cfg = S->cfg[CFG_MOTORS]; m->refused = m->tripped = m->most = m->n = m->waits = m->runs = 0u; }
    change(now);
    measure(now, w, what);
    show(now);
}

static void kit_end(void)
{
    volatile struct my *m = M;
    unview(&m->packets, 0x1000u);
    unview(&m->set, SET_BYTES);
    unview(&m->place, 0x1000u);
    unview(&m->list, 0x1000u);
}

/* ON and OFF, from the loader (kit_life in lab_kit.S) */
__attribute__((used, visibility("hidden"))) void kit_start(int on, uint32_t rec)
{
    int mine = S->magic == KIT_MAGIC && S->on;
    if (on) {
        if (mine) M->leave = 0u;                                       /* it never went: go on */
        else kit_start_by_itself(1, rec);
        return;
    }
    (void)mod_off_again(rec, KIT_NAME, HERE);
    if (mine) {
        uint32_t from = cs_now_ms();
        M->leave = 1u;
        __sync_synchronize();
        while ((M->stage != REST || M->in > 0) && cs_now_ms() - from < 1500u) cs_sleep_ms(10);
        if (M->stage != REST || M->in > 0) {                           /* no picture, so the chip cannot be told now. The thread stays and does it */
            cs_log(KIT_LOG, "wf_off_waits", M->stage);
            (void)mod_off_kept(rec, KIT_NAME, KIT_NAME ": leave the menu", HERE);
            return;
        }
    }
    kit_start_by_itself(0, rec);
}
