//-------------------------------------------------------------------------
/*
Copyright (C) 1996, 2003 - 3D Realms Entertainment
Copyright (C) 2026 - Darkcrafter07

This file is part of Duke Nukem 3D version 1.5 - Atomic Edition

Duke Nukem 3D is free software; you can redistribute it and/or
modify it under the terms of the GNU General Public License
as published by the Free Software Foundation; either version 2
of the License, or (at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  

See the GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with this program; if not, write to the Free Software
Foundation, Inc., 59 Temple Place - Suite 330, Boston, MA  02111-1307, USA.

Original Source: 1996 - Todd Replogle
Prepared for public release: 03/21/2003 - Charlie Wiederhold, 3D Realms
*/
//-------------------------------------------------------------------------

// SNDEXT.H - Double-Buffered GRP audio streaming subsystem.
// Aka "sounds.c extended". Plays long snd files with low RAM consumption.

#ifndef _SNDEXT_STREAM_PUBLIC_
#define _SNDEXT_STREAM_PUBLIC_

#include "types.h"

#pragma pack(push, 1)

// Supported sound stream container formats
#define FMT_UNKNOWN    0
#define FMT_VOC        1
#define FMT_WAV_PCM    2
#define FMT_WAV_ADPCM  3

// Advanced Dynamic RAW PCM Audio Stream Window Tracker
// Runtime voice configuration structure tracking active hardware slots
typedef struct
{
    long file_handle;               // Active stream file descriptor index
    long remaining_bytes;           // Total unread data ceiling inside track
    long chunk_offsets[128];        // Fixed dimension explicit array allocation bounds
    long total_chunks;              // Total extracted wave blocks inside soundtrack
    long current_chunk;             // Active chunk sequence running pointer
    long chunk_size;                // Base capacity of single cache block (16384 bytes)
    long current_chunk_size;        // Size of the currently processing block
    long next_chunk_size;           // Size of the next processing block
    int voice_handle;               // Returned active voice node token from MV_PlayRaw
    int active_page;                // Active toggle memory window selector (0 or 1)
    char playing;                   // Status flag monitoring state loops
    byte *audio_windows[2];         // Just two pointers - 8 bytes in overall
    unsigned long sample_rate;      // Extracted VOC sample rate (fixed per file)
    short current_stream_num;       // Current playing file ID (-1 if silence)
    int is_adpcm;                   // Flags: 1 - ADPCM, 0 - PCM
    int stream_format;              // Current detected format from the "FMT" defines
    int adpcm_predictor;            // Current predicted PCM16 sound level
    int adpcm_step_index;           // Current step table index (0..88)
    int adpcm_resample_acc;         // 
    int adpcm_bits;                 // Stream bit-depth: 2, 3 or 4 bits
    int adpcm_block_align;          // WAV block_align (bytes per IMA block)
    int adpcm_block_pos;            // Bytes consumed inside current block payload
    int adpcm_block_payload_size;   // Payload bytes per block (block_align - 4)
    long data_start_offset;         // Offset of first ADPCM block in file
    unsigned int adpcm_bit_buf;     // LSB-first bit-stream accumulator for 2/3/4/5-bit ADPCM
    int adpcm_bit_cnt;              // Valid unread bits currently held in adpcm_bit_buf
} sound_stream_t;

#pragma pack(pop)

// === The ingame full-ram-load SFX ADPCM streaming structure - START  ===
// UNUSED since the full RAM ADPCM playback is supported natively in Multivoc.
// This one below can do it without modifying multivoc but at cost of some
// stutters due to streaming from fully RAM loaded through small 8KB chunks.
	/*    !!!That's why it's DISABLED starting with this line!!!
// Needs as much RAM as it weights inside a GRP file or on a drive.

// A page buffer size per voice for full-RAM loaded ADPCM streaming
#define ADPCM_RAM_PAGE_SZ    4096   // Size in bytes

typedef struct // Ingame runtime voice context for double-buffered streaming of RAM-cached DVI/IMA ADPCM SFX
{
    int active;                     // 1 if this voice slot is currently allocated and playing, 0 if free
    int finishing;                  // Reserved state flag for tail-drain / multi-stage shutdown modes
    int sound_num;                  // Duke3D sound ID (index into Sound[] array) owning this voice
    int voice_handle;               // Active Multivoc voice token returned by MV_PlayRaw()
    int active_page;                // Index of the half-buffer currently playing in DMA (0 or 1)
    int priority;                   // Multivoc playback priority level (from soundpr[sound_num])
    int pitchoffset;                // Multivoc pitch shift in cents (1200 cents = 1 octave)
    int angle;                      // 3D panning angle relative to listener (0..31, reserved for 3D mix)
    int distance;                   // 3D attenuation distance from listener (0..255, reserved for 3D mix)
    long last_swap_clock;           // Engine totalclock (120 Hz) timestamp of the last page swap
    long page_ticks;                // Duration of one decoded PCM page measured in 120 Hz engine ticks
    long samples_played_acc;        // Fractional sample counter used for clock-driven ring synchronization
    const unsigned char *data_ptr;  // Read cursor pointing into the compressed ADPCM payload in cache1d RAM
    long bytes_rem;                 // Unread compressed payload bytes remaining in the ADPCM 'data' chunk
    long sample_rate;               // Native source sample rate in Hz (e.g. 11025, 16000, 22050)
    int adpcm_bits;                 // IMA ADPCM bit-depth per sample (2, 3, 4, or 5 bits)
    int block_align;                // Byte size of one IMA ADPCM block (including its 4-byte header)
    int block_pos;                  // Payload bytes consumed so far inside the current IMA block
    int block_payload_size;         // Total compressed payload bytes per IMA block (block_align - 4)
    int predictor;                  // Current 16-bit signed predicted PCM sample value (-32768..32767)
    int step_index;                 // Current index into the 89-entry IMA step size lookup table (0..88)
    int resample_acc;               // Bresenham-style accumulator for nearest-sample resampling to MixRate
    unsigned int bit_buf;           // LSB-first bit-stream accumulator for sub-byte codes (2/3/5-bit modes)
    int bit_cnt;                    // Number of valid unread bits currently sitting in bit_buf
    int next_page_size;             // Valid PCM8 byte count pre-decoded into the standby lookahead page
} adpcm_ram_voice_t;

        */ //Close the "C" style comment since this line & enable all code below!!!
// === The ingame full-ram-load SFX ADPCM streaming structure - FINISH ===

// Public streaming API prototypes
void FX_PlaySoundStream(const char *filename, char looped_flag);
void FX_ServiceVocStream(void);
void FX_StopVocStream(void);
void soundstream(short num);
void pausesound(int toggle);
void pausesoundticks(long ticks);

int FX_PlayADPCMRamCached(const unsigned char *wav_ptr, long wav_len, short num,
                          int pitchoffset, int angle, int distance, int priority);
void FX_StopAllADPCMRamVoices(void);
void FX_ShutdownADPCMRamPool(void);

void FX_BatchConvertSoundsToADPCM(int target_bits);
void FX_BatchConvertADPCMToPCM(int out_wav_mode); // 0 = VOC, 1 = PCM WAV

// Global stream context pointer shared across the subsystem
extern sound_stream_t *sound_stream_ctx;

#endif // _SNDEXT_STREAM_PUBLIC_
