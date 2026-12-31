/* SPDX-License-Identifier: GPL-3.0-only */
/* lab_kit_table.h - what of Sony's libraries the mods on lab_kit.h use. ILCE-7M3, firmware 4.04, addresses for the reference
 * bases of reference_layout_ilce7m3.txt (libObj.so 0x062c0000, viewUnified2.so 0x1436c000, libInfraFsys.so 0x04c50000); the
 * loader (RLC1) moves every word to where the library is. F = a function: its first bytes are compared before anything runs
 * (lab_kit_prints.h, written by lab_kit_build.py --prints). D = data. Read by the C code and by the assembler. */
#ifndef LAB_KIT_TABLE_H
#define LAB_KIT_TABLE_H

#define KIT_T_BASE(F, D) \
    F(EV_CTOR,        0x06b229dd) /* Event::Event(ulong id, uchar type, uchar dest) */ \
    F(EV_PUSH,        0x06b23f89) /* EventManager::push(Event*, bool) */ \
    F(NEW,            0x063c0a54) /* operator new */ \
    F(PTHREAD_CREATE, 0x063c430c) \
    F(PTHREAD_DETACH, 0x063c1d7c) \
    F(GE_INST,        0x068a1079) /* GraphicsEngine::getInstance() */ \
    F(POSTRENDER,     0x068a1427) /* GraphicsEngine::postRender() (checked, never called) */ \
    F(CANVAS,         0x068cdfb1) /* current canvas */ \
    F(SCISSOR,        0x068d1fb5) \
    F(BEGIN,          0x068d20e9) /* begin scene */ \
    F(END,            0x068d211f) /* end scene */ \
    F(FILLRECT,       0x06ad2345) /* GraphicsContext3DOGL::fillRect */ \
    F(PAINT_ASK,      0x068d4ca9) /* "is a full repaint wanted" (checked, never called) */ \
    F(PAINT_DONE,     0x068d4cc1) /* "one full repaint done" (checked, never called) */ \
    F(KEY_LOOKUP,     0x06b44341) /* inside InfraInput::GetEventStatus: how it looks a button up (checked, never called) */ \
    F(MENU_OPEN,      0x1465efcd) /* CmnForUseMultipleViewStatus::getMenuExistenceStatus() (checked: it uses VIEW_SLOT) */ \
    F(CAPTURE,        0x1474951d) /* CmnViewModelWrpStlRecCapture::captureStatus(): 0 = no photo is being taken */ \
    F(CUSTOM_KEY,     0x1465be29) /* WrapperSettingUtil::getCustomKeyBackupVal(int photo setting, int movie setting) */ \
    D(EV_MGR,         0x075e88b8) /* EventManager* */ \
    D(PAINT_N,        0x075b3430) /* the counter of wanted full repaints, one byte */ \
    D(INPUT,          0x075e8d04) /* InfraInput* */ \
    D(VIEW_SLOT,      0x14c54c88) /* pointer to Sony's word for what lies over the live view */

#if KIT_USE_FILES
#define KIT_T_FILES(F, D) \
    F(FS_OPEN,        0x04c6bfe5) /* Fsys_Open(path, &handle, flags): 1 = read, 6 = write a new file; 0 = ok */ \
    F(FS_WRITE,       0x04c68811) /* Fsys_Write(handle, bytes, length): bytes written */ \
    F(FS_CLOSE,       0x04c683e9) \
    F(FS_MKDIR,       0x04c69ecd) \
    F(FS_FIRST,       0x04c694d9) /* Fsys_FindFirst(pattern, 0x80, buffer): 0 = found, 2 = nothing (more) */ \
    F(FS_NEXT,        0x04c69695) \
    F(FS_DRIVES,      0x04c67dd1) /* Fsys_GetMountDrives(): bit 0 = drive A */ \
    D(FS_TABLE,       0x04cf99b8) /* 26 pointers to the records of the drives; +0x954 = name of the device */
#else
#define KIT_T_FILES(F, D)
#endif

