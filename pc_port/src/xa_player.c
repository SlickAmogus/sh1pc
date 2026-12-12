/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "xa_player.h"
#include "xa_wav.h"
#include "pc_audio_config.h"
#include "sh_log.h"
#include "main/fileinfo.h"   /* g_FileXaLoc[] — XA file disc-sector offsets */
#include "pc_config.h"       /* g_PcConfig.cutsceneLineGapMs */
#include "pc_lipsync.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <SDL_timer.h>
#include <PsyX/PsyX_audio.h>
#include <psyq/libspu.h>
#if !defined(SH_NO_OPENAL)
#include <AL/al.h>
#include <AL/alc.h>
#endif

/* [XATIME] diagnostic: measure actual wall-clock voice playback duration vs
 * expected, and the gap between consecutive voice fires, to determine whether
 * cutscene dialogue races because voices drain prematurely (bug) or because
 * there is no inter-line pacing (lost PSX CD-load latency). */
static Uint32 s_xaPlayStartMs = 0;
static Uint32 s_xaPrevFireMs  = 0;

/* PSX end-of-voice pacing. PSX had no end-of-XA interrupt: a voice "ended"
 * when the vblank watchdog (sd_call.c, D_800C1688: elapsed > audioLength+32)
 * queued the stop task — i.e. every line held its 'streaming' state for
 * ~0.53s (32 vblanks) PAST the audio, and that pad is the authored
 * inter-line rhythm of every voiced cutscene. Host-side drain fires the moment
 * the samples end, so each line advanced ~0.5s early and long dialogs
 * compressed, running the voices ahead of the scene. Hold the finished
 * signal until the PSX watchdog moment (play start + (length+32)/60 s). */
static Uint32 s_xaPadEndMs = 0;

/* The console's wait before a voice line: its stop and play tasks and the
 * drive's seek took about a second, and the line's page
 * stayed blank with its timer stopped until the drive was told to read. The
 * PC loads at once, which is the "pauses between lines are gone" report.
 * xa_seek_model.c replays that wait: the page is held by Gfx_MapMsg_Draw
 * through Pc_XaSeek_PageGate, and the first sound is held here until the
 * moment the console's first sector would have arrived, a few frames after
 * the page. Loose voice files have no disc position and keep the flat
 * cutscene_line_gap_ms. (An earlier end-of-line hold padded every page
 * instead, on top of timers that already allowed for the voice, and drifted
 * tightly timed scenes.) */
static Uint32 s_xaSeekEndMs = 0;

/* Console-freeze hold: the console zeroes game dt but host audio kept playing,
 * running the voice ahead of the frozen scene. While held, the sink is
 * paused and Update does nothing; on release the pad/diagnostic clocks are
 * shifted by the held duration so pacing resumes where it left off. */
static int    s_xaPauseHold    = 0;
static Uint32 s_xaPauseStartMs = 0;

/* Resolved from main_pc.c (where -data sets it). */
extern const char* PcPort_GetGameDiscPath(void);

/* BIN/CUE disc image sector geometry. Each "raw" sector on a PSX BIN/CUE
 * image is 2352 bytes:
 *   12 bytes sync pattern
 *    4 bytes header (min/sec/frame/mode)
 *    8 bytes Mode 2 subheader (file, channel, submode, coding, dup×4)
 * 2316 bytes user data
 *    8 bytes EDC + Q parity (or unused for Form 2)
 * The XA decoder operates on the 2336-byte slice that starts at the
 * subheader (i.e. offset +16 into the raw sector) — matching the layout
 * of extracted XA files (which are pre-extracted disc sectors with the
 * 16-byte sync+header stripped). So to read XA sector K of fileIdx N
 * from the disc image, seek to:
 *   (g_FileXaLoc[N] + K) * 2352 + 16     and read 2336 bytes. */
#define BIN_SECTOR_SIZE     2352
#define BIN_SECTOR_HDR_SIZE 16

/* Minimal struct definitions matching decomp layout. */
typedef struct {
    uint8_t xaFileIdx_0;
    uint8_t pad_1[3];
    uint32_t sector_4_bits : 24;
    uint8_t field_4_24;
    uint32_t audioLength_8_bits : 24;
    uint8_t field_8_24;
} s_XaItemData;

/* Externs from decomp. */
extern s_XaItemData g_XaItemData[727];

/* PC wrapper to signal playback finished. */
extern void Xa_SignalPlaybackFinished(void);
/* libsd (src/bodyprog/libsd/smf_snd.c): the SPU CD-input mix switch. */
extern void SsSetSerialAttr(char s_num, char attr, char mode);

static int UseSoftwareSink(void) {
#if defined(SH_NO_OPENAL)
    return 1;
#else
    return PcAudioConfig_UsesSoftwareSpu();
#endif
}

/* Shared disc-image handle for XA streaming. Opened lazily on the first
 * playback (rather than at init) so the player still loads gracefully
 * when there's no disc image (e.g. headless tests). */
static FILE* s_BinFile = NULL;

/* Lazily open <gamedata>/Silent Hill (USA).bin. Returns 1 on success.
 * Idempotent — safe to call before every read. */
static int EnsureBinOpen(void) {
    if (s_BinFile) return 1;

    /* Same disc image main_pc resolved (US or PAL), so XA sector reads line up
     * with the region's g_FileTable / g_FileXaLoc offsets. */
    const char* path = PcPort_GetGameDiscPath();
    if (!path[0]) return 0;

    s_BinFile = fopen(path, "rb");
    if (!s_BinFile) {
        return 0;
    }
    return 1;
}

/* XA-ADPCM filter tables. NOTE: XA has 5 filters (0..4), unlike SPU which has 4.
 * Values from PSX documentation / DuckStation cdrom.cpp DecodeXAADPCMChunks. */
