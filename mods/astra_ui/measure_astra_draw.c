/* Host-only renderer enumeration. Compile with measure_astra_draw.py. */
#include "astra_ui.h"
#include <stdio.h>
#include <stdlib.h>

struct sample { unsigned count; };
struct peak { unsigned count, tab, row, flags, value, binding; };
static uint32_t meas_usb_seed;
uint32_t astra_usb_seed(const struct astra_state *s) { (void)s; return meas_usb_seed; }

/* Stress the private adapter with long labels, including all Fn slots. */
static uint32_t mock_count(void) { return 12; }
static int mock_info(uint32_t i, struct astra_mod_info *out)
{
    if (i>=12u) return 0;
    for (unsigned k=0; k<31u; ++k) out->name[k]= i ? 'W' : "AstraUI"[k%7u];
    out->name[i ? 31u : 7u]=0; out->flags=ASTRA_MOD_ENABLED; out->sub_count=2;
    return 1;
}
static int mock_sub(uint32_t i, uint32_t j, struct astra_sub_info *out)
{
    (void)i; (void)j;
    for (unsigned k=0; k<31u; ++k) out->label[k]='W';
    out->label[31]=0; out->value=7u; out->count=16u; return 1;
}
static int mock_one(uint32_t i) { (void)i; return 1; }
static int mock_set(uint32_t i, uint32_t j, uint32_t v)
{ (void)i; (void)j; (void)v; return 1; }

static void measure(void *canvas, const struct astra_color *color, const struct astra_rect *r)
{
    struct sample *sample=(struct sample *)canvas;
    if (!color || !r || r->x<0 || r->y<0 || r->w<1 || r->h<1 ||
        r->x+r->w>640 || r->y+r->h>480 || ++sample->count>1900u) {
        fprintf(stderr,"Invalid rectangle or command budget exceeded\n"); exit(1);
    }
}

static unsigned count(const struct astra_state *s)
{
    struct sample sample={0};
    unsigned result=astra_draw(s,&sample,measure);
    if (result!=sample.count || result>=1900u) {
        fprintf(stderr,"Renderer exceeded its command budget\n"); exit(1);
    }
    return sample.count;
}

static void record(struct peak *p, const struct astra_state *s, unsigned flags,
                   unsigned value, unsigned binding)
{
    unsigned n=count(s);
    if (n>p->count) {
        p->count=n; p->tab=s->tab; p->row=s->row; p->flags=flags;
        p->value=value; p->binding=binding;
    }
}

static void print_peak(const char *name, const struct peak *p)
{
    printf("%s max=%u tab=%u row=%u flags=0x%x value=%u binding=%u\n",
           name,p->count,p->tab,p->row,p->flags,p->value,p->binding);
}