#if KIT_USE_CAMERA
#define KIT_T_CAMERA(F, D) \
    F(OBJ_HANDLE,     0x0666c55f) /* object handle by number (8 = camera, 5 = display) */ \
    F(MSG_CTOR,       0x063c303c) /* MWF::ObjMsg(uint, uint) */ \
    F(MSG_CTOR0,      0x063c2fd4) /* MWF::ObjMsg() */ \
    F(MSG_DTOR,       0x063c2838) \
    F(MSG_ADD,        0x063c4e18) /* ObjMsg::AddParam(uint, const Param&) */ \
    F(MSG_RELAY,      0x063c2fe0) /* ObjMsg::SetCommonRelayParam(uint, const Param&) */ \
    F(PINT_CTOR,      0x063c3b94) /* ParamStd<int>(int); each destructor follows its constructor */ \
    F(PINT_DTOR,      0x063c2190) \
    F(PUINT_CTOR,     0x063c6454) /* ParamStd<uint>(uint) */ \
    F(PUINT_DTOR,     0x063c0aec) \
    F(PBOOL_CTOR,     0x063c3ff0) /* ParamStd<bool>(bool) */ \
    F(PBOOL_DTOR,     0x063c7360) \
    F(PCHAR_CTOR,     0x063c6408) /* ParamStd<signed char>(signed char) */ \
    F(PCHAR_DTOR,     0x063c1494) \
    F(SEND_SYNC,      0x063c3764) /* ObjIf::IssueCommandSync(void*, ObjMsg*, ObjMsg*) */ \
    F(SEND_ASYNC,     0x063c0a98) /* ObjIf::IssueCommandAsync(void*, ObjMsg*) */ \
    F(AWAKE,          0x063d4445) /* InputService::reloadTimer_MSS_UI(): winds up the sleep timer */ \
    F(LIST_CTOR,      0x144c9230) /* list of values(0) */ \
    F(LIST_DTOR,      0x144c8b30) \
    F(MODEL,          0x144c9ff0) /* getModelInfo(model name, information, list, 0) */ \
    F(FIND,           0x144cd815) /* find an int in the list: the value is at +0x10 */ \
    F(SET_BIAS,       0x14638fed) /* CmnViewModelWrpCameraExposureBias: send (switch, step, value); nothing is stored */ \
    F(SET_AEL,        0x1461845d) /* CmnViewModelWrpCameraAel::setAel(0 = lock, 1 = off) */
#else
#define KIT_T_CAMERA(F, D)
#endif

#if KIT_USE_HISTO
#define KIT_T_HISTO(F, D) \
    F(MODEL_BY_ID,    0x06b2aa2f) /* model manager: holder of a model by its id */ \
    F(ID_GET,         0x063c4be4) /* IdGenerator::Get(name) */ \
    F(MSG_GET,        0x063c598c) /* ObjMsg::GetParam(uint) */ \
    F(PUINT_GET,      0x063c12d0) /* ParamStd<uint>::GetValue() */ \
    F(BKUP_READ,      0x063c58f0) /* Backup_read(id, buffer) */ \
    F(BKUP_READ_MR,   0x063c3738) /* Backup_read_setting_attr(0, id, buffer): the same in Memory Recall */ \
    F(IS_MOVIE,       0x1465ac15) /* WrapperSettingUtil::isMovieMode(0, 0) */ \
    F(IS_SQ,          0x1465ab27) /* WrapperSettingUtil::isSlowAndQuickMovie(0, 0) */ \
    D(VIEW_MGR,       0x075e89f4) /* view manager pointer */ \
    D(CAM_CLASS,      0x075033f8) /* class table of ModelCamera ("@M00B") */ \
    D(HIS_CLASS,      0x075086f8) /* class table of ModelHistogram ("@M05B") */ \
    D(IS_MR,          0x14df3505) /* one byte: 1 = Memory Recall (CmnModelAndTreeId::isModeMR) */
#else
#define KIT_T_HISTO(F, D)
#endif

#if KIT_USE_FOCUS
#define KIT_T_FOCUS(F, D) \
    F(FOCUS_ACT,      0x1474c9a5) /* CmnViewModelWrpCameraFocus::getFocusMode(): 1 = MF, 2 = AF */ \
    F(FOCUS_SET,      0x1474cced) /* CmnViewModelWrpCameraFocus::getFocusModeSetValue(): what the user chose */ \
    F(FOCUS_KIND,     0x1474cab1) /* CmnViewModelWrpCameraFocus::getAutoFocusSetVal(): kind of AF, 1..8 */ \
    F(DRIVE,          0x1473c429) /* CmnViewModelWrpCameraDrive::getDriveModeActVal(): 1 = continuous shooting */
#else
#define KIT_T_FOCUS(F, D)
#endif

#define KIT_TABLE(F, D) KIT_T_BASE(F, D) KIT_T_FILES(F, D) KIT_T_CAMERA(F, D) KIT_T_HISTO(F, D) KIT_T_FOCUS(F, D)
#endif
