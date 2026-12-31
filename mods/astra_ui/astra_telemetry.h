#ifndef ASTRA_TELEMETRY_H
#define ASTRA_TELEMETRY_H
#include "astra_ui.h"

enum {
    ASTRA_FW_GRAPHICS = 1u,
    ASTRA_FW_WIDGET = 2u,
    ASTRA_FW_PEND = 4u,
    ASTRA_FW_RECORD = 8u,
    ASTRA_FW_MODE = 16u,
    ASTRA_FW_PLAYBACK = 32u,
    ASTRA_FW_REQUIRED = ASTRA_FW_GRAPHICS | ASTRA_FW_WIDGET | ASTRA_FW_PEND
};

/* Cached Sony CmnViewProcessDataMgr setting slots (40 verified ILCE-7M3 FW 4.04 ProcIds). */
enum {
    /* Video Tab (slots 0..11) */
    ASTRA_SONY_MFMT = 0,   /* 0x007 MovieFileFormat */
    ASTRA_SONY_MREC,       /* 0x008 MovieRecordingSetting */
    ASTRA_SONY_MEXP,       /* 0x035 MovieExpoMode */
    ASTRA_SONY_PROXY,      /* 0x1df ProxyRecording */
    ASTRA_SONY_AUDIO_REC,  /* 0x03c MovieAudioRec */
    ASTRA_SONY_AUDIO,      /* 0x03d MovieAudioRecordingLevel (0..31) */
    ASTRA_SONY_AUDIO_OUT,  /* 0x03e MovieAudioOutputTiming */
    ASTRA_SONY_WIND,       /* 0x03f MovieWindNoiseReduction */
    ASTRA_SONY_SLOWSHT,    /* 0x03b MovieAutoSlowShutter */
    ASTRA_SONY_STEADY_M,   /* 0x039 MovieSteadyShot */
    ASTRA_SONY_AF_SPEED,   /* 0x13c AfDriveSpeedMovie */
    ASTRA_SONY_AF_TRACK,   /* 0x016 AfTrackingSpeed */
    /* Photo Tab (slots 12..28) */
    ASTRA_SONY_SQUAL,      /* 0x004 StlImageQuality */
    ASTRA_SONY_RAW_TYPE,   /* 0x1c0 RawFileType */
    ASTRA_SONY_ASPECT,     /* 0x003 StlImageAspectRatio */
    ASTRA_SONY_FMODE,      /* 0x011 FocusMode */
    ASTRA_SONY_FAREA,      /* 0x012 FocusArea */
    ASTRA_SONY_FACE,       /* 0x02f FaceDetection / Eye AF */
    ASTRA_SONY_SUBJECT,    /* 0x22a FaceEyeDetectTarget */
    ASTRA_SONY_DRIVE,      /* 0x009 DriveMode */
    ASTRA_SONY_METER,      /* 0x024 MeteringMode */
    ASTRA_SONY_SILENT,     /* 0x037 SilentShutter */
    ASTRA_SONY_EFCS,       /* 0x05a FrontCurtainShutter */
    ASTRA_SONY_STEADY_S,   /* 0x124 SteadyShot (Still IBIS) */
    ASTRA_SONY_APSC,       /* 0x215 APSCSizeCrop (fixed from 0x214) */
    ASTRA_SONY_ISO,        /* 0x019 ISOSensitivity */
    ASTRA_SONY_HI_ISO_NR,  /* 0x02b HighISONR */
    ASTRA_SONY_LONG_NR,    /* 0x02a LongExposureNR */
    ASTRA_SONY_AUTO_REV,   /* 0x044 AutoReview */
    /* Look Tab (slots 29..33) */
    ASTRA_SONY_PP,         /* 0x13f PictureProfile */
    ASTRA_SONY_CSTYLE,     /* 0x028 CreativeStyle */
    ASTRA_SONY_GAMMA,      /* 0x19c SLogDispAssist */
    ASTRA_SONY_CSPACE,     /* 0x03a StillColorSpace */
    ASTRA_SONY_DRO,        /* 0x027 DRO/AutoHDR (read-only) */
    /* Setup Hardware Controls (slots 34..40) */
    ASTRA_SONY_PEAK_LVL,   /* 0x047 PeakingLevel */
    ASTRA_SONY_PEAK_COL,   /* 0x048 PeakingColor */
    ASTRA_SONY_ZEBRA,      /* 0x111 Zebra */
    ASTRA_SONY_POWERSAVE,  /* 0x0b1 StartPowerSave */
    ASTRA_SONY_TOUCH_OP,   /* 0x107 TouchOperation */
    ASTRA_SONY_REC_MEDIA,  /* 0x0c5 RecordingMedia */
    ASTRA_SONY_FINDER_LCD, /* 0x053 FinderLcd */
    ASTRA_SONY_COUNT
};

/* Live View top-bar velocity-adaptive value transition channels. */
enum {
    ASTRA_ANIM_SHUTTER = 0,
    ASTRA_ANIM_APERTURE,
    ASTRA_ANIM_ISO,
    ASTRA_ANIM_FPS,
    ASTRA_ANIM_COUNT
};

unsigned astra_telemetry_init(struct astra_state *s);
int astra_telemetry_playback(struct astra_state *s);
int astra_telemetry_menu_open(struct astra_state *s);
int astra_telemetry_playback_poll(struct astra_state *s, uint32_t now);
void astra_telemetry_poll(struct astra_state *s, uint32_t now);
void astra_telemetry_poll_battery(struct astra_state *s, uint32_t now);
void astra_telemetry_request(struct astra_state *s);
void astra_telemetry_wake(struct astra_state *s, uint32_t now);
void astra_telemetry_pace(struct astra_state *s, uint32_t now);
void astra_telemetry_keepalive(struct astra_state *s, uint32_t now, int want_awake);
void astra_telemetry_note_timing(struct astra_state *s, uint32_t draw_ms, uint32_t gap_ms);
uint32_t astra_telemetry_max_draw_ms(const struct astra_state *s);
uint32_t astra_telemetry_max_gap_ms(const struct astra_state *s);
void astra_telemetry_stop(struct astra_state *s);

/* Native Sony settings bridge (safe UI-thread access + async settle refresh). */
int astra_sony_get(const struct astra_state *s, unsigned slot, int32_t *out, int *grayed);
int astra_sony_step(struct astra_state *s, unsigned slot, int direction);
unsigned astra_sony_options(const struct astra_state *s, unsigned slot,
                            uint32_t values[32], uint8_t locked[32], unsigned *selected);
int astra_sony_select(struct astra_state *s, unsigned slot, uint32_t value);
uint32_t astra_sony_fps(const struct astra_state *s);
void astra_shutter_sync_reset(struct astra_state *s);

/* Live View value transitions & 3-frame integer ease-out menu focus indicator. */
unsigned astra_anim_ease(const struct astra_state *s, unsigned kind, int *dir_out, int *amp_out);
void astra_menu_focus_step(struct astra_state *s);
void astra_menu_focus_pos(const struct astra_state *s, int *rail_y, int *fx, int *fy);
int astra_menu_focus_animating(const struct astra_state *s);
const struct astra_theme *astra_custom_theme_ro(const struct astra_state *s);
#endif
