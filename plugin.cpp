// Power Armor Voice: Fallout 4's helmet voice effect in Fallout: New Vegas (1.4.0.525), as an xNVSE plugin.
//
// How a voice line gets the effect:
//   1. Actor::SpeakSoundFunction asks Actor::ShouldModulateVoice whether to filter the line. That call
//      is redirected here. If the speaker wears a power armour helmet, the line is noted as ours and
//      the game is told "no", which keeps its own distortion effect off it. Anyone else gets the
//      game's own answer.
//   2. The next call in the same function creates the sound. It is redirected too, to put a marker
//      in the flags of a line that is ours.
//   3. The game decodes the whole line to PCM, then calls the sound's Prepare method to copy it into a
//      DirectSound buffer. That method is redirected to run the effect on the PCM first.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <stdarg.h>
#include <stdlib.h>
#include "voice_dsp.h"

typedef unsigned int   u32;
typedef unsigned short u16;
typedef unsigned char  u8;

// ---- xNVSE ------------------------------------------------------------------------------------
struct PluginInfo { u32 infoVersion; const char* name; u32 version; };
struct NVSEInterface { u32 nvseVersion, runtimeVersion, editorVersion, isEditor; };
static const u32 kRuntime_1_4_0_525 = 0x040020D0;

// ---- Fallout: New Vegas 1.4.0.525 ---------------------------------------------------------------
static const u32 kSpeakSoundFunction     = 0x008A20D0, kSpeakSoundFunctionSize = 3138;
static const u32 kShouldModulateVoice    = 0x00880910; // bool Actor::()
static const u32 kGetSoundHandle         = 0x00AD7480; // BSSoundHandle BSAudio::(path, flags, context)
static const u32 kPrepareSlot            = 0x010A3C1C; // BSWin32GameSound's vtable entry for Prepare
static const u32 kPrepare                = 0x00AEC530;
static const u32 kGetExtraDataList       = 0x005D43C0; // ExtraDataList* TESObjectREFR::()
static const u32 kGetContainerChanges    = 0x00418520; // InventoryChanges* ExtraDataList::()
static const u32 kGetWorn                = 0x00418AB0; // bool ExtraDataList::(bool left)
static const u32 kGetFormAsBiped         = 0x00480DB0; // TESBipedModelForm* (TESForm*)

static const u32 kSoundFlag_NoCache = 0x00010000; // never stored in, or taken from, the sound cache
// The game gives the top bit to some sounds the player makes (doors, containers, drawing and putting away weapons),
// but never together with NoCache. So a line is only ours if it has both.
static const u32 kSoundFlag_TopBit  = 0x80000000;
static const u32 kSoundFlags_Ours   = kSoundFlag_TopBit | kSoundFlag_NoCache;

struct ListNode  { void* item; ListNode* next; };
struct ItemEntry { ListNode* extraLists; int countDelta; void* form; };
struct Inventory { ListNode* entries; };
struct Biped     { void* vtbl; u32 partMask; u8 flags; };
struct Form      { void* vtbl; u8 type, pad[3]; u32 formFlags; u32 refID; };

static const u8  kFormType_Armor      = 24;
static const u8  kBiped_PowerArmor    = 0x20;
static const u32 kPart_HeadOrHair     = 0x3;

struct WaveFormat { u16 formatTag, channels; u32 samplesPerSec, avgBytesPerSec; u16 blockAlign, bitsPerSample; };
template <class T> static T& Field(void* object, u32 offset) { return *(T*)((u8*)object + offset); }
static const u32 kSound_Flags = 0x008, kSound_Filename = 0x036, kSound_Format = 0x1B4,
                 kSound_Data  = 0x1C8, kSound_DataSize = 0x1DC;

// ---- settings and log ---------------------------------------------------------------------------
static dsp::Settings g_settings;         // read and replaced under g_settingsLock
static CRITICAL_SECTION g_settingsLock;
static volatile bool g_enabled = false;
static char  g_ini[MAX_PATH];
static bool  g_logLines = false;
static u32   g_extraHelmets[64];
static int   g_extraHelmetCount = 0;
static FILE* g_log = 0;

