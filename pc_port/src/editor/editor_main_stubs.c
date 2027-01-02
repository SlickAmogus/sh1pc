/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Minimal stubs for symbols normally provided by main_pc.c so
 * SilentHillEditor.exe links cleanly without the game entrypoint. */
#include <stdio.h>
#include <stdint.h>

int g_PcAllowDebugControls = 1;
int g_PcUnlimitedEnemies = 0;
int g_ShDebugEchoStdout = 0;
FILE* g_ShDebugLog = NULL;

void (*g_ShOverlayPushLine)(const char* line) = NULL;
void (*g_ShOverlayToastLine)(const char* line) = NULL;

void Pc_ApplyActiveControlScheme(void) {}
void Pc_Audio_ApplySpeakerLayout(void) {}

int PcPort_FileTableStartSector(int idx) { (void)idx; return 0; }
const char* PcPort_GetGameDataPath(void) { return "gamedata"; }
const char* PcPort_GetGameDiscPath(void) { return ""; }
uintptr_t PcPort_GetJpnOverlayLinkBase(void) { return 0; }

const char* SH_LogPath(void) { return "editor.log"; }
void Sh_LogPeriodicFlush(void) {}
void Sh_LogSetEnabled(int enabled) { (void)enabled; }