int main(void)
{
    struct astra_state s={0};
    struct peak live={0}, menu={0}, fn={0}, tabs[ASTRA_TABS]={{0}};
    static const uint32_t values[]={0,1,8,10,88,125,800,888,1234,8888,359999,0xffffffffu};
    s.active=1;
    astra_registry_init(&s);
    s.usb=1; s.opacity=2u | (1u<<16); /* Stock USB bypass */
    if (count(&s)) return 1;
    struct peak usb_custom={0};
    s.valid=ASTRA_VALID_BATTERY; s.battery_pct=84;
    for (unsigned theme=0; theme<ASTRA_THEME_COUNT; ++theme)
    for (unsigned phase=0; phase<19u; ++phase) {
        s.opacity=2u | (theme<<8);
        s.tick_ms=phase*512u;
        meas_usb_seed=(phase << 17) ^ (phase * 73u);
        s.pet_style=(phase&3u) | ((phase%5u)<<4) | (((phase+1u)%7u)<<8);
        record(&usb_custom,&s,theme,phase,0);
    }
    if (!usb_custom.count) return 1;
    print_peak("USB_CUSTOM",&usb_custom);
    s.usb=0; s.opacity=2u; s.active=0;
    if (count(&s)) return 1;
    s.active=1; s.view=ASTRA_LIVE;
    for (unsigned mode=0; mode<3; ++mode)
    for (unsigned grid=0; grid<4; ++grid)
    for (unsigned flags=0; flags<16; ++flags)
    for (unsigned vi=0; vi<sizeof(values)/sizeof(values[0]); ++vi)
    for (unsigned profile=0; profile<3; ++profile) {
        s.mode=mode==2 ? 0 : mode;
        s.valid=profile==0 ? 0u : 1023u;
        if (mode==2) s.valid &= ~ASTRA_VALID_MODE;
        s.grid=grid; s.waveform=flags&1u; s.ev_meter=(flags>>1)&1u;
        s.red_frame=(flags>>2)&1u; s.recording=(flags>>3)&1u;
        s.opacity=2; s.iso=values[vi]; s.shutter_num=profile==2 ? values[vi] : 1u;
        s.shutter_den=values[vi] ? values[vi] : 1u;
        s.aperture_tenths=values[vi]; s.battery_pct=values[vi];
        s.sd_seconds=values[vi]; s.rec_seconds=values[vi]; s.ev_tenths=profile==2 ? -30 : 30;
        for (unsigned i=0; i<ASTRA_WAVE_BINS; ++i)
            s.wave[i]=profile==1 ? (uint8_t)(i*5u) : 255u;
        record(&live,&s,flags | grid<<4 | mode<<6,values[vi],profile);
    }
    s.view=ASTRA_MENU;
    for (unsigned tab=0; tab<ASTRA_TABS; ++tab) {
        s.tab=tab;
        unsigned rows=astra_registry_count(&s,tab);
        for (unsigned row=0; row<(rows ? rows : 1u); ++row)
        for (unsigned flags=0; flags<128; ++flags) {
            s.row=row; s.grid=flags&3u; s.waveform=(flags>>2)&1u;
            s.red_frame=(flags>>3)&1u; s.ev_meter=(flags>>4)&1u; s.opacity=(flags>>5)&3u;
            unsigned n=count(&s);
            if (n>tabs[tab].count) record(&tabs[tab],&s,flags,0,0);
            if (n>menu.count) record(&menu,&s,flags,0,0);
        }
    }
    /* System rows can show any assigned label. Exercise every registry binding. */
    s.tab=ASTRA_SYSTEM;
    for (unsigned bt=0; bt<ASTRA_TABS; ++bt)
    for (unsigned br=0; br<astra_registry_count(&s,bt); ++br) {
        unsigned binding=1u+(bt<<8)+br;
        for (unsigned i=0; i<ASTRA_FN_SLOTS; ++i) s.fn_slots[i]=binding;
        for (unsigned i=0; i<4; ++i) s.custom_buttons[i]=binding;
        for (unsigned row=0; row<astra_registry_count(&s,ASTRA_SYSTEM); ++row) {
            s.row=row;
            unsigned n=count(&s);
            if (n>tabs[ASTRA_SYSTEM].count) record(&tabs[ASTRA_SYSTEM],&s,0,0,binding);
            if (n>menu.count) record(&menu,&s,0,0,binding);
        }
        s.view=ASTRA_FN;
        for (unsigned slot=0; slot<ASTRA_FN_SLOTS; ++slot) {
            s.fn_slot=slot;
            record(&fn,&s,slot,0,binding);
        }
        s.view=ASTRA_MENU;
    }
    const struct astra_mod_provider api={ASTRA_PROVIDER_MAGIC,1,sizeof(api),mock_count,
        mock_info,mock_sub,mock_one,mock_set,mock_one};
    if (!astra_registry_bind(&s,&api)) return 1;
    for (unsigned i=0; i<ASTRA_FN_SLOTS; ++i) s.fn_slots[i]=0x80000002u;
    for (unsigned i=0; i<4u; ++i) s.custom_buttons[i]=0x80000002u;
    struct peak mock_menu={0}, mock_fn={0};
    s.view=ASTRA_MENU;
    for (unsigned tab=ASTRA_MODS; tab<=ASTRA_SYSTEM; ++tab) {
        s.tab=tab;
        for (unsigned row=0; row<astra_registry_count(&s,tab); ++row) {
            s.row=row; record(&mock_menu,&s,0,0,0);
        }
    }
    s.view=ASTRA_FN;
    for (unsigned slot=0; slot<ASTRA_FN_SLOTS; ++slot) {
        s.fn_slot=slot; record(&mock_fn,&s,0,0,0);
    }
    print_peak("MOCK_MODS_MENU",&mock_menu); print_peak("MOCK_MODS_FN",&mock_fn);
    struct peak rail={0}, group={0}, photo_grp={0}, mods_grp={0}, options={0}, pet={0}, pack={0};
    s.view=ASTRA_MENU;
    for (unsigned theme=0; theme<ASTRA_THEME_COUNT; ++theme)
    for (unsigned tab=0; tab<ASTRA_TABS; ++tab)
    for (unsigned row=0; row<12u; ++row) {
        s.opacity=2u | (theme<<8); s.tab=tab; s.row=row;
        s.rail_focus=1u; s.rail_tab=tab; s.popup=0u; record(&rail,&s,0,0,0);
        s.rail_focus=0u; s.popup=ASTRA_POP_GROUP; s.group=3u; s.popup_tab=ASTRA_SETTINGS;
        s.popup_sel=5u; s.popup_first=0u; record(&group,&s,0,0,0);
        s.popup=ASTRA_POP_GROUP; s.group=1u; s.popup_tab=ASTRA_CAMERA; s.mod_detail=0u;
        s.popup_sel=0u; s.popup_first=0u; record(&photo_grp,&s,0,0,0);
        s.popup=ASTRA_POP_GROUP; s.group=4u; s.popup_tab=ASTRA_MODS; s.mod_detail=0u;
        s.popup_sel=0u; s.popup_first=0u; record(&mods_grp,&s,0,0,0);
        s.popup=ASTRA_POP_OPTIONS; s.popup_tab=ASTRA_VIDEO; s.popup_row=1u;
        s.popup_count=27u;
        for (unsigned k=0; k<27u; ++k) { s.option_value[k]=k; s.option_locked[k]=(uint8_t)(k&1u); }
        for (unsigned k=0; k<27u; ++k) {
            s.popup_sel=k; s.popup_first=k>=ASTRA_POP_ROWS ? k-ASTRA_POP_ROWS+1u : 0u;
            record(&options,&s,0,0,0);
        }
        s.popup=ASTRA_POP_PET; s.popup_sel=s.popup_first=0u;
        s.pet_enabled=1u; s.pet_hunger=s.pet_happiness=100u; s.pet_photos=0xffffffffu;
        record(&pet,&s,0,0,0);
        for (unsigned kind=1u; kind<=2u; ++kind) {
            s.popup=ASTRA_POP_PACK; s.popup_tab=ASTRA_LOOK; s.popup_row=kind;
            s.popup_count=9u;
            for (unsigned k=0u; k<9u; ++k) {
                s.popup_sel=k; s.popup_first=k>=ASTRA_PACK_ROWS ? k-ASTRA_PACK_ROWS+1u : 0u;
                record(&pack,&s,kind,k,0);
            }
        }
    }
    print_peak("RAIL",&rail); print_peak("CATEGORY_GROUP",&group);
    print_peak("PHOTO_GROUP",&photo_grp); print_peak("MODS_GROUP",&mods_grp);
    print_peak("CATEGORY_OPTIONS",&options); print_peak("PET",&pet); print_peak("PACK_SUBMENU",&pack);
    s.popup=0u; s.rail_focus=0u;
    print_peak("LIVE",&live); print_peak("MENU",&menu); print_peak("FN",&fn);
    for (unsigned tab=0; tab<ASTRA_TABS; ++tab) print_peak("MENU_TAB",&tabs[tab]);
    puts("PASS bounds, inactive/USB bypass, 1900-command ceiling");
    return 0;
}