static void Log(const char* format, ...) {
    if (!g_log) return;
    va_list args;
    va_start(args, format);
    vfprintf(g_log, format, args);
    va_end(args);
    fputc('\n', g_log);
    fflush(g_log);
}

static float ReadFloat(const char* ini, const char* section, const char* key, float fallback) {
    char text[64];
    GetPrivateProfileStringA(section, key, "", text, sizeof(text), ini);
    char* end = text;
    const float value = (float)strtod(text, &end);
    return end != text && value == value ? value : fallback;
}

// An unset or unchanged value keeps the exact float from Fallout4.esm rather than a rounded dB conversion.
static float ReadDecibels(const char* ini, const char* key, float shownDefault, float exact) {
    const float db = ReadFloat(ini, "Overdrive", key, shownDefault);
    return fabsf(db - shownDefault) < 0.0005f ? exact : powf(10.0f, db / 20.0f);
}

static bool LoadSettings(const char* ini) {
    const dsp::Settings original = dsp::Fallout4Settings();
    dsp::Settings s = original;
    s.inputGain     = ReadDecibels(ini, "fInputGainDB",     -16.5f, original.inputGain);
    s.outputGain    = ReadDecibels(ini, "fOutputGainDB",      2.0f, original.outputGain);
    s.highThreshold = ReadDecibels(ini, "fHighThresholdDB",  -1.0f, original.highThreshold);
    s.lowThreshold  = ReadDecibels(ini, "fLowThresholdDB",  -17.0f, original.lowThreshold);
    s.frequency     = ReadFloat(ini, "Filter", "fFrequency", 1000.0f);
    const float q            = ReadFloat(ini, "Filter", "fQ", 1.8f);
    s.q             = fabsf(q - 1.8f) < 0.0005f ? original.q : q;
    s.mode          = GetPrivateProfileIntA("Filter", "iMode", 0, ini);

    if (!(s.lowThreshold < s.highThreshold) || !(s.frequency >= 20.0f && s.frequency <= 3500.0f) ||
        !(s.q >= 0.5f && s.q <= 20.0f) || s.mode < 0 || s.mode > 3 ||
        !(s.inputGain <= 100.0f) || !(s.outputGain <= 100.0f)) {
        Log("The ini has values out of range. Using Fallout 4's settings instead.");
        s = original;
    }
    EnterCriticalSection(&g_settingsLock);
    g_settings = s;
    LeaveCriticalSection(&g_settingsLock);

    g_logLines = GetPrivateProfileIntA("General", "bLogLines", 0, ini) != 0;

    Log("Overdrive in %.4f out %.4f high %.4f low %.4f; filter mode %d, %.0f Hz, Q %.2f",
        s.inputGain, s.outputGain, s.highThreshold, s.lowThreshold, s.mode, s.frequency, s.q);
    return GetPrivateProfileIntA("General", "bEnabled", 1, ini) != 0;
}

static void LoadHelmets(const char* ini) { // once only: other threads read the list
    char list[1024];
    GetPrivateProfileStringA("General", "sExtraHelmets", "0013316B", list, sizeof(list), ini);
    for (char* token = strtok(list, ", \t"); token && g_extraHelmetCount < 64; token = strtok(0, ", \t"))
        if (u32 id = strtoul(token, 0, 16)) g_extraHelmets[g_extraHelmetCount++] = id;
    Log("%d extra helmet(s)", g_extraHelmetCount);
}

// Mod Configuration Menu Extender writes to the ini, and so can anyone with a text editor.
static bool IniChanged() {
    static FILETIME last = { 0, 0 };
    WIN32_FILE_ATTRIBUTE_DATA now;
    if (!GetFileAttributesExA(g_ini, GetFileExInfoStandard, &now) || !memcmp(&last, &now.ftLastWriteTime, sizeof(last))) return false;
    last = now.ftLastWriteTime;
    return true;
}
static void RefreshSettings() { // when someone speaks, at most once a second
    static volatile LONG busy = 0;
    static DWORD lastLook = 0;
    static int again = 0;
    if (GetTickCount() - lastLook < 1000 || InterlockedExchange(&busy, 1)) return;
    lastLook = GetTickCount();
    if (IniChanged()) again = 2; // twice, in case the first look comes while the file is still being written
    if (again) { --again; g_enabled = LoadSettings(g_ini); }
    InterlockedExchange(&busy, 0);
}

