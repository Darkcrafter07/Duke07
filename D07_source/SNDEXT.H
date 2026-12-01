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

// SNDEXT.H - Multi-Stream Seamless Ring-Buffered 16-bit Audio Subsystem.
// Plays large VOC, PCM WAV (8/16-bit) and IMA/DVI ADPCM WAV (2/3/4/5-bit) files
// directly from disk/GRP with native sample rate, pitch, 3D panning and looping,
// using zero cache1d RAM.

#ifndef _SNDEXT_STREAM_PUBLIC_
#define _SNDEXT_STREAM_PUBLIC_

#include "types.h"

// Threshold in bytes: files larger than this are streamed from disk/GRP
// instead of being loaded into Build cache1d RAM.
#define SNDSTREAMSIZETHRESH   262144L

// Maximum concurrent disk/GRP audio streams (6 slots * 32 KB = 192 KB static RAM)
#define MAX_SFX_STREAMS       6
#define STREAM_HALF_BYTES     16384
#define STREAM_RING_BYTES     (STREAM_HALF_BYTES * 2)

// Supported sound stream container formats
#define FMT_UNKNOWN           0
#define FMT_VOC               1
#define FMT_WAV_PCM           2
#define FMT_WAV_ADPCM         3

#pragma pack(push, 1)

typedef struct
{
    int           active;                  // 1 if slot is active, 0 if free
    long          file_handle;             // Active stream file descriptor (kopen4group_stream)
    long          remaining_bytes;         // Total unread payload bytes remaining
    long          data_start_offset;       // File offset of first audio payload byte
    long          data_total_bytes;        // Total payload bytes in audio chunk
    int           voice_handle;            // Active Multivoc voice token
    int           play_half;               // Ring half currently playing (0 or 1)
    unsigned long last_byte_pos;           // Last observed byte offset inside 32 KB ring
    long          drain_bytes_left;        // Remaining valid audio bytes before EOF stop
    byte         *ring_buf;                // Pointer to contiguous 32 KB ring buffer

    short         sound_num;               // Duke3D sound ID (index into Sound[])
    short         sprite_idx;              // Owner sprite index (-1 if non-sprite / 2D)
    long          x, y, z;                 // 3D world coordinates for 3D panning
    int           is_3d;                   // 1 if 3D positioned sound, 0 if 2D/looped
    int           looped;                  // 1 if looped (soundm[num] & 1), 0 if one-shot
    int           pitchoffset;             // Multivoc pitch offset in cents
    int           angle;                   // Current 3D pan angle (0..31)
    int           distance;                // Current 3D attenuation distance (0..255)
    int           priority;                // Multivoc voice priority

    unsigned long sample_rate;             // Native source sample rate (Hz)
    int           src_bits;                // Source bit depth (8/16 for PCM, 2..5 for ADPCM)
    int           out_bits;                // Output buffer bit depth (16 if NumBits==16 & src>8, else 8)
    int           stream_format;           // FMT_VOC / FMT_WAV_PCM / FMT_WAV_ADPCM
    int           started_playback;
    int           fade_in_samples;

    // IMA/DVI ADPCM decoder state (preserved across 16 KB half-buffer refills)
    int           adpcm_predictor;         // Current predicted 16-bit signed sample
    int           adpcm_step_index;        // Current step table index (0..88)
    int           adpcm_bits;              // ADPCM bit-depth (2, 3, 4 or 5)
    int           adpcm_block_align;       // WAV nBlockAlign (bytes per IMA block)
    int           adpcm_block_pos;         // Payload bytes consumed inside current block
    int           adpcm_block_payload_size;// Payload bytes per IMA block (block_align - 4)
    unsigned int  adpcm_bit_buf;           // LSB-first bit-stream accumulator
    int           adpcm_bit_cnt;           // Unread bits currently in adpcm_bit_buf

    // VOC sub-block parser state
    long          voc_block_rem;           // Remaining bytes in current VOC data block
    long          voc_loop_offset;         // File offset after VOC 0x06 loop-start block
    int           voc_loop_count;          // Remaining finite repeats for VOC 0x07
    int           voc_silence;             // 1 if emitting VOC 0x03 silence samples
} sound_stream_t;

#pragma pack(pop)

// Public streaming API
int  FX_IsStreamableSize(short num);
int  FX_PlaySoundStreamEx(short num, short sprite_idx, long x, long y, long z,
                          int is_3d, int pitchoffset, int angle, int distance);
void FX_ServiceVocStream(void);
void FX_UpdateStream3D(short num, int angle, int distance);
void FX_StopStreamSound(short num);
void FX_StopVocStream(void);
int  FX_IsStreamSoundPlaying(short num);

// Legacy single-argument wrapper (used by animlib / cutscene playback)
void soundstream(short num);

// Hardware DSP pause helpers
void pausesound(int toggle);
void pausesoundticks(long ticks);

// 2-way batch VOC/WAV <-> IMA/DVI ADPCM WAV converter
void CNV_SND_FX_BatchConvertSoundsToADPCM(int target_bits);
void CNV_SND_FX_BatchConvertADPCMToPCM(int out_wav_mode); // 0 = VOC, 1 = PCM WAV

extern sound_stream_t *sound_stream_ctx;

#endif // _SNDEXT_STREAM_PUBLIC_