static const int16_t g_FilterPos[16] = {0, 60, 115,  98, 122, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
static const int16_t g_FilterNeg[16] = {0,  0, -52, -55, -60, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};

/* XA sector constants. */
#define XA_SECTOR_SIZE        2336
#define XA_PAYLOAD_OFFSET     8
#define XA_GROUPS_PER_SECTOR  18
#define XA_GROUP_SIZE         128
#define XA_SAMPLES_PER_SECTOR 4032  /* 18 * 224 samples total (stereo: 2016 per channel) */

/* Streaming buffer geometry. */
#define XA_NUM_BUFFERS         8
#define XA_SECTORS_PER_BUFFER  4
#define XA_SAMPLES_PER_BUFFER  (XA_SECTORS_PER_BUFFER * XA_SAMPLES_PER_SECTOR / 2)  /* stereo frames */
#define XA_QUEUE_TARGET_FRAMES (XA_SAMPLES_PER_BUFFER * 4)

typedef struct {
#if !defined(SH_NO_OPENAL)
    ALuint alSource;
    ALuint alBuffers[XA_NUM_BUFFERS];
#endif
    int16_t* pcmBuffer;  /* temp decode buffer */

    uint16_t xaIdx;
    /* Disc-absolute sector where this XA file's data begins. Pulled from
     * g_FileXaLoc[fileIdx] at Play time. currentSector is XA-file-relative
     * (sector 0 = first sector of the XA file), so the disc offset for a
     * read is (baseSector + currentSector + s) * 2352 + 16. */
    uint32_t baseSector;
    uint32_t totalSectors;
    uint32_t remainingSectors;
    uint32_t currentSector;

    int sampleRate;
    int isStereo;

    /* XA channel multiplex filter: only sectors whose subheader matches
     * (filterFile, filterChannel) belong to the current voice line.
     * Other sectors interleaved on disc carry different channels and
     * must be skipped. Set from the first sector when Play starts. */
    uint8_t filterFile;
    uint8_t filterChannel;

    int isPlaying;
    int needsInitialFill;
    int finishSignaled;

    /* ADPCM history per channel — int32 to hold UNCLAMPED filter feedback,
     * which is critical for accurate IIR prediction near saturation. */
    int32_t lastSamples[2][2];  /* [channel][prev0=newer, prev1=older] */
} XaPlayerState;

static XaPlayerState g_XaPlayer = {0};

/* Master XA (FMV/voice) volume multiplier in [0,1], from config/console/options
 * menu. Applied on top of the game-driven per-track gain. s_XaGameGain caches
 * the last game-driven gain for the legacy OpenAL sink so a live master-volume
 * change applies immediately without waiting for the next Sd_SetVolXa. */
float g_PcXaVolume = 1.0f;
#if !defined(SH_NO_OPENAL)
static float s_XaGameGain = 1.0f;
#endif

/* ---- WAV override (voice modding) ----------------------------------------
 * gamedata/load/XA/xa_NNNN.wav replaces voice line NNNN (the g_XaItemData
 * index; the launcher's Voices tool writes them). 16-bit PCM (8-bit accepted),
 * mono or stereo, any sample rate. The line keeps the AUTHORED pacing: the
 * finished signal still waits for the original pad, so a shorter take does not
 * rush the scene, and the page-advance hold stretches to cover a longer take
 * so it is not cut off. Gated on allow_loose_files like the rest of the load
 * folder. Fed one pcmBuffer chunk per "sector" so the drain/finish logic runs
 * unchanged. */
static unsigned char* s_ovPcm    = NULL; /* interleaved int16 frames */
static uint32_t       s_ovBytes  = 0;
static uint32_t       s_ovPos    = 0;
static int            s_ovActive = 0;

static void XaOverride_Free(void)
{
    free(s_ovPcm);
    s_ovPcm    = NULL;
    s_ovBytes  = 0;
    s_ovPos    = 0;
    s_ovActive = 0;
}

/* g_XaPlayer.xaIdx while a loose file (not a disc line) is playing. Never a
 * real g_XaItemData index (727 entries). */
#define XA_FILE_IDX 0xFFFFu

/* Always reset gain to full at the start of a new track. The game's audio task
 * pool emits a Sd_SetVolXa(0,0) "mute-before-seek" early in gameplay
 * (sd_call.c:1073, inside Sd_XaPreLoadAudio case 0). On PSX the matching
 * restore happens after the seek completes; on PC the seek path is a no-op via
 * PsyCross's CdControl, so the restore never fires and the CD/OpenAL gain
 * stays at zero. Without this reset, every voice line after the first ~20
 * plays silently (cafe cutscene voices still work because they precede the
 * mute event). */
static void Sink_BeginTrack(void)
{
    if (!g_XaPlayer.pcmBuffer) {
        g_XaPlayer.pcmBuffer = (int16_t*)malloc(
            XA_SECTORS_PER_BUFFER * XA_SAMPLES_PER_SECTOR * 2 * sizeof(int16_t));
    }

    if (UseSoftwareSink()) {
        PsyX_AudioResetXa();
        PsyX_AudioSetXaMasterGain((double)g_PcXaVolume);
        SpuSetCommonCDVolume(0x7F00, 0x7F00);
    } else {
#if !defined(SH_NO_OPENAL)
        if (!g_XaPlayer.alSource) {
            alGenSources(1, &g_XaPlayer.alSource);
            alGenBuffers(XA_NUM_BUFFERS, g_XaPlayer.alBuffers);
        }
        s_XaGameGain = 1.0f;
        alSourcef(g_XaPlayer.alSource, AL_GAIN, s_XaGameGain * g_PcXaVolume);
#endif
    }
}

static void Sink_Stop(void)
{
    if (UseSoftwareSink()) {
        PsyX_AudioResetXa();
    } else {
#if !defined(SH_NO_OPENAL)
        if (g_XaPlayer.alSource) {
            alSourceStop(g_XaPlayer.alSource);
            /* Detach all buffers from the source so the next Play starts with a
             * clean queue. Without this, leftover buffers from the previous
             * track play before the new audio (audible as "tail of previous
             * line"). */
            alSourcei(g_XaPlayer.alSource, AL_BUFFER, 0);
        }
#endif
    }
}

static int Sink_PushChunk(unsigned int alBuffer, const int16_t* pcm, int frames, int channels)
{
    if (UseSoftwareSink()) {
        (void)alBuffer;
        return PsyX_AudioPushXaFrames(
            pcm, (uint32_t)frames, (uint32_t)g_XaPlayer.sampleRate, (uint32_t)channels) != 0;
    }
#if !defined(SH_NO_OPENAL)
    {
        ALuint buf = (ALuint)alBuffer;
        ALenum format = (channels == 2) ? AL_FORMAT_STEREO16 : AL_FORMAT_MONO16;
        alBufferData(buf, format, pcm, (ALsizei)(frames * channels * (int)sizeof(int16_t)),
                     g_XaPlayer.sampleRate);
        alSourceQueueBuffers(g_XaPlayer.alSource, 1, &buf);
        return 1;
    }
#else
    (void)alBuffer;
    (void)pcm;
    (void)frames;
    (void)channels;
    return 0;
#endif
}

static uint32_t StartPcm(uint16_t xaIdx, int rate, int stereo)
{
    const uint32_t chunkBytes = XA_SECTORS_PER_BUFFER * XA_SAMPLES_PER_SECTOR * sizeof(int16_t);
    uint32_t chunks = (s_ovBytes + chunkBytes - 1) / chunkBytes;
    Uint32 nowMs = SDL_GetTicks();

    g_XaPlayer.baseSector       = 0;
    g_XaPlayer.xaIdx            = xaIdx;
    g_XaPlayer.currentSector    = 0;
    g_XaPlayer.totalSectors     = chunks;
    g_XaPlayer.remainingSectors = chunks;
    g_XaPlayer.sampleRate       = rate;
    g_XaPlayer.isStereo         = stereo;
    g_XaPlayer.filterFile       = 0;
    g_XaPlayer.filterChannel    = 0;
    g_XaPlayer.isPlaying        = 1;
    g_XaPlayer.needsInitialFill = 1;
    g_XaPlayer.finishSignaled   = 0;
    memset(g_XaPlayer.lastSamples, 0, sizeof(g_XaPlayer.lastSamples));

    s_xaPrevFireMs  = nowMs;
    s_xaPlayStartMs = nowMs;
    Sink_BeginTrack();
    return (uint32_t)(((uint64_t)(s_ovBytes / (stereo ? 4u : 2u)) * 1000u) / (unsigned)rate);
}

/* Takes ownership of pcm. */
static uint32_t StartFilePcm(unsigned char* pcm, uint32_t bytes, int rate, int stereo, int lineGap)
{
    uint32_t wavMs;
    Uint32   nowMs;

    XaOverride_Free();
    s_ovPcm    = pcm;
    s_ovBytes  = bytes;
    s_ovPos    = 0;
    s_ovActive = 1;
    wavMs = StartPcm(XA_FILE_IDX, rate, stereo);
    nowMs = SDL_GetTicks();
    s_xaPadEndMs  = nowMs + wavMs;
    s_xaSeekEndMs = (lineGap && g_PcConfig.cutsceneLineGapMs > 0)
        ? nowMs + (Uint32)g_PcConfig.cutsceneLineGapMs : 0;
    if (UseSoftwareSink()) {
        /* The SPU mixes its CD input only while the serial attribute is on; the
         * game's XA task switches it on after every Play and off after every
         * Stop (sd_call.c), and this file plays outside that task. */
        SsSetSerialAttr(0, 0, 1);
    }
    return wavMs;
}

/* Clamp s32 to s16. */
static int16_t ClampS16(int32_t val) {
    if (val > 32767) return 32767;
    if (val < -32768) return -32768;
    return (int16_t)val;
}

/* Parse XA subheader (byte 3 = coding info). */
static void ParseXaSubheader(uint8_t coding, int* outStereo, int* outSampleRate) {
    *outStereo = coding & 1;
    *outSampleRate = (coding >> 2) & 3;  /* 0=37800Hz, 1=18900Hz */
}

/* Decode 28 ADPCM samples from one sub-block of a sound group.
 *
 * Each sound group is 128 bytes:
 *   header[0..15]: 4 used header bytes repeated 4 times. headers[0..7] = sub-block descriptors.
 *   words[16..127]: 28 LE u32 words. Each word packs 8 nibbles (one per sub-block):
 *     byte 0: low nibble = sb0, high nibble = sb1
 *     byte 1: low nibble = sb2, high nibble = sb3
 *     byte 2: low nibble = sb4, high nibble = sb5
 *     byte 3: low nibble = sb6, high nibble = sb7
 *
 * For 4-bit stereo, sub-blocks alternate L,R,L,R,L,R,L,R (sb=0..7 -> L,R,L,R,L,R,L,R).
 * For 4-bit mono, all sub-blocks feed the single channel sequentially.
 */
static void DecodeSubblock4bit(const uint8_t* group, int sb, int32_t prev[2],
                               int16_t outSamples[28]) {
    const uint8_t* headers = group + 4;        /* 8 header bytes, one per sub-block */
    const uint8_t* words   = group + 16;       /* 28 LE u32 words */

    int shift     = headers[sb] & 0xF;
    int filterIdx = (headers[sb] >> 4) & 0x7;  /* XA: 5 filters (0..4) */
    int16_t fpos  = g_FilterPos[filterIdx];
    int16_t fneg  = g_FilterNeg[filterIdx];
    int byteIdx   = sb >> 1;                   /* which byte in the word holds this sb's nibble */
    int nibShift  = (sb & 1) ? 4 : 0;          /* low or high nibble */

    for (int w = 0; w < 28; w++) {
        uint8_t byte = words[w * 4 + byteIdx];
        int nibble = (byte >> nibShift) & 0xF;

        /* Sign-extend 4-bit nibble into 16-bit, then arithmetic-shift right by `shift`. */
        int32_t sample = ((int16_t)(nibble << 12)) >> shift;

        /* Apply IIR filter with rounding (+32). vgmstream xa_decoder.c:
         * sample = sample + ((coef1 * hist1 + coef2 * hist2 + 32) >> 6); */
        sample += ((int32_t)prev[0] * fpos + (int32_t)prev[1] * fneg + 32) >> 6;

        /* History feeds back the UNCLAMPED value for IIR precision; clamp only on output. */
        prev[1] = prev[0];
        prev[0] = sample;                   /* full int32 precision */
        outSamples[w] = ClampS16(sample);
    }
}

/* Decode one XA sector into a PCM buffer.
 * Returns the number of int16 samples written (stereo = interleaved L/R pairs counted as 2).
 */
static int DecodeXaSector(const uint8_t* sector, int16_t* pcmOut) {
    uint8_t coding = sector[3];
    int isStereo = coding & 1;
    int bitDepth = (coding >> 4) & 1;

    if (bitDepth != 0) {
        return 0;
    }

    int16_t* out = pcmOut;
    int written = 0;
#ifdef SH_XA_DUMP
    int16_t* outStart = out;
#endif

    for (int g = 0; g < XA_GROUPS_PER_SECTOR; g++) {
        const uint8_t* group = sector + XA_PAYLOAD_OFFSET + g * XA_GROUP_SIZE;

        if (isStereo) {
            /* 8 sub-blocks per group = 4 stereo pairs of 28 samples each.
             * For each pair p (0..3): sb=2p is L, sb=2p+1 is R, sharing 28 stereo positions. */
            for (int p = 0; p < 4; p++) {
                int16_t leftSamples[28], rightSamples[28];
                DecodeSubblock4bit(group, 2 * p,     g_XaPlayer.lastSamples[0], leftSamples);
                DecodeSubblock4bit(group, 2 * p + 1, g_XaPlayer.lastSamples[1], rightSamples);
                for (int s = 0; s < 28; s++) {
                    *out++ = leftSamples[s];
                    *out++ = rightSamples[s];
                }
                written += 56;  /* 28 stereo pairs = 56 ints */
            }
        } else {
            /* Mono: all 8 sub-blocks feed channel 0 sequentially. */
            for (int sb = 0; sb < 8; sb++) {
                int16_t samples[28];
                DecodeSubblock4bit(group, sb, g_XaPlayer.lastSamples[0], samples);
                for (int s = 0; s < 28; s++) *out++ = samples[s];
                written += 28;
            }
        }
    }

#ifdef SH_XA_DUMP
    /* DEBUG: dump decoded PCM to a .wav file (first 8 sectors of the very first
     * track). Compile with -DSH_XA_DUMP to enable; off in release. */
    {
        static FILE*    s_WavFile      = NULL;
        static int      s_WavSectors   = 0;
        static uint32_t s_WavDataBytes = 0;
        if (s_WavSectors < 8 && isStereo) {
            if (!s_WavFile) {
                s_WavFile = fopen("xa_dump.wav", "wb");
                if (s_WavFile) {
                    uint8_t hdr[44] = {0};
                    memcpy(hdr,    "RIFF", 4);
                    memcpy(hdr+8,  "WAVE", 4);
                    memcpy(hdr+12, "fmt ", 4);
                    hdr[16] = 16;          /* fmt chunk size = 16 */
                    hdr[20] = 1;           /* PCM */
                    hdr[22] = 2;           /* channels */
                    uint32_t sr = (uint32_t)g_XaPlayer.sampleRate;
                    memcpy(hdr+24, &sr, 4);
                    uint32_t br = sr * 2 * 2;
                    memcpy(hdr+28, &br, 4);
                    hdr[32] = 4;           /* block align */
                    hdr[34] = 16;          /* bits per sample */
                    memcpy(hdr+36, "data", 4);
                    fwrite(hdr, 1, 44, s_WavFile);
                }
            }
            if (s_WavFile) {
                fwrite(outStart, 1, (size_t)written * sizeof(int16_t), s_WavFile);
                s_WavDataBytes += (uint32_t)((size_t)written * sizeof(int16_t));
                s_WavSectors++;
                if (s_WavSectors == 8) {
                    uint32_t dataSize = s_WavDataBytes;
                    uint32_t riffSize = dataSize + 36;
                    fseek(s_WavFile, 4, SEEK_SET);
                    fwrite(&riffSize, 4, 1, s_WavFile);
                    fseek(s_WavFile, 40, SEEK_SET);
                    fwrite(&dataSize, 4, 1, s_WavFile);
                    fclose(s_WavFile);
                    s_WavFile = NULL;
                }
            }
        }
    }
#endif

    return written;
}

/* Begin streaming XA file `fileIdx` (1..9). Validates the index, ensures
 * the BIN is open, and returns the disc-absolute base sector for the XA
 * file. Returns 0 on failure (caller should bail). g_FileXaLoc[0] is a
 * sentinel zero so a 0 return on success is impossible for valid indices. */
static uint32_t BeginXaStream(int fileIdx) {
    if (fileIdx < 1 || fileIdx > 9) {
        return 0;
    }
    if (!EnsureBinOpen()) {
        return 0;
    }
    uint32_t baseSector = g_FileXaLoc[fileIdx];
    if (baseSector == 0) {
        return 0;
    }
    return baseSector;
}

/* Read one 2336-byte XA logical sector from the BIN. sectorIndex is the
 * sector offset within the XA file (0 = first sector of the file).
 * Returns 1 on success. */
static int ReadXaSectorFromBin(uint32_t baseSector, uint32_t sectorIndex,
                               uint8_t* outBuf /*[XA_SECTOR_SIZE]*/) {
    if (!s_BinFile) return 0;
    long offset = (long)(baseSector + sectorIndex) * BIN_SECTOR_SIZE
                + BIN_SECTOR_HDR_SIZE;
    if (fseek(s_BinFile, offset, SEEK_SET) != 0) {
        return 0;
    }
    return fread(outBuf, 1, XA_SECTOR_SIZE, s_BinFile) == XA_SECTOR_SIZE;
}

/* Calculate the number of MATCHED (this clip's channel) sectors from the
 * authored duration in VSync frames. Per-channel samples per sector: 4032
 * total 4-bit samples, halved for stereo. Samples per 1/60s frame = rate/60.
 * Every voice clip on the USA disc is stereo 37800 (verified by reading all
 * 726 subheaders: sectors = 630*frames/2016), but PAL/JP discs go through
 * this path too, so derive from the parsed format instead of assuming. */
static uint32_t CalculateSectorsFromDuration(uint32_t vsyncFrames, int sampleRate, int isStereo) {
    uint32_t samplesPerFrame  = (uint32_t)sampleRate / 60u;
    uint32_t samplesPerSector = isStereo ? 2016u : 4032u;
    uint32_t totalSamples     = samplesPerFrame * vsyncFrames;
    return (totalSamples + samplesPerSector - 1) / samplesPerSector; /* round up */
}

/* Initialize playback for a specific XA index. */
void XaPlayer_Play(uint16_t xaIdx) {
    XaSide_Stop();
    /* Every rejection must clear the streaming-state flags:
     * Sd_XaAudioPlayTaskAdd sets xaAudioIdx_4/D_800C37DC BEFORE the task
     * pool reaches us, so bailing without the signal leaves
     * Sd_AudioStreamingCheck() == 1 forever — scene scripts waiting for the
     * voice to "finish" stall and Bgm_Init blocks for the rest of the map. */
    if (xaIdx >= 727) {
        SH_DBG("[XA] Play REJECTED: xaIdx=%u out of range", xaIdx);
        Xa_SignalPlaybackFinished();
        return;
    }

    s_XaItemData* item = &g_XaItemData[xaIdx];
    uint16_t fileIdx = item->xaFileIdx_0;

    if (fileIdx < 1 || fileIdx > 9) {
        SH_DBG("[XA] Play REJECTED: xaIdx=%u fileIdx=%u out of range (zero g_XaItemData row?)",
               xaIdx, fileIdx);
        Xa_SignalPlaybackFinished();
        return;
    }

    /* Stop any current playback. */
    if (g_XaPlayer.isPlaying) {
        XaPlayer_Stop();
    }

    {
        char           path[1024];
        unsigned char* pcm;
        uint32_t       bytes;
        int            ovRate = 0, ovStereo = 0;

        XaWav_OverridePath(xaIdx, path, sizeof(path));
        if (g_PcConfig.allowLooseFiles && XaWav_Load(path, &pcm, &bytes, &ovRate, &ovStereo)) {
            uint32_t origMs = ((uint32_t)item->audioLength_8_bits * 1000u) / 60u;
            uint32_t wavMs;
            Uint32   nowMs;

            XaOverride_Free();
            s_ovPcm    = pcm;
            s_ovBytes  = bytes;
            s_ovPos    = 0;
            s_ovActive = 1;
            wavMs = StartPcm(xaIdx, ovRate, ovStereo);
            nowMs = SDL_GetTicks();
            /* Authored pad keeps the scene's rhythm; the gap covers the longer take. */
            s_xaPadEndMs  = nowMs + (((uint32_t)item->audioLength_8_bits + 32u) * 1000u) / 60u;
            s_xaSeekEndMs = Pc_XaSeek_LineDelayMs();
            if (s_xaSeekEndMs) s_xaSeekEndMs += nowMs;
            SH_DBG("[XA] override xa_%04u.wav %s %dHz %ums (authored %ums)",
                   (unsigned)xaIdx, ovStereo ? "stereo" : "mono", ovRate, wavMs, origMs);
            return;
        }
    }

    /* Resolve disc base sector for this XA file (and open the BIN if needed). */
    uint32_t baseSector = BeginXaStream(fileIdx);
    if (!baseSector) {
        SH_DBG("[XA] Play REJECTED: xaIdx=%u fileIdx=%u — BeginXaStream failed (disc image?)",
               xaIdx, fileIdx);
        Xa_SignalPlaybackFinished();
        return;
    }

    /* Peek the first sector's subheader to learn the audio format AND the
     * (file, channel) filter — XA streams are multiplexed across many channels. */
    uint8_t firstSector[XA_SECTOR_SIZE];
    if (!ReadXaSectorFromBin(baseSector, item->sector_4_bits, firstSector)) {
        SH_DBG("[XA] Play REJECTED: xaIdx=%u fileIdx=%u sector=%u — first-sector read failed",
               xaIdx, fileIdx, (uint32_t)item->sector_4_bits);
        Xa_SignalPlaybackFinished();
        return;
    }
    const uint8_t* headBuf = firstSector; /* first 8 bytes = subheader */
    int isStereo, srCode;
    ParseXaSubheader(headBuf[3], &isStereo, &srCode);
    int sampleRate = (srCode == 0) ? 37800 : 18900;

    uint8_t filterFile    = headBuf[0];
    uint8_t filterChannel = headBuf[1];

    /* Calculate number of sectors to read; audioLength_8 is in VSync frames. */
    uint32_t numSectors = CalculateSectorsFromDuration(item->audioLength_8_bits, sampleRate, isStereo);

    g_XaPlayer.baseSector       = baseSector;
    g_XaPlayer.xaIdx            = xaIdx;
    g_XaPlayer.currentSector    = item->sector_4_bits;
    g_XaPlayer.totalSectors     = numSectors;
    g_XaPlayer.remainingSectors = numSectors;
    g_XaPlayer.sampleRate       = sampleRate;
    g_XaPlayer.isStereo         = isStereo;
    g_XaPlayer.filterFile       = filterFile;
    g_XaPlayer.filterChannel    = filterChannel;
    g_XaPlayer.isPlaying        = 1;
    g_XaPlayer.needsInitialFill = 1;
    g_XaPlayer.finishSignaled   = 0;
    {
        Uint32 nowMs = SDL_GetTicks();
        uint32_t expMs = (uint32_t)(((uint64_t)numSectors * (XA_SAMPLES_PER_SECTOR / 2u) * 1000u) /
                                    (unsigned)sampleRate);
        SH_DBG("[XATIME] Play xaIdx=%u sectors=%u expMs=%u gapSinceLastFireMs=%u",
               xaIdx, numSectors, expMs, s_xaPrevFireMs ? (nowMs - s_xaPrevFireMs) : 0);
        s_xaPrevFireMs  = nowMs;
        s_xaPlayStartMs = nowMs;
        s_xaPadEndMs    = nowMs + (((uint32_t)item->audioLength_8_bits + 32u) * 1000u) / 60u;
        s_xaSeekEndMs   = Pc_XaSeek_LineDelayMs();
        if (s_xaSeekEndMs) s_xaSeekEndMs += nowMs;
    }
    SH_DBG("[XA] Play xaIdx=%u file=%u sector=%u sectors=%u %s %dHz filter=(%u,%u)",
           xaIdx, fileIdx, (uint32_t)item->sector_4_bits, numSectors,
           isStereo ? "stereo" : "mono", sampleRate, filterFile, filterChannel);
    /* Reset per-track ADPCM filter state. */
    memset(g_XaPlayer.lastSamples, 0, sizeof(g_XaPlayer.lastSamples));

    Sink_BeginTrack();
}

void XaPlayer_Stop(void) {
    if (g_XaPlayer.isPlaying) {
        SH_DBG("[XA] Stop xaIdx=%u (remaining=%u/%u sectors)",
               (unsigned)g_XaPlayer.xaIdx, g_XaPlayer.remainingSectors, g_XaPlayer.totalSectors);
    }

    Sink_Stop();

    g_XaPlayer.isPlaying = 0;
    Pc_Lip_Stop();
    XaOverride_Free();
    XaSide_Stop();
    /* Clear all the streaming-state flags that Sd_AudioStreamingCheck consults.
     * Skip when this Stop is the queued-Stop-before-Play in Sd_XaAudioPlayTaskAdd:
     * in that case Sd_TaskPoolExecute case 2 already preserves xaAudioIdx_4
     * for the upcoming Play, and the about-to-fire Play will re-set the flags. */
    Xa_SignalPlaybackFinished();
}

void XaPlayer_PlayWithParams(uint16_t xaIdx, uint16_t fileIdx, uint32_t sectorOffset, uint32_t numSectors) {
    /* Alternative entry point (not used yet). */
    (void)fileIdx;
    (void)sectorOffset;
    (void)numSectors;
    XaPlayer_Play(xaIdx);
}

static int MixAndPushFrames(unsigned int alBuffer, const int16_t* pcm, int frames, int channels) {
    static int16_t s_mixBuf[XA_SECTORS_PER_BUFFER * XA_SAMPLES_PER_SECTOR];
    uint32_t mixed = XaSide_Mix(pcm, s_mixBuf, (uint32_t)frames, channels);
    if (!Sink_PushChunk(alBuffer, mixed ? s_mixBuf : pcm, frames, channels)) {
        return 0;
    }
    XaSide_Advance(mixed);
    return 1;
}

/* Decode up to XA_SECTORS_PER_BUFFER matching sectors (or the next override WAV
 * chunk) into pcmBuffer and push to the active sink. Returns frames queued. */
static int FillAndQueueOne(unsigned int alBuffer) {
    if (g_XaPlayer.remainingSectors == 0 || !g_XaPlayer.pcmBuffer) return 0;

    if (s_ovActive) {
        const uint32_t chunkBytes = XA_SECTORS_PER_BUFFER * XA_SAMPLES_PER_SECTOR * sizeof(int16_t);
        int channels = g_XaPlayer.isStereo ? 2 : 1;
        uint32_t n = s_ovBytes - s_ovPos;
        int frames;
        if (n > chunkBytes) n = chunkBytes;
        if (n == 0) {
            g_XaPlayer.remainingSectors = 0;
            return 0;
        }
        memcpy(g_XaPlayer.pcmBuffer, s_ovPcm + s_ovPos, n);
        frames = (int)(n / (uint32_t)(channels * 2));
        if (!MixAndPushFrames(alBuffer, g_XaPlayer.pcmBuffer, frames, channels)) {
            return 0;
        }
        Pc_Lip_Feed(g_XaPlayer.xaIdx, g_XaPlayer.pcmBuffer, frames, g_XaPlayer.sampleRate, channels);
        s_ovPos += n;
        g_XaPlayer.remainingSectors = (s_ovPos >= s_ovBytes) ? 0 : g_XaPlayer.remainingSectors - 1;
        return frames;
    }

    int wantedMatches = (g_XaPlayer.remainingSectors > XA_SECTORS_PER_BUFFER)
                      ? XA_SECTORS_PER_BUFFER : (int)g_XaPlayer.remainingSectors;
    int16_t* pcmPtr = g_XaPlayer.pcmBuffer;
    int totalSamples = 0;
    int matchedCount = 0;
    /* Cap raw scan to avoid runaway if the channel ends prematurely. */
    int scanCap = wantedMatches * 32;

    while (matchedCount < wantedMatches && scanCap-- > 0) {
        uint8_t sectorData[XA_SECTOR_SIZE];
        if (!ReadXaSectorFromBin(g_XaPlayer.baseSector,
                                 g_XaPlayer.currentSector,
                                 sectorData)) {
            g_XaPlayer.remainingSectors = 0;
            break;
        }
        g_XaPlayer.currentSector++;

        /* Skip if this sector doesn't belong to our (file, channel) stream. */
        if (sectorData[0] != g_XaPlayer.filterFile ||
            sectorData[1] != g_XaPlayer.filterChannel) {
            continue;
        }

        int written = DecodeXaSector(sectorData, pcmPtr);
        pcmPtr += written;
        totalSamples += written;
        matchedCount++;
    }

    if (matchedCount == 0) {
        /* Channel ended early (scan cap or EOF without a matching sector).
         * Declare the stream drained so XaPlayer_Update can finish cleanly —
         * leaving remainingSectors nonzero strands isPlaying=1 with an empty
         * queue and the finished signal never fires. */
        g_XaPlayer.remainingSectors = 0;
        return 0;
    }
    if ((uint32_t)matchedCount >= g_XaPlayer.remainingSectors) {
        g_XaPlayer.remainingSectors = 0;
    } else {
        g_XaPlayer.remainingSectors -= (uint32_t)matchedCount;
    }

    int channels = g_XaPlayer.isStereo ? 2 : 1;
    int frames = totalSamples / channels;
    if (!MixAndPushFrames(alBuffer, g_XaPlayer.pcmBuffer, frames, channels)) {
        return 0;
    }
    Pc_Lip_Feed(g_XaPlayer.xaIdx, g_XaPlayer.pcmBuffer, frames, g_XaPlayer.sampleRate, channels);
    return frames;
}

void XaPlayer_Update(void) {
    if (s_xaPauseHold) return;
    if (!g_XaPlayer.isPlaying) return;

    if (s_xaSeekEndMs != 0) {
        Uint32 nowMs = SDL_GetTicks();
        if ((Sint32)(nowMs - s_xaSeekEndMs) < 0) return;
        /* The seek is over: the clocks were stamped at Play, so move them
         * to the real start of audio. */
        s_xaPadEndMs   += nowMs - s_xaPlayStartMs;
        s_xaPlayStartMs = nowMs;
        s_xaSeekEndMs   = 0;
    }

    if (UseSoftwareSink()) {
        while (g_XaPlayer.remainingSectors > 0 &&
               PsyX_AudioGetQueuedXaFrames() < XA_QUEUE_TARGET_FRAMES) {
            if (FillAndQueueOne(0) <= 0)
                break;
        }

        if (g_XaPlayer.remainingSectors == 0 && !g_XaPlayer.finishSignaled) {
            g_XaPlayer.finishSignaled = 1;
            PsyX_AudioFinishXa();
        }
        if (g_XaPlayer.remainingSectors != 0 || !PsyX_AudioIsXaDrained())
            return;
    } else {
#if !defined(SH_NO_OPENAL)
        /* On first Update after Play: queue all buffers fresh (none are
         * processed because nothing has been queued or played yet). */
        if (g_XaPlayer.needsInitialFill) {
            int queued = 0;
            for (int i = 0; i < XA_NUM_BUFFERS && g_XaPlayer.remainingSectors > 0; i++) {
                if (FillAndQueueOne(g_XaPlayer.alBuffers[i]) > 0) queued++;
            }
            g_XaPlayer.needsInitialFill = 0;

            if (queued > 0) {
                alSourcePlay(g_XaPlayer.alSource);
            }
            return;
        }

        /* Refill any buffers that have finished playing back. */
        ALint processed = 0;
        alGetSourcei(g_XaPlayer.alSource, AL_BUFFERS_PROCESSED, &processed);
        while (processed > 0 && g_XaPlayer.remainingSectors > 0) {
            ALuint buf;
            alSourceUnqueueBuffers(g_XaPlayer.alSource, 1, &buf);
            FillAndQueueOne(buf);
            processed--;
        }

        /* If the source underran (e.g. paused mid-stream), re-kick. */
        ALint sourceState = 0;
        alGetSourcei(g_XaPlayer.alSource, AL_SOURCE_STATE, &sourceState);
        if (sourceState != AL_PLAYING && g_XaPlayer.remainingSectors > 0) {
            alSourcePlay(g_XaPlayer.alSource);
        }

        /* Detect end-of-playback: no more sectors AND source not playing.
         * AL_INITIAL counts too — if the initial fill found zero matching
         * sectors the source never started and would never reach AL_STOPPED. */
        if (g_XaPlayer.remainingSectors != 0 || sourceState == AL_PLAYING)
            return;
#endif
    }

    /* PSX pacing: hold the finished signal until the vblank-watchdog
     * moment (see s_xaPadEndMs). An explicit XaPlayer_Stop (skip / next
     * line preempting) still signals immediately. Wrap-safe compare. */
    if ((Sint32)(SDL_GetTicks() - s_xaPadEndMs) < 0) {
        return;
    }
    SH_DBG("[XA] finished xaIdx=%u (drained) playedMs=%u", (unsigned)g_XaPlayer.xaIdx,
           (unsigned)(SDL_GetTicks() - s_xaPlayStartMs));
    if (UseSoftwareSink() && g_XaPlayer.xaIdx == XA_FILE_IDX) {
        SsSetSerialAttr(0, 0, 0);
    }
    g_XaPlayer.isPlaying = 0;
    Pc_Lip_Stop();
    XaOverride_Free();
    Xa_SignalPlaybackFinished();

    /* A text-box file mixed into this line outlasted it: the rest plays on its own. */
    {
        unsigned char* pcm;
        uint32_t       bytes;
        int            rate, stereo;
        if (XaSide_TakeRest(&pcm, &bytes, &rate, &stereo)) {
            StartFilePcm(pcm, bytes, rate, stereo, 0);
            SH_DBG("[XA] mixed file continues alone after xaIdx line ended");
        }
    }
}

/* True only while the voice is ACTUALLY producing audio — the true-drain
 * condition at XaPlayer_Update above, negated, but EXCLUDING the
 * s_xaPadEndMs tail. isPlaying stays 1 through the pad window (the
 * isPlaying=0 clear is behind the pad guard), so during the ~490ms pad this
 * returns 0 while Sd_AudioStreamingCheck() still reports 1.
 *
 * The subtitle page-advance gate (pcVoiceHold, map_msg_display.c) uses THIS
 * instead of the padded streaming flag: on PSX pages advanced on the authored
 * ~J page timer alone (no voice gate), so gating on the padded flag added a
 * redundant ~0.5s inter-line gap that accumulated across a voiced cutscene
 * (the map6_s04 Flauros desync). Releasing at real audio drain restores the
 * authored pacing while still preventing PC's instant next-line SD_Call from
 * cutting a genuinely-still-playing voice (the PR#17 anti-overlap fix). The
 * pad itself stays intact for its other consumers (the map6_s04 step-43
 * inter-DMS barrier, BGM transitions). */
int Xa_IsVoiceAudioDraining(void) {
    if (!g_XaPlayer.isPlaying) {
        return 0;
    }
    if (g_XaPlayer.remainingSectors > 0) {
        return 1;
    }
    if (UseSoftwareSink()) {
        return !PsyX_AudioIsXaDrained();
    }
#if !defined(SH_NO_OPENAL)
    {
        ALint st = 0;
        if (g_XaPlayer.alSource) {
            alGetSourcei(g_XaPlayer.alSource, AL_SOURCE_STATE, &st);
        }
        return (st == AL_PLAYING || st == AL_PAUSED);
    }
#else
    return 0;
#endif
}

/* The seek model's clock stops with the voice, or a console freeze would use
 * up the wait before a line while that line stood still. */
void XaPlayer_SetPauseHold(int hold) {
    Pc_XaSeek_SetPauseHold(hold);

    hold = hold ? 1 : 0;
    if (hold == s_xaPauseHold) {
        return;
    }
    s_xaPauseHold = hold;

    if (hold) {
        s_xaPauseStartMs = SDL_GetTicks();
        if (UseSoftwareSink()) {
            PsyX_AudioSetXaPaused(1);
        } else {
#if !defined(SH_NO_OPENAL)
            if (g_XaPlayer.isPlaying && g_XaPlayer.alSource) {
                alSourcePause(g_XaPlayer.alSource);
            }
#endif
        }
        Pc_Lip_Hold(1);
    } else {
        Uint32 heldMs = SDL_GetTicks() - s_xaPauseStartMs;

        /* Shift the pacing/diagnostic clocks so the held time doesn't count
         * as playback: the pad watchdog and [XATIME] resume where the freeze
         * began. */
        s_xaPadEndMs    += heldMs;
        s_xaPlayStartMs += heldMs;
        s_xaPrevFireMs  += heldMs;
        if (s_xaSeekEndMs != 0) s_xaSeekEndMs += heldMs;
        if (UseSoftwareSink()) {
            PsyX_AudioSetXaPaused(0);
            Pc_Lip_Hold(0);
        } else {
            Pc_Lip_Hold(0);
#if !defined(SH_NO_OPENAL)
            if (g_XaPlayer.isPlaying && g_XaPlayer.alSource) {
                ALint st = 0;
                alGetSourcei(g_XaPlayer.alSource, AL_SOURCE_STATE, &st);
                if (st == AL_PAUSED) {
                    alSourcePlay(g_XaPlayer.alSource);
                }
            }
#endif
        }
    }
}

void XaPlayer_SetVolume(int16_t volLeft, int16_t volRight) {
    if (UseSoftwareSink()) {
        if (volLeft < 0) volLeft = 0;
        if (volLeft > 127) volLeft = 127;
        if (volRight < 0) volRight = 0;
        if (volRight > 127) volRight = 127;
        SpuSetCommonCDVolume((short)(volLeft << 8), (short)(volRight << 8));
        return;
    }
#if !defined(SH_NO_OPENAL)
    if (!g_XaPlayer.alSource) {
        return;
    }
    /* Match PSX scaling: (vol * globalVolumeXa_E) >> 7 then map 0..127 to 0..1
     * OpenAL gain. Per Sd_SetVolXa in sd_call.c. Divide by 127 to normalize,
     * NOT by 84 which overdrove voices well past max gain. */
    {
        int vol = (volLeft + volRight) / 2;
        if (vol < 0) vol = 0;
        float gain = (float)vol / 127.0f;
        if (gain > 1.0f) gain = 1.0f;
        s_XaGameGain = gain;
        alSourcef(g_XaPlayer.alSource, AL_GAIN, gain * g_PcXaVolume);
    }
#endif
}

/* Set the master XA volume [0,1] and re-apply it to the live sink so an
 * in-game options-menu / console change is audible immediately. */
void XaPlayer_SetMasterVolume(float v) {
    if (v < 0.0f) v = 0.0f;
    if (v > 1.0f) v = 1.0f;
    g_PcXaVolume = v;
    if (UseSoftwareSink()) {
        PsyX_AudioSetXaMasterGain((double)v);
    } else {
#if !defined(SH_NO_OPENAL)
        if (g_XaPlayer.alSource) {
            alSourcef(g_XaPlayer.alSource, AL_GAIN, s_XaGameGain * g_PcXaVolume);
        }
#endif
    }
}

int XaPlayer_PlayFile(const char* path)
{
    unsigned char* pcm;
    uint32_t       bytes, wavMs;
    int            rate = 0, stereo = 0;

    if (!g_PcConfig.allowLooseFiles) return 0;

    /* A disc line still producing audio keeps playing (the box can sit over
     * the tail of a longer stream) and the file is mixed into it; its pad
     * tail (audio drained, finish signal pending) may be cut instead. */
    if (g_XaPlayer.isPlaying && g_XaPlayer.xaIdx != XA_FILE_IDX && Xa_IsVoiceAudioDraining()) {
        return XaSide_Start(path, g_XaPlayer.sampleRate, g_XaPlayer.isStereo);
    }

    /* Load and decode the WAV BEFORE stopping any active voice/pad tail so a
     * missing or corrupt file never cuts off ongoing playback. */
    if (!XaWav_Load(path, &pcm, &bytes, &rate, &stereo)) return 0;

    if (g_XaPlayer.isPlaying) {
        XaPlayer_Stop();
    }
    wavMs = StartFilePcm(pcm, bytes, rate, stereo, 1);
    SH_DBG("[XA] file %s %s %dHz %ums", path, stereo ? "stereo" : "mono", rate, wavMs);
    return 1;
}

int XaPlayer_FileAudible(void)
{
    if (XaSide_Active()) return 1;
    return g_XaPlayer.xaIdx == XA_FILE_IDX && Xa_IsVoiceAudioDraining();
}

void XaPlayer_StopFile(void)
{
    XaSide_Stop();
    if (g_XaPlayer.isPlaying && g_XaPlayer.xaIdx == XA_FILE_IDX) {
        if (UseSoftwareSink()) {
            SsSetSerialAttr(0, 0, 0);
        }
        XaPlayer_Stop();
    }
}