// ---- is the speaker wearing a power armour helmet? ------------------------------------------------
static bool IsPowerArmorHelmet(void* form) {
    if (!form || ((Form*)form)->type != kFormType_Armor) return false;
    for (int i = 0; i < g_extraHelmetCount; ++i)
        if (((Form*)form)->refID == g_extraHelmets[i]) return true;
    const Biped* biped = ((Biped* (__cdecl*)(void*))kGetFormAsBiped)(form);
    return biped && (biped->flags & kBiped_PowerArmor) && (biped->partMask & kPart_HeadOrHair);
}

static bool WearsPowerArmorHelmet(void* actor) {
    void* extra = ((void* (__thiscall*)(void*))kGetExtraDataList)(actor);
    if (!extra) return false;
    Inventory* inventory = ((Inventory* (__thiscall*)(void*))kGetContainerChanges)(extra);
    if (!inventory) return false;
    for (ListNode* node = inventory->entries; node; node = node->next) {
        ItemEntry* entry = (ItemEntry*)node->item;
        if (!entry || !IsPowerArmorHelmet(entry->form)) continue;
        for (ListNode* x = entry->extraLists; x; x = x->next)
            if (x->item && ((bool (__thiscall*)(void*, int))kGetWorn)(x->item, 0)) return true;
    }
    return false;
}

// ---- hooks --------------------------------------------------------------------------------------
typedef bool  (__thiscall* ShouldModulateFn)(void* actor);
typedef void* (__thiscall* GetSoundHandleFn)(void* audio, void* result, const char* path, u32 flags, void* context);
typedef void  (__thiscall* PrepareFn)(void* sound);
static PrepareFn g_nextPrepare = 0;
static DWORD g_activeSound = TLS_OUT_OF_INDEXES; // per thread: the sound now being prepared

// Set by the first hook and consumed by the second, a few instructions later on the same thread.
static volatile LONG g_pendingThread = 0;

static bool __fastcall Hook_ShouldModulateVoice(void* actor, void*) {
    RefreshSettings();
    // In case the last line on this thread never got as far as making a sound.
    const LONG thread = (LONG)GetCurrentThreadId();
    InterlockedCompareExchange(&g_pendingThread, 0, thread);
    if (g_enabled && WearsPowerArmorHelmet(actor)) {
        InterlockedExchange(&g_pendingThread, thread);
        return false;
    }
    return ((ShouldModulateFn)kShouldModulateVoice)(actor);
}

static void* __fastcall Hook_GetSoundHandle(void* audio, void*, void* result, const char* path, u32 flags, void* context) {
    const LONG thread = (LONG)GetCurrentThreadId();
    if (InterlockedCompareExchange(&g_pendingThread, 0, thread) == thread)
        flags |= kSoundFlags_Ours;
    return ((GetSoundHandleFn)kGetSoundHandle)(audio, result, path, flags, context);
}

static void __fastcall Hook_Prepare(void* sound, void*) {
    // Another plugin can hook this again after us and so end up both before and after us in the chain.
    // Coming back here for the same sound means that happened: go straight to the game to end the loop.
    void* const outer = TlsGetValue(g_activeSound);
    if (outer == sound) { ((PrepareFn)kPrepare)(sound); return; }

    if ((Field<u32>(sound, kSound_Flags) & kSoundFlags_Ours) == kSoundFlags_Ours) {
        Field<u32>(sound, kSound_Flags) &= ~kSoundFlag_TopBit; // once only
        const WaveFormat* format = Field<const WaveFormat*>(sound, kSound_Format);
        short* data    = Field<short*>(sound, kSound_Data);
        const u32 size = Field<u32>(sound, kSound_DataSize);
        const char* name = &Field<const char>(sound, kSound_Filename);
        if (format && data && format->formatTag == 1 && format->bitsPerSample == 16 &&
            format->channels >= 1 && format->channels <= 8 && format->samplesPerSec >= 8000) {
            EnterCriticalSection(&g_settingsLock);
            const dsp::Settings settings = g_settings;
            LeaveCriticalSection(&g_settingsLock);
            const float peak = dsp::ProcessPcm16(data, size / (2u * format->channels), format->channels,
                                                 (float)format->samplesPerSec, settings);
            if (peak < 0.0f) Log("Left %s unfiltered: these filter settings are unstable", name);
            else if (g_logLines) Log("Filtered %s (%u Hz, %u bytes, peak %.3f)", name, format->samplesPerSec, size, peak);
        } else if (g_logLines) {
            Log("Skipped %s: not 16-bit PCM", name);
        }
    }
    TlsSetValue(g_activeSound, sound);
    g_nextPrepare(sound);
    TlsSetValue(g_activeSound, outer);
}

