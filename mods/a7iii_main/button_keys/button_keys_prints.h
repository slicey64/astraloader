/* SPDX-License-Identifier: GPL-3.0-only */
/* Written by build_button_keys.py --prints: checksums (FNV-1a) of what this mod relies on. */
#define BK_FN_PRINTS \
    0x7a580666u /* Event::Event(ulong id, uchar type, uchar dest) */, \
    0x44c16fd0u /* EventManager::push(Event*, bool) */, \
    0x5ea013f3u /* operator new */, \
    0x33906502u /* pthread_create */, \
    0x0d0a8c6fu /* pthread_detach */, \
    0xa24348feu /* GraphicsEngine::getInstance() */, \
    0x2852df50u /* GraphicsEngine::postRender() (checked, never called) */, \
    0x4b2179edu /* current canvas */, \
    0xdc814023u /* set scissor */, \
    0xfb34b361u /* begin scene */, \
    0x39676719u /* end scene */, \
    0x80e57ceau /* GraphicsContext3DOGL::fillRect */, \
    0x28f51d6du /* "is a full repaint wanted" (checked, never called) */, \
    0xd297600fu /* "one full repaint done" (checked, never called) */, \
    0xeb02e3b7u /* inside InfraInput::GetEventStatus: how it looks a button up (checked, never called) */, \
    0x968df2e4u /* CmnForUseMultipleViewStatus::getMenuExistenceStatus() (checked: it uses the word below) */, \
    0xa52877b8u /* CmnViewModelWrpStlRecCapture::captureStatus(): 0 = no photo is being taken */, \
    0x72a2760bu /* WrapperSettingUtil::getCustomKeyBackupVal(int photo setting, int movie setting) */
#define BK_PUSH_TAIL 0x1f29a0adu   /* its bytes 4..15 */
#define FS_A_END 0x21acu
#define FS_A_FP 0x29a2474eu
#define FS_B_AT 0x21d0u
#define FS_B_FP 0xc5884c7cu
#define FS_C_AT 0x2684eu
#define FS_C_FP 0x988f734bu
#define RL_A_END 0x15c8u
#define RL_A_FP 0x64c32093u
#define RL_B_AT 0x1604u
#define RL_B_FP 0xf110b6ecu