// ---- installing ---------------------------------------------------------------------------------
static bool Write32(u32 address, u32 value) {
    DWORD old;
    if (!VirtualProtect((void*)address, 4, PAGE_EXECUTE_READWRITE, &old)) return false;
    *(volatile u32*)address = value;
    VirtualProtect((void*)address, 4, old, &old);
    FlushInstructionCache(GetCurrentProcess(), (void*)address, 4);
    return true;
}

// The address of the only "call target" in a function, or 0 if there is not exactly one.
static u32 FindCall(u32 function, u32 size, u32 target) {
    u32 found = 0;
    for (u32 a = function; a + 5 <= function + size; ++a)
        if (*(const u8*)a == 0xE8 && a + 5 + *(const u32*)(a + 1) == target) {
            if (found) return 0;
            found = a;
        }
    return found;
}

static bool Install() {
    // Everything is checked before anything is changed.
    const u32 modulateCall = FindCall(kSpeakSoundFunction, kSpeakSoundFunctionSize, kShouldModulateVoice);
    const u32 soundCall    = FindCall(kSpeakSoundFunction, kSpeakSoundFunctionSize, kGetSoundHandle);
    if (!modulateCall || !soundCall || soundCall < modulateCall) {
        Log("Not installed: the voice function is not as expected (%08X, %08X). Another mod may have changed it.",
            modulateCall, soundCall);
        return false;
    }
    g_activeSound = TlsAlloc();
    if (g_activeSound == TLS_OUT_OF_INDEXES) { Log("Not installed: no thread storage left."); return false; }
    g_nextPrepare = *(PrepareFn*)kPrepareSlot;
    if (!g_nextPrepare) { Log("Not installed: the sound class is not as expected."); return false; }
    if ((u32)g_nextPrepare != kPrepare) Log("Another plugin already uses the sound hook; working alongside it.");

    if (!Write32(kPrepareSlot, (u32)&Hook_Prepare) ||
        !Write32(soundCall + 1, (u32)&Hook_GetSoundHandle - (soundCall + 5)) ||
        !Write32(modulateCall + 1, (u32)&Hook_ShouldModulateVoice - (modulateCall + 5))) {
        Log("Not fully installed: the game's memory could not be changed.");
        return false;
    }
    Log("Installed (voice check %08X, sound %08X).", modulateCall, soundCall);
    return true;
}

static HMODULE g_module = 0;
BOOL WINAPI DllMain(HINSTANCE module, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) { g_module = module; DisableThreadLibraryCalls(module); }
    return TRUE;
}

extern "C" bool __cdecl NVSEPlugin_Query(const NVSEInterface* nvse, PluginInfo* info) {
    info->infoVersion = 1;
    info->name = "PowerArmorVoice";
    info->version = 120;
    return !nvse->isEditor && nvse->runtimeVersion == kRuntime_1_4_0_525;
}

extern "C" bool __cdecl NVSEPlugin_Load(const NVSEInterface* nvse) {
    if (nvse->isEditor) return true;
    g_log = fopen("PowerArmorVoice.log", "w");
    Log("Power Armor Voice 1.2");

    InitializeCriticalSection(&g_settingsLock);
    const DWORD length = GetModuleFileNameA(g_module, g_ini, MAX_PATH);
    if (length > 4 && length < MAX_PATH) strcpy(g_ini + length - 4, ".ini"); else g_ini[0] = 0;
    IniChanged();
    g_enabled = LoadSettings(g_ini);
    if (!g_enabled) { Log("Turned off in the ini."); return true; }
    LoadHelmets(g_ini);
    Install();
    return true;
}
