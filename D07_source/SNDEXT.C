//-------------------------------------------------------------------------
/*
Copyright (C) 1996, 2003 - 3D Realms Entertainment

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

//=========================================================================
// SNDEXT.C - Multi-Stream Seamless Ring-Buffered 16-bit Audio Subsystem.
// Aka "sounds.c extended" and VOC2WAV converter by Darkcrafter07, (c) 2026.
//
// Features:
//  1. Streams large SFX, voice-overs, ambient loops and cutscene audio
//     (> SNDSTREAMSIZETHRESH, or explicitly via soundstream()) directly from
//     loose disk files or .GRP archives with ZERO Build cache1d RAM usage.
//  2. Supports Creative .VOC (blocks 0x01/0x02/0x03/0x06/0x07/0x09),
//     uncompressed PCM .WAV (8-bit & 16-bit), and compressed Intel/DVI
//     IMA ADPCM .WAV (2, 3, 4, and 5 bits/sample).
//  3. True 16-bit signed output via FX_PlayLoopedRaw16 / FX_PlayLoopedRaw163D
//     when NumBits == 16 (with automatic 8-bit unsigned fallback when
//     NumBits == 8).
//  4. Built-in 2-way batch VOC/WAV <-> IMA/DVI ADPCM WAV converter.
//
//**************************************************************************
// SEAMLESS 32 KB RING-BUFFER & MULTIVOC INTEGRATION RULES [DO's & DON'Ts]
//**************************************************************************
// 1. SINGLE CONTINUOUS LOOPED VOICE PER STREAM (NO VOICE RESTARTS):
//    - Each stream slot owns a contiguous 32 KB static ring buffer split
//      into two 16 KB halves ([0..16383] and [16384..32767]).
//    - Both halves are pre-filled at start and submitted ONCE to Multivoc
//      as a looped raw voice (FX_PlayLoopedRaw* / FX_PlayLoopedRaw16*).
//    - Never stop/restart Multivoc voices between 16 KB chunks: restarting
//      a voice causes DMA gaps and audible clicks on chunk boundaries.
//    - Instead, FX_ServiceVocStream() polls FX_GetPosition() and refills
//      whichever 16 KB half the mixer cursor just left, using quarter-window
//      crossing checks to stay immune to IRQ position jitter.
//
// 2. NATIVE SAMPLE RATE, PITCH, 3D PANNING & LOOPING IN MULTIVOC:
//    - Pass the file's native sample_rate and Duke3D pitchoffset directly
//      into Multivoc (zero CPU resampling overhead on i486SX/DX).
//    - 3D streams update angle and distance on every tick via
//      pan3dsound() -> FX_UpdateStream3D() -> FX_Pan3D().
//    - Looped sounds (soundm[num] & 1) wrap seamlessly to data_start_offset
//      inside Stream_RefillRingHalf(); one-shot streams pad the tail with
//      silence (0 for 16-bit, 128 for 8-bit) and close cleanly once drained.
//
// 3. RIFF CHUNK PARSER & IMA/DVI ADPCM DECODER (2, 3, 4, 5 BITS):
//    - Always scan RIFF chunks dynamically to locate 'fmt ' and 'data'
//      (never hardcode 0x2C, as Cool Edit / Audition add 'fact'/'LIST' tags).
//    - Every IMA block starts with a 4-byte header: int16 initial predictor
//      (emitted as the 1st sample of the block), uint8 step_index (0..88),
//      and 1 reserved byte.
//    - Preserve bit_buf / bit_cnt across 16 KB half-buffer refills so sub-byte
//      codes (3-bit and 5-bit modes) never lose synchronization.
//
// 4. AUTOMATIC SIZE ROUTING & CACHE1D ISOLATION:
//    - Loose files on disk override .GRP entries in kopen4group_stream().
//    - sound() and xyzsound() check FX_IsStreamableSize(num): files above
//      SNDSTREAMSIZETHRESH route to FX_PlaySoundStreamEx(); smaller files
//      cache in cache1d and play natively through Multivoc.
//    - Stream contexts live in static BSS memory outside cache1d: NEVER pass
//      sound_stream_ctx to suckcache().
//**************************************************************************

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <direct.h>
#include <dos.h>
#include <io.h>

#include "types.h"
#include "develop.h"
#include "util_lib.h"
#include "duke3d.h"
#include "sndcards.h"
#include "fx_man.h"
#include "sndext.h"

#define LOUDESTVOLUME      150
#define ADPCM_ERR_LEN      128
#define ADPCM_PACKED_BUFSZ 2048

// External hardware and mixer config variables from Duke3D
extern int32 FXDevice, MusicDevice;
extern int32 FXVolume, MusicVolume;
extern int32 SoundToggle, MusicToggle;
extern int32 VoiceToggle, AmbianceToggle;
extern int32 NumVoices, NumChannels;
extern int32 NumBits, MixRate, MidiPort, ReverseStereo;
extern short soundm[];

extern char cnv_override_basename;

// Static stream pool & contiguous 32 KB ring buffers (zero cache1d usage)
static sound_stream_t s_streams[MAX_SFX_STREAMS];
static byte s_stream_rings[MAX_SFX_STREAMS][STREAM_RING_BYTES];
static int s_streams_initialized = 0;
static int s_next_stream_slot = 0; // to search for a free slot in circles

sound_stream_t *sound_stream_ctx = s_streams;
char s_adpcm_last_err[ADPCM_ERR_LEN] = "NONE";

//=========================================================================
// IMA / DVI ADPCM Lookup Tables
//=========================================================================
static const int stepSizADPCMTabDVI[89] =
{
    7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45,
    50, 55, 60, 66, 73, 80, 88, 97, 107, 118, 130, 143, 157, 173, 190, 209, 230,
    253, 279, 307, 337, 371, 408, 449, 494, 544, 599, 658, 724, 796, 876, 963,
    1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327,
    3660, 4026, 4428, 4871, 5358, 5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487,
    12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767
};

static const int idxAdjADPCMTabDVI2b[] = { -1, 2 };
static const int idxAdjADPCMTabDVI3b[] = { -1, -1, 1, 2 };
static const int idxAdjADPCMTabDVI4b[] = { -1, -1, -1, -1, 2, 4, 6, 8 };
static const int idxAdjADPCMTabDVI5b[] = { -1, -1, -1, -1, -1, -1, -1, -1,
                                            1,  2,  4,  6,  8, 10, 13, 16 };

static short Decode_ADPCM_DVI_smp(int code, int bits, int *predictor, int *step_index)
{
    int i, step, vpdiff, sign_mask, mag_mask, sign, magnitude;

    sign_mask = 1 << (bits - 1);
    mag_mask  = sign_mask - 1;
    step      = stepSizADPCMTabDVI[*step_index];
    sign      = code & sign_mask;
    magnitude = code & mag_mask;

    vpdiff = 0;
    for (i = bits - 2; i >= 0; i--)
    {
        if (magnitude & (1 << i))
        {
            vpdiff += (step >> ((bits - 2) - i));
        }
    }
    vpdiff += (step >> (bits - 1));

    if (sign)
    {
        *predictor -= vpdiff;
        if (*predictor < -32768) *predictor = -32768;
    }
    else
    {
        *predictor += vpdiff;
        if (*predictor > 32767) *predictor = 32767;
    }

    if (bits == 2)      *step_index += idxAdjADPCMTabDVI2b[magnitude & 1];
    else if (bits == 3) *step_index += idxAdjADPCMTabDVI3b[magnitude & 3];
    else if (bits == 4) *step_index += idxAdjADPCMTabDVI4b[magnitude & 7];
    else                *step_index += idxAdjADPCMTabDVI5b[magnitude & 15];

    if (*step_index < 0)  *step_index = 0;
    if (*step_index > 88) *step_index = 88;

    return (short)(*predictor);
}

static void Stream_EnsureInit(void)
{
    int i;
    if (s_streams_initialized)
    {
        return;
    }
    memset(s_streams, 0, sizeof(s_streams));
    for (i = 0; i < MAX_SFX_STREAMS; i++)
    {
        s_streams[i].file_handle = -1;
        s_streams[i].sound_num   = -1;
        s_streams[i].sprite_idx  = -1;
        s_streams[i].ring_buf    = s_stream_rings[i];
    }
    s_streams_initialized = 1;
}

//=========================================================================
// Container & Format Analyzer (executed once when stream starts)
//=========================================================================
#define STREAM_ANALYZE_HDR_SZ 32
static int Stream_AnalyzeContainer(sound_stream_t *ctx, long file_len)
{
    int fmt_found, fmt_tag, channels, bits_per_smp, block_align;
    long pos, chunk_size, hdr_off;
    unsigned long rate;
    unsigned char hdr[STREAM_ANALYZE_HDR_SZ];

    if (ctx->file_handle < 0 || file_len <= 24)
    {
        return 0;
    }

    klseek_stream(ctx->file_handle, 0L, SEEK_SET);
    if (kread_stream(ctx->file_handle, hdr, 24) != 24)
    {
        return 0;
    }

    // 1. Creative Voice File (.VOC)
    if (memcmp(hdr, "Creative Voice File", 19) == 0)
    {
        hdr_off = (long)(*(hdr + 0x14) | (*(hdr + 0x15) << 8));
        if (hdr_off < 26 || hdr_off >= file_len)
        {
            return 0;
        }

        ctx->stream_format     = FMT_VOC;
        ctx->sample_rate       = 11025;
        ctx->src_bits          = 8;
        ctx->out_bits          = 8;
        ctx->data_start_offset = hdr_off;
        ctx->data_total_bytes  = file_len - hdr_off;
        ctx->remaining_bytes   = ctx->data_total_bytes;
        ctx->voc_block_rem     = 0;
        ctx->voc_loop_offset   = 0;
        ctx->voc_loop_count    = 0;
        ctx->voc_silence       = 0;

        klseek_stream(ctx->file_handle, hdr_off, SEEK_SET);
        return 1;
    }

    // 2. RIFF / WAVE Container (PCM or IMA/DVI ADPCM)
    if (memcmp(hdr, "RIFF", 4) == 0 && memcmp(hdr + 8, "WAVE", 4) == 0)
    {
        fmt_found    = 0;
        fmt_tag      = 0;
        channels     = 1;
        rate         = 11025;
        block_align  = 1;
        bits_per_smp = 8;

        pos = 12;
        klseek_stream(ctx->file_handle, pos, SEEK_SET);
        while ((pos + 8) <= file_len)
        {
            if (kread_stream(ctx->file_handle, hdr, 8) != 8)
            {
                break;
            }
            chunk_size = (long)(*(hdr + 4) | (*(hdr + 5) << 8) |
                                (*(hdr + 6) << 16) | ((long)*(hdr + 7) << 24));
            if (chunk_size < 0 || (pos + 8 + chunk_size) > file_len)
            {
                break;
            }

            if (memcmp(hdr, "fmt ", 4) == 0 && chunk_size >= 16)
            {
                if (kread_stream(ctx->file_handle, hdr + 8, 16) != 16)
                {
                    break;
                }
                fmt_tag      = (int)(*(hdr + 8) | (*(hdr + 9) << 8));
                channels     = (int)(*(hdr + 10) | (*(hdr + 11) << 8));
                rate         = (unsigned long)(*(hdr + 12) | (*(hdr + 13) << 8) |
                                               (*(hdr + 14) << 16) | ((long)*(hdr + 15) << 24));
                block_align  = (int)(*(hdr + 20) | (*(hdr + 21) << 8));
                bits_per_smp = (int)(*(hdr + 22) | (*(hdr + 23) << 8));
                fmt_found    = 1;
            }
            else if (memcmp(hdr, "data", 4) == 0)
            {
                if (!fmt_found || channels != 1 || chunk_size <= 4)
                {
                    return 0;
                }

                ctx->sample_rate       = (rate > 0) ? rate : 11025;
                ctx->data_start_offset = pos + 8;
                ctx->data_total_bytes  = chunk_size;
                ctx->remaining_bytes   = chunk_size;
                klseek_stream(ctx->file_handle, ctx->data_start_offset, SEEK_SET);

                if (fmt_tag == 1 && (bits_per_smp == 8 || bits_per_smp == 16))
                {
                    ctx->stream_format = FMT_WAV_PCM;
                    ctx->src_bits      = bits_per_smp;
                    ctx->out_bits      = (bits_per_smp == 16 && NumBits == 16) ? 16 : 8;
                    return 1;
                }
                else if (fmt_tag == 0x0011 && bits_per_smp >= 2 && bits_per_smp <= 5 &&
                         block_align > 4 && block_align <= ADPCM_PACKED_BUFSZ)
                {
                    ctx->stream_format            = FMT_WAV_ADPCM;
                    ctx->src_bits                 = bits_per_smp;
                    ctx->out_bits                 = (NumBits == 16) ? 16 : 8;
                    ctx->adpcm_bits               = bits_per_smp;
                    ctx->adpcm_block_align        = block_align;
                    ctx->adpcm_block_payload_size = block_align - 4;
                    ctx->adpcm_block_pos          = ctx->adpcm_block_payload_size;
                    ctx->adpcm_bit_buf            = 0;
                    ctx->adpcm_bit_cnt            = 0;
                    ctx->adpcm_predictor          = 0;
                    ctx->adpcm_step_index         = 0;
                    return 1;
                }
                return 0;
            }

            pos += 8 + chunk_size + (chunk_size & 1);
            klseek_stream(ctx->file_handle, pos, SEEK_SET);
        }
    }

    return 0;
}

static void Stream_RewindToStart(sound_stream_t *ctx)
{
    klseek_stream(ctx->file_handle, ctx->data_start_offset, SEEK_SET);
    ctx->remaining_bytes          = ctx->data_total_bytes;
    ctx->adpcm_bit_buf            = 0;
    ctx->adpcm_bit_cnt            = 0;
    ctx->adpcm_predictor          = 0;
    ctx->adpcm_step_index         = 0;
    ctx->adpcm_block_pos          = ctx->adpcm_block_payload_size;
    ctx->voc_block_rem            = 0;
    ctx->voc_loop_offset          = 0;
    ctx->voc_loop_count           = 0;
    ctx->voc_silence              = 0;
}

//=========================================================================
// Fill one 16 KB half-buffer from a PCM WAV stream
//=========================================================================
#define STREAM_TMP_PCM_SZ  2048
#define STREAM_VOC_HDR_SZ  16
#define STREAM_IMA_HDR_SZ  4

static int Stream_FillHalf_PCM(sound_stream_t *ctx, byte *dst_buf)
{
    long to_read, got, i;
    signed short *s16;

    if (ctx->remaining_bytes <= 0)
    {
        return 0;
    }

    // Case A: 8-bit PCM WAV -> 8-bit output OR 16-bit PCM WAV -> 16-bit output
    if ((ctx->src_bits == 8 && ctx->out_bits == 8) ||
        (ctx->src_bits == 16 && ctx->out_bits == 16))
    {
        to_read = min((long)STREAM_HALF_BYTES, ctx->remaining_bytes);
        if (ctx->out_bits == 16)
        {
            to_read &= ~1L;
        }
        if (to_read <= 0)
        {
            return 0;
        }

        got = kread_stream(ctx->file_handle, dst_buf, to_read);
        if (got <= 0)
        {
            ctx->remaining_bytes = 0;
            return 0;
        }
        ctx->remaining_bytes -= got;
        return (int)got;
    }

    // Case B: 16-bit PCM WAV on 8-bit sound card -> downsample 16-bit signed to 8-bit unsigned
    {
        unsigned char tmp[STREAM_TMP_PCM_SZ];
        int out_bytes = 0;

        while (out_bytes < STREAM_HALF_BYTES && ctx->remaining_bytes >= 2)
        {
            long chunk = min((long)STREAM_TMP_PCM_SZ, ctx->remaining_bytes) & ~1L;
            if ((out_bytes + (chunk >> 1)) > STREAM_HALF_BYTES)
            {
                chunk = (long)(STREAM_HALF_BYTES - out_bytes) * 2L;
            }
            if (chunk <= 0)
            {
                break;
            }

            got = kread_stream(ctx->file_handle, tmp, chunk);
            if (got < 2)
            {
                ctx->remaining_bytes = 0;
                break;
            }
            got &= ~1L;
            ctx->remaining_bytes -= got;

            s16 = (signed short *)tmp;
            for (i = 0; i < (got >> 1); i++)
            {
                dst_buf[out_bytes++] = (byte)(((int)s16[i] + 32768) >> 8);
            }
        }
        return out_bytes;
    }
}

//=========================================================================
// Fill one 16 KB half-buffer from a Creative Voice File (.VOC) stream
//=========================================================================
static int Stream_FillHalf_VOC(sound_stream_t *ctx, byte *dst_buf)
{
    int out_bytes = 0;
    unsigned char bh[STREAM_VOC_HDR_SZ];
    byte btype;
    long blk_len, to_read, got, cur_off;

    while (out_bytes < STREAM_HALF_BYTES)
    {
        if (ctx->voc_block_rem <= 0)
        {
            ctx->voc_silence = 0;
            if (ctx->remaining_bytes < 4)
            {
                ctx->remaining_bytes = 0;
                break;
            }
            if (kread_stream(ctx->file_handle, &btype, 1) != 1 || btype == 0x00)
            {
                ctx->remaining_bytes = 0;
                break;
            }
            if (kread_stream(ctx->file_handle, bh, 3) != 3)
            {
                ctx->remaining_bytes = 0;
                break;
            }
            ctx->remaining_bytes -= 4;
            blk_len = (long)(*(bh + 0) | (*(bh + 1) << 8) | ((long)*(bh + 2) << 16));
            if (blk_len < 0 || blk_len > ctx->remaining_bytes)
            {
                ctx->remaining_bytes = 0;
                break;
            }

            if (btype == 0x01 && blk_len > 2)
            {
                kread_stream(ctx->file_handle, bh, 2);
                ctx->remaining_bytes -= 2;
                ctx->sample_rate   = 1000000L / (256L - (long)*(bh + 0));
                ctx->voc_block_rem = blk_len - 2;
            }
            else if (btype == 0x02 && blk_len > 0)
            {
                ctx->voc_block_rem = blk_len;
            }
            else if (btype == 0x03 && blk_len >= 3)
            {
                kread_stream(ctx->file_handle, bh, 3);
                ctx->remaining_bytes -= 3;
                ctx->voc_block_rem = (long)(*(bh + 0) | (*(bh + 1) << 8)) + 1L;
                ctx->voc_silence   = 1;
            }
            else if (btype == 0x06 && blk_len >= 2)
            {
                int cnt;
                kread_stream(ctx->file_handle, bh, 2);
                ctx->remaining_bytes -= 2;
                cnt = (int)(*(bh + 0) | (*(bh + 1) << 8));
                ctx->voc_loop_count  = (cnt == 0xFFFF || cnt < 0) ? 0 : cnt;
                ctx->voc_loop_offset = klseek_stream(ctx->file_handle, 0L, SEEK_CUR);
            }
            else if (btype == 0x07)
            {
                if (ctx->voc_loop_count > 0 && ctx->voc_loop_offset > 0)
                {
                    ctx->voc_loop_count--;
                    cur_off = klseek_stream(ctx->file_handle, 0L, SEEK_CUR);
                    klseek_stream(ctx->file_handle, ctx->voc_loop_offset, SEEK_SET);
                    ctx->remaining_bytes += (cur_off - ctx->voc_loop_offset);
                }
            }
            else if (btype == 0x09 && blk_len > 12)
            {
                kread_stream(ctx->file_handle, bh, 12);
                ctx->remaining_bytes -= 12;
                ctx->sample_rate   = (unsigned long)(*(bh + 0) | (*(bh + 1) << 8) |
                                     (*(bh + 2) << 16) | ((long)*(bh + 3) << 24));
                ctx->voc_block_rem = blk_len - 12;
            }
            else
            {
                klseek_stream(ctx->file_handle, blk_len, SEEK_CUR);
                ctx->remaining_bytes -= blk_len;
            }
            continue;
        }

        to_read = min((long)(STREAM_HALF_BYTES - out_bytes), ctx->voc_block_rem);
        if (ctx->voc_silence)
        {
            memset(dst_buf + out_bytes, 128, (size_t)to_read);
            out_bytes          += (int)to_read;
            ctx->voc_block_rem -= to_read;
        }
        else
        {
            got = kread_stream(ctx->file_handle, dst_buf + out_bytes, to_read);
            if (got <= 0)
            {
                ctx->remaining_bytes = 0;
                break;
            }
            out_bytes            += (int)got;
            ctx->voc_block_rem   -= got;
            ctx->remaining_bytes -= got;
        }
    }

    return out_bytes;
}

//=========================================================================
// Fill one 16 KB half-buffer from a 2/3/4/5-bit IMA/DVI ADPCM WAV stream
//=========================================================================
static int Stream_FillHalf_ADPCM(sound_stream_t *ctx, byte *dst_buf)
{
    int max_samples, out_samples, bits, mask, code;
    int bytes_to_fetch, fetched, byte_idx;
    short smp16;
    signed short *dst16;
    unsigned char hdr[STREAM_IMA_HDR_SZ];
    unsigned char packed[ADPCM_PACKED_BUFSZ];

    max_samples = (ctx->out_bits == 16) ? (STREAM_HALF_BYTES >> 1) : STREAM_HALF_BYTES;
    out_samples = 0;
    dst16       = (signed short *)dst_buf;
    bits        = ctx->adpcm_bits;
    mask        = (1 << bits) - 1;

    while (out_samples < max_samples)
    {
        // 1. Flush leftover bits from previous accumulator first
        while (ctx->adpcm_bit_cnt >= bits && out_samples < max_samples)
        {
            code = (int)(ctx->adpcm_bit_buf & mask);
            ctx->adpcm_bit_buf >>= bits;
            ctx->adpcm_bit_cnt -= bits;

            smp16 = Decode_ADPCM_DVI_smp(code, bits,
                &ctx->adpcm_predictor, &ctx->adpcm_step_index);

            if (ctx->out_bits == 16)
            {
                dst16[out_samples++] = smp16;
            }
            else
            {
                dst_buf[out_samples++] = (byte)(((int)smp16 + 32768) >> 8);
            }
        }

        if (out_samples >= max_samples)
        {
            break;
        }

        // 2. Start of a new IMA block: read 4-byte header
        if (ctx->adpcm_block_pos >= ctx->adpcm_block_payload_size)
        {
            if (ctx->remaining_bytes < (long)ctx->adpcm_block_align)
            {
                ctx->remaining_bytes = 0;
                break;
            }
            if (kread_stream(ctx->file_handle, hdr, STREAM_IMA_HDR_SZ) != STREAM_IMA_HDR_SZ)
            {
                ctx->remaining_bytes = 0;
                break;
            }

            ctx->adpcm_predictor  = (int)(short)((unsigned int)(*(hdr + 0)) |
                                    ((unsigned int)(*(hdr + 1)) << 8));
            ctx->adpcm_step_index = (int)(*(hdr + 2));
            if (ctx->adpcm_step_index < 0)  ctx->adpcm_step_index = 0;
            if (ctx->adpcm_step_index > 88) ctx->adpcm_step_index = 88;

            ctx->remaining_bytes          -= 4;
            ctx->adpcm_block_pos           = 0;
            ctx->adpcm_block_payload_size  = ctx->adpcm_block_align - 4;
            ctx->adpcm_bit_buf             = 0;
            ctx->adpcm_bit_cnt             = 0;

            // Emit 1st sample stored directly in block header
            if (ctx->out_bits == 16)
            {
                dst16[out_samples++] = (signed short)ctx->adpcm_predictor;
            }
            else
            {
                dst_buf[out_samples++] = (byte)((ctx->adpcm_predictor + 32768) >> 8);
            }

            continue;
        }

        // 3. Read compressed bytes from current IMA block
        bytes_to_fetch = ((max_samples - out_samples) * bits + 7) >> 3;
        if (bytes_to_fetch < 1)
        {
            bytes_to_fetch = 1;
        }
        if (bytes_to_fetch > (ctx->adpcm_block_payload_size - ctx->adpcm_block_pos))
        {
            bytes_to_fetch = ctx->adpcm_block_payload_size - ctx->adpcm_block_pos;
        }
        if (bytes_to_fetch > ADPCM_PACKED_BUFSZ)
        {
            bytes_to_fetch = ADPCM_PACKED_BUFSZ;
        }
        if ((long)bytes_to_fetch > ctx->remaining_bytes)
        {
            bytes_to_fetch = (int)ctx->remaining_bytes;
        }

        if (bytes_to_fetch <= 0)
        {
            break;
        }

        fetched = (int)kread_stream(ctx->file_handle, packed, bytes_to_fetch);
        if (fetched <= 0)
        {
            ctx->remaining_bytes = 0;
            break;
        }

        ctx->remaining_bytes -= fetched;
        ctx->adpcm_block_pos += fetched;

        for (byte_idx = 0; byte_idx < fetched; byte_idx++)
        {
            ctx->adpcm_bit_buf |= ((unsigned int)packed[byte_idx]) << ctx->adpcm_bit_cnt;
            ctx->adpcm_bit_cnt += 8;

            while (ctx->adpcm_bit_cnt >= bits && out_samples < max_samples)
            {
                code = (int)(ctx->adpcm_bit_buf & mask);
                ctx->adpcm_bit_buf >>= bits;
                ctx->adpcm_bit_cnt -= bits;

                smp16 = Decode_ADPCM_DVI_smp(code, bits,
                    &ctx->adpcm_predictor, &ctx->adpcm_step_index);

                if (ctx->out_bits == 16)
                {
                    dst16[out_samples++] = smp16;
                }
                else
                {
                    dst_buf[out_samples++] = (byte)(((int)smp16 + 32768) >> 8);
                }
            }

            if (out_samples >= max_samples)
            {
                break;
            }
        }
    }

    return (ctx->out_bits == 16) ? (out_samples << 1) : out_samples;
}

//=========================================================================
// Refill one 16 KB half of the 32 KB ring buffer (pads tail with silence)
//=========================================================================
static int Stream_RefillRingHalf(sound_stream_t *ctx, int half_idx)
{
    byte *dst_buf = ctx->ring_buf + ((long)half_idx * STREAM_HALF_BYTES);
    int total_written = 0;
    int got;

    if (ctx->out_bits == 16)
    {
        memset(dst_buf, 0, STREAM_HALF_BYTES);
    }
    else
    {
        memset(dst_buf, 128, STREAM_HALF_BYTES);
    }

    while (total_written < STREAM_HALF_BYTES)
    {
        if (ctx->remaining_bytes <= 0)
        {
            if (ctx->looped && ctx->data_total_bytes > 0)
            {
                Stream_RewindToStart(ctx);
            }
            else
            {
                break;
            }
        }

        got = 0;
        if (ctx->stream_format == FMT_WAV_ADPCM)
        {
            got = Stream_FillHalf_ADPCM(ctx, dst_buf + total_written);
        }
        else if (ctx->stream_format == FMT_WAV_PCM)
        {
            got = Stream_FillHalf_PCM(ctx, dst_buf + total_written);
        }
        else if (ctx->stream_format == FMT_VOC)
        {
            got = Stream_FillHalf_VOC(ctx, dst_buf + total_written);
        }

        if (got <= 0)
        {
            if (ctx->looped && ctx->data_total_bytes > 0)
            {
                Stream_RewindToStart(ctx);
                continue;
            }
            break;
        }

        total_written += got;
        if (!ctx->looped)
        {
            break;
        }
    }

    return total_written;
}

//=========================================================================
// Start continuous looped 32 KB ring voice in Multivoc (called ONCE)
//=========================================================================
static int Stream_StartRingVoice(sound_stream_t *ctx)
{
    char *ring_ptr = (char *)ctx->ring_buf;
    unsigned rate  = (unsigned)ctx->sample_rate;

    if (ctx->is_3d)
    {
        if (ctx->out_bits == 16)
        {
            return FX_PlayLoopedRaw163D(ring_ptr, (unsigned long)STREAM_RING_BYTES,
                0L, (long)(STREAM_RING_BYTES - 2), rate,
                ctx->pitchoffset, ctx->angle, ctx->distance, ctx->priority, -1);
        }
        else
        {
            return FX_PlayLoopedRaw3D(ring_ptr, (unsigned long)STREAM_RING_BYTES,
                ring_ptr, ring_ptr + (STREAM_RING_BYTES - 1), rate,
                ctx->pitchoffset, ctx->angle, ctx->distance, ctx->priority, -1);
        }
    }
    else
    {
        if (ctx->out_bits == 16)
        {
            return FX_PlayLoopedRaw16(ring_ptr, (unsigned long)STREAM_RING_BYTES,
                0L, (long)(STREAM_RING_BYTES - 2), rate,
                ctx->pitchoffset, LOUDESTVOLUME, LOUDESTVOLUME, LOUDESTVOLUME,
                ctx->priority, -1);
        }
        else
        {
            return FX_PlayLoopedRaw(ring_ptr, (unsigned long)STREAM_RING_BYTES,
                ring_ptr, ring_ptr + (STREAM_RING_BYTES - 1), rate,
                ctx->pitchoffset, LOUDESTVOLUME, LOUDESTVOLUME, LOUDESTVOLUME,
                ctx->priority, -1);
        }
    }
}

static void Stream_CloseSlot(sound_stream_t *ctx)
{
    if (!ctx)
    {
        return;
    }
    if (ctx->voice_handle > FX_Ok)
    {
        MV_Kill(ctx->voice_handle);
        ctx->voice_handle = -1;
    }
    if (ctx->file_handle >= 0)
    {
        kclose_stream(ctx->file_handle);
        ctx->file_handle = -1;
    }
    if (ctx->sound_num >= 0 && ctx->sound_num < NUM_SOUNDS)
    {
        if (Sound[ctx->sound_num].num > 0)
        {
            Sound[ctx->sound_num].num--;
        }
    }
    if (ctx->ring_buf != NULL)
    {
        memset(ctx->ring_buf, (ctx->out_bits == 16) ? 0 : 128, STREAM_RING_BYTES);
    }
    ctx->active           = 0;
    ctx->sound_num        = -1;
    ctx->sprite_idx       = -1;
    ctx->play_half        = 0;
    ctx->last_byte_pos    = 0;
    ctx->drain_bytes_left = 0;
}

//=========================================================================
// Public API
//=========================================================================
int FX_IsStreamableSize(short num)
{
    long fp, flen;
    if (num < 0 || num >= NUM_SOUNDS || sounds[num] == NULL)
    {
        return 0;
    }

    if (soundsiz[num] > SNDSTREAMSIZETHRESH)
    {
        return 1;
    }

    fp = kopen4load(sounds[num], 0);
    if (fp == -1)
    {
        return 0;
    }
    flen = kfilelength(fp);
    kclose(fp);

    if (flen > 0)
    {
        soundsiz[num] = flen;
    }
    return (flen > SNDSTREAMSIZETHRESH) ? 1 : 0;
}

int FX_PlaySoundStreamEx(short num, short sprite_idx, long x, long y, long z,
                         int is_3d, int pitchoffset, int angle, int distance)
{
    int i, cand;
    int slot = -1;
    int bytes0, bytes1;
    long fp, flen;
    sound_stream_t *ctx;

    if (FXDevice == NumSoundCards || SoundToggle == 0)
    {
        return -1;
    }
    if (num < 0 || num >= NUM_SOUNDS || sounds[num] == NULL)
    {
        return -1;
    }
    if (VoiceToggle == 0 && (soundm[num] & 4))
    {
        return -1;
    }

    Stream_EnsureInit();

    FX_StopStreamSound(num);

    for (i = 0; i < MAX_SFX_STREAMS; i++)
    {
        cand = (s_next_stream_slot + i) % MAX_SFX_STREAMS;
        if (!s_streams[cand].active)
        {
            slot = cand;
            s_next_stream_slot = (cand + 1) % MAX_SFX_STREAMS;
            break;
        }
    }
    if (slot < 0)
    {
        return -1;
    }

    fp = kopen4group_stream(sounds[num]);
    if (fp < 0)
    {
        return -1;
    }

    flen = kfilelength_stream(fp);
    if (flen <= 32)
    {
        kclose_stream(fp);
        return -1;
    }

    ctx = s_streams + slot;
    memset(ctx, 0, sizeof(sound_stream_t));
    ctx->ring_buf    = s_stream_rings[slot];
    ctx->file_handle = fp;
    ctx->sound_num   = num;
    ctx->sprite_idx  = sprite_idx;
    ctx->x           = x;
    ctx->y           = y;
    ctx->z           = z;
    ctx->is_3d       = is_3d;
    ctx->looped      = (soundm[num] & 1) ? 1 : 0;
    ctx->pitchoffset = pitchoffset;
    ctx->angle       = angle;
    ctx->distance    = distance;
    ctx->priority    = soundpr[num];

    if (!Stream_AnalyzeContainer(ctx, flen))
    {
        kclose_stream(fp);
        ctx->file_handle = -1;
        return -1;
    }

    // Pre-fill both halves of the 32 KB ring buffer before starting playback
    bytes0 = Stream_RefillRingHalf(ctx, 0);
    if (bytes0 <= 0)
    {
        kclose_stream(fp);
        ctx->file_handle = -1;
        return -1;
    }
    bytes1 = Stream_RefillRingHalf(ctx, 1);

    ctx->play_half        = 0;
    ctx->last_byte_pos    = 0;
    ctx->drain_bytes_left = (long)bytes0 + (long)bytes1;
    ctx->voice_handle     = Stream_StartRingVoice(ctx);

    if (ctx->voice_handle <= FX_Ok)
    {
        kclose_stream(fp);
        ctx->file_handle = -1;
        return -1;
    }

    ctx->active      = 1;
    sound_stream_ctx = ctx;

    SoundOwner[num][Sound[num].num].i     = sprite_idx;
    SoundOwner[num][Sound[num].num].voice = ctx->voice_handle;
    Sound[num].num++;

    return ctx->voice_handle;
}

void FX_ServiceVocStream(void)
{
    int i, refilled;
    int crossed, finished_half;
    unsigned long cur_pos, delta;
    sound_stream_t *ctx;

    if (!s_streams_initialized)
    {
        return;
    }

    for (i = 0; i < MAX_SFX_STREAMS; i++)
    {
        ctx = s_streams + i;
        if (!ctx->active)
        {
            continue;
        }

        if (!MV_VoicePlaying(ctx->voice_handle))
        {
            Stream_CloseSlot(ctx);
            continue;
        }

        cur_pos = 0;
        if (FX_GetPosition(ctx->voice_handle, &cur_pos) != FX_Ok)
        {
            Stream_CloseSlot(ctx);
            continue;
        }

        if (cur_pos >= (unsigned long)STREAM_RING_BYTES)
        {
            cur_pos %= (unsigned long)STREAM_RING_BYTES;
        }

        crossed = 0;
        delta   = 0;

        if (ctx->play_half == 0)
        {
            // Normal forward progression inside half 0 -> half 1
            if (cur_pos >= ctx->last_byte_pos && (cur_pos - ctx->last_byte_pos) < 8192UL)
            {
                delta = cur_pos - ctx->last_byte_pos;
                ctx->last_byte_pos = cur_pos;

                if (cur_pos >= (unsigned long)STREAM_HALF_BYTES)
                {
                    ctx->play_half = 1;
                    crossed = 1;
                }
            }
        }
        else
        {
            // Normal forward progression inside half 1 -> wrap to half 0
            if (cur_pos >= ctx->last_byte_pos && (cur_pos - ctx->last_byte_pos) < 8192UL)
            {
                delta = cur_pos - ctx->last_byte_pos;
                ctx->last_byte_pos = cur_pos;
            }
            else if (ctx->last_byte_pos >= 24576UL && cur_pos < 8192UL)
            {
                delta = ((unsigned long)STREAM_RING_BYTES - ctx->last_byte_pos) + cur_pos;
                ctx->last_byte_pos = cur_pos;
                ctx->play_half = 0;
                crossed = 1;
            }
        }

        if (!ctx->looped && delta > 0)
        {
            ctx->drain_bytes_left -= (long)delta;
            if (ctx->drain_bytes_left <= 0)
            {
                Stream_CloseSlot(ctx);
                continue;
            }
        }

        if (crossed)
        {
            finished_half = ctx->play_half ^ 1;
            refilled = Stream_RefillRingHalf(ctx, finished_half);
            if (!ctx->looped && refilled > 0)
            {
                ctx->drain_bytes_left += (long)refilled;
            }
        }
    }
}

void FX_UpdateStream3D(short num, int angle, int distance)
{
    int i;
    sound_stream_t *ctx;

    if (!s_streams_initialized)
    {
        return;
    }

    for (i = 0; i < MAX_SFX_STREAMS; i++)
    {
        ctx = s_streams + i;
        if (ctx->active && ctx->sound_num == num)
        {
            ctx->angle    = angle;
            ctx->distance = distance;
            if (ctx->voice_handle > FX_Ok)
            {
                FX_Pan3D(ctx->voice_handle, angle, distance);
            }
        }
    }
}

void FX_StopStreamSound(short num)
{
    int i;
    sound_stream_t *ctx;

    if (!s_streams_initialized)
    {
        return;
    }

    for (i = 0; i < MAX_SFX_STREAMS; i++)
    {
        ctx = s_streams + i;
        if (ctx->active && ctx->sound_num == num)
        {
            Stream_CloseSlot(ctx);
        }
    }
}

void FX_StopVocStream(void)
{
    int i;
    sound_stream_t *ctx;

    if (!s_streams_initialized)
    {
        return;
    }

    for (i = 0; i < MAX_SFX_STREAMS; i++)
    {
        ctx = s_streams + i;
        if (ctx->active)
        {
            Stream_CloseSlot(ctx);
        }
    }
}

int FX_IsStreamSoundPlaying(short num)
{
    int i;
    sound_stream_t *ctx;

    if (!s_streams_initialized)
    {
        return 0;
    }

    for (i = 0; i < MAX_SFX_STREAMS; i++)
    {
        ctx = s_streams + i;
        if (ctx->active && ctx->sound_num == num)
        {
            return 1;
        }
    }
    return 0;
}

void soundstream(short num)
{
    FX_PlaySoundStreamEx(num, -1, 0, 0, 0, 0, soundps[num], 0, 0);
}

//=============================================================================
// Low-level hardware DSP control for Sound Blaster with precise config routing
// Allows to pause playing sounds without stopping them by hacking SB internals
//=============================================================================
void pausesound(int toggle) // unused yet but it works
{
    word dsp_base;
    word dsp_write_port;

    if (FXDevice == NumSoundCards || SoundToggle == 0) 
    {
        return;
    }

    // Dynamic Hardware Binding: Pull the true active base address from BlasterConfig struct
    dsp_base = (word)BlasterConfig.Address; 
    dsp_write_port = dsp_base + 0xC; // DSP Write Buffer / Status register port

    // toggle == 1: HARDWARE DMA PAUSE (Freeze dynamic DSP sample stream progression)
    if (toggle == 1)
    {
        // Drop master volume via software mixer first to prevent any direct hardware clicks
        FX_SetVolume(0);

        // Wait for DSP write buffer to be ready
        while (inp(dsp_write_port) & 0x80);
        
        // Dynamic Hardware Fork based on config.c NumBits definition
        if (NumBits == 16)
        {
            outp(dsp_write_port, 0xD5); // Send command 0xD5 - Pause 16-bit DMA playback instantly
        }
        else
        {
            outp(dsp_write_port, 0xD0); // Send command 0xD0 - Pause 8-bit DMA playback instantly
        }
    }
    // toggle == 0: HARDWARE DMA RESUME (Unfreeze dynamic DSP sample stream progression)
    else
    {
        // Restore player's original configuration volume level from config.c variable
        FX_SetVolume(FXVolume);

        // Wait for DSP write buffer to be ready
        while (inp(dsp_write_port) & 0x80);
        
        // Dynamic Hardware Fork based on config.c NumBits definition
        if (NumBits == 16)
        {
            outp(dsp_write_port, 0xD6); // Send command 0xD6 - Continue 16-bit DMA playback seamlessly
        }
        else
        {
            outp(dsp_write_port, 0xD4); // Send command 0xD4 - Continue 8-bit DMA playback seamlessly
        }
    }
}

// Call like "pausesoundticks(120)" to make a 1s pause
void pausesoundticks(long ticks)
{
    long startclock;
    
    if (FXDevice == NumSoundCards || SoundToggle == 0) 
    {
        return;
    }
    
    pausesound(1);  // Pause immediately
    startclock = totalclock;
    
    // Wait for specified ticks (120 ticks = 1 second in Duke3D)
    while ((totalclock - startclock) < ticks)
    {
        // Small delay to prevent 100% CPU usage
        if ((totalclock - startclock) > 0)
        {
            // Just wait for time to pass
        }
    }
    
    pausesound(0);  // Resume after delay
}






//*****************************************************************************
//******** 2-WAY PCM VOC/WAV TO IMA/DVI ADPCM WAV CONVERTER - START ***********
//-----------------------------------------------------------------------------
#define MAX_BATCH_FILES    32768
#define CNV_STREAM_BUFSZ   16384
#define ADPCM_MAX_BLK_SZ   2048
#define ADPCM_WAV_HDR_SZ   60
#define WAV_PCM_HDR_SZ     44
#define ADPCM_OUTPATH_LEN  64
#define ADPCM_BASENAME_LEN 32
#define VOC_HDR_SZ         32
#define VOC_STEREO_HDR_SZ  42
#define MAX_SKIP_LOG       128
#define SKIP_LINE_LEN      64

int cnv_adpcm_bits = 0;
int cnv_pcm_mode = -1;

static int  s_skip_log_cnt = 0;
static int  s_seen_count = 0;
static char s_seen_files[MAX_BATCH_FILES][16];
static char s_skip_log[MAX_SKIP_LOG][SKIP_LINE_LEN];
static unsigned char s_cnv_iobuf[CNV_STREAM_BUFSZ];

extern long numgroupfiles;
extern char *gfilelist[];
extern long gnumfiles[];

// Streaming input reader (supports Mono/Stereo VOC, PCM WAV, and DVI ADPCM WAV)
typedef struct
{
    long fp;
    long file_len;
    long file_pos;
    int  buf_pos;
    int  buf_len;
    int  in_kind;          // 1 = VOC, 2 = PCM WAV, 3 = DVI ADPCM WAV
    int  src_bits;
    int  src_channels;     // 1 = Mono, 2 = Stereo
    long sample_rate;
    long data_rem;         // Remaining bytes in current WAV data or VOC block
    long voc_loop_pos;     // File offset right after VOC 0x06 block
    int  voc_loop_cnt;     // Remaining finite repeats for VOC 0x07
    int  voc_silence;      // 1 if currently emitting VOC 0x03 silence bytes
    // DVI ADPCM decoder state (up to 2 channels)
    int  adpcm_block_align;
    int  adpcm_bits;
    int  adpcm_predictor[2];
    int  adpcm_step_index[2];
    unsigned int adpcm_bit_buf[2];
    int  adpcm_bit_cnt[2];
    int  adpcm_blk_bytes_rem;
    unsigned char adpcm_ch_fifo[2][4];
    int  adpcm_ch_fifo_pos[2];
    int adpcm_samples_per_blk;   // wSamplesPerBlock from fmt chunk
    int adpcm_blk_samples_rem;   // Remaining valid frames in current ADPCM block
    int  eof;
} cnv_src_stream_t;

static void CNV_LogSkip(const char *fname, const char *reason, long detail1, long detail2)
{
    if (s_skip_log_cnt < MAX_SKIP_LOG)
    {
        sprintf(s_skip_log[s_skip_log_cnt], "  %-14s : %s (%ld, %ld)",
                fname, reason, detail1, detail2);
        s_skip_log_cnt++;
    }
}

static int CNV_ReadByte(cnv_src_stream_t *st, unsigned char *out_b)
{
    long to_read;
    if (st->buf_pos >= st->buf_len)
    {
        if (st->file_pos >= st->file_len) return 0;
        to_read = st->file_len - st->file_pos;
        if (to_read > CNV_STREAM_BUFSZ) to_read = CNV_STREAM_BUFSZ;
        st->buf_len = (int)kread(st->fp, s_cnv_iobuf, to_read);
        st->buf_pos = 0;
        if (st->buf_len <= 0) return 0;
        st->file_pos += st->buf_len;
    }
    *out_b = s_cnv_iobuf[st->buf_pos++];
    return 1;
}

static void CNV_SeekAbs(cnv_src_stream_t *st, long abs_pos)
{
    klseek(st->fp, abs_pos, SEEK_SET);
    st->file_pos = abs_pos;
    st->buf_pos  = 0;
    st->buf_len  = 0;
}

// Encode_ADPCM_DVI_smp() - Encode one 16-bit signed PCM sample into 2/3/4/5-bit
// Intel/DVI IMA ADPCM code using exact inverse of Decode_ADPCM_DVI_smp().
static int Encode_ADPCM_DVI_smp(int sample16, int bits, int *predictor, int *step_index)
{
    int diff, sign, code, step, vpdiff, i, sign_mask;

    diff = sample16 - *predictor;
    sign_mask = 1 << (bits - 1);
    if (diff < 0)
    {
        sign = sign_mask;
        diff = -diff;
    }
    else
    {
        sign = 0;
    }

    step = stepSizADPCMTabDVI[*step_index];
    code = 0;
    vpdiff = step >> (bits - 1);
    for (i = bits - 2; i >= 0; i--)
    {
        if (diff >= step)
        {
            code |= (1 << i);
            diff -= step;
            vpdiff += step;
        }
        step >>= 1;
    }

    if (sign)
    {
        *predictor -= vpdiff;
        if (*predictor < -32768) *predictor = -32768;
    }
    else
    {
        *predictor += vpdiff;
        if (*predictor > 32767) *predictor = 32767;
    }

    if (bits == 2)        *step_index += idxAdjADPCMTabDVI2b[code & 1];
    else if (bits == 3)   *step_index += idxAdjADPCMTabDVI3b[code & 3];
    else if (bits == 4)   *step_index += idxAdjADPCMTabDVI4b[code & 7];
    else                  *step_index += idxAdjADPCMTabDVI5b[code & 15];

    if (*step_index < 0)  *step_index = 0;
    if (*step_index > 88) *step_index = 88;
    return (code | sign);
}

#define CNV_HDR_PROBE_SZ 32
#define CNV_VOC_BH_SZ    16
static int CNV_OpenSource(cnv_src_stream_t *st, const char *src_name)
{
    long fp, flen, pos, chunk_sz, data_off, data_sz;
    int fmt_found, fmt_tag, hdr_off, hdr_bytes;
    unsigned char hdr_probe[CNV_HDR_PROBE_SZ];

    fp = kopen4load((char *)src_name, 0);
    if (fp == -1)
    {
        CNV_LogSkip(src_name, "kopen4load_fail", 0, 0);
        return -1;
    }

    flen = kfilelength(fp);
    if (flen <= 32)
    {
        kclose(fp);
        CNV_LogSkip(src_name, "too_small", flen, 0);
        return 0;
    }

    memset(st, 0, sizeof(cnv_src_stream_t));
    st->fp           = fp;
    st->file_len     = flen;
    st->sample_rate  = 11025;
    st->src_bits     = 8;
    st->src_channels = 1;

    if (kread(fp, hdr_probe, 32) != 32)
    {
        kclose(fp);
        return 0;
    }

    // 1. Creative Voice File (.VOC)
    if (memcmp(hdr_probe, "Creative Voice File", 19) == 0)
    {
        hdr_off = (int)(*(hdr_probe + 0x14) | (*(hdr_probe + 0x15) << 8));
        if (hdr_off < 26 || hdr_off >= flen)
        {
            kclose(fp);
            CNV_LogSkip(src_name, "bad_voc_hdroff", hdr_off, flen);
            return -1;
        }
        st->in_kind = 1;
        CNV_SeekAbs(st, (long)hdr_off);
        return 1;
    }

    // 2. Microsoft RIFF/WAVE (.WAV) - Mono/Stereo PCM or DVI/IMA ADPCM
    if (memcmp(hdr_probe, "RIFF", 4) == 0 && memcmp(hdr_probe + 8, "WAVE", 4) == 0)
    {
        fmt_found = 0;
        fmt_tag   = 0;
        data_off  = 0;
        data_sz   = 0;
        pos       = 12;
        klseek(fp, pos, SEEK_SET);

        while ((pos + 8) <= flen)
        {
            if (kread(fp, hdr_probe, 8) != 8) break;
            chunk_sz = (long)(*(hdr_probe + 4) | (*(hdr_probe + 5) << 8) |
                             (*(hdr_probe + 6) << 16) | ((long)*(hdr_probe + 7) << 24));
            if (chunk_sz < 0 || (pos + 8 + chunk_sz) > flen) break;

            if (memcmp(hdr_probe, "fmt ", 4) == 0 && chunk_sz >= 16)
            {
                if (kread(fp, hdr_probe + 8, 16) != 16) break;
                fmt_tag               = (int)(*(hdr_probe + 8)  | (*(hdr_probe + 9)  << 8));
                st->src_channels      = (int)(*(hdr_probe + 10) | (*(hdr_probe + 11) << 8));
                st->sample_rate       = (long)(*(hdr_probe + 12) | (*(hdr_probe + 13) << 8) |
                                              (*(hdr_probe + 14) << 16) | ((long)*(hdr_probe + 15) << 24));
                st->adpcm_block_align = (int)(*(hdr_probe + 20) | (*(hdr_probe + 21) << 8));
                st->src_bits          = (int)(*(hdr_probe + 22) | (*(hdr_probe + 23) << 8));

                // Read wSamplesPerBlock from extended IMA ADPCM fmt chunk if present
                if (fmt_tag == 0x0011 && chunk_sz >= 20)
                {
                    if (kread(fp, hdr_probe + 24, 4) == 4)
                    {
                        st->adpcm_samples_per_blk = (int)(*(hdr_probe + 26) | (*(hdr_probe + 27) << 8));
                    }
                }
                fmt_found = 1;
            }
            else if (memcmp(hdr_probe, "data", 4) == 0)
            {
                data_off = pos + 8;
                data_sz  = chunk_sz;
                break;
            }
            pos += 8 + chunk_sz + (chunk_sz & 1);
            klseek(fp, pos, SEEK_SET);
        }

        if (!fmt_found || (st->src_channels != 1 && st->src_channels != 2) ||
            data_off <= 0 || data_sz <= 4)
        {
            kclose(fp);
            CNV_LogSkip(src_name, "wav_unsupported_fmt_ch", fmt_tag, (st->src_channels << 8) | st->src_bits);
            return -1;
        }

        if (fmt_tag == 1 && (st->src_bits == 8 || st->src_bits == 16))
        {
            st->in_kind  = 2;
            st->data_rem = data_sz;
            CNV_SeekAbs(st, data_off);
            return 1;
        }
        else if (fmt_tag == 0x0011 &&
                 st->adpcm_block_align > (4 * st->src_channels) &&
                 st->adpcm_block_align <= ADPCM_MAX_BLK_SZ)
        {
            st->in_kind    = 3;
            st->adpcm_bits = (st->src_bits >= 2 && st->src_bits <= 5) ? st->src_bits : 4;
            hdr_bytes      = 4 * st->src_channels;
            if (st->adpcm_samples_per_blk <= 0)
            {
                st->adpcm_samples_per_blk = 1 + (((st->adpcm_block_align - hdr_bytes) * 8) /
                                                 (st->adpcm_bits * st->src_channels));
            }
            st->data_rem = data_sz;
            CNV_SeekAbs(st, data_off);
            return 1;
        }

        kclose(fp);
        CNV_LogSkip(src_name, "wav_unsupported_codec", fmt_tag, (st->src_channels << 8) | st->src_bits);
        return -1;
    }

    kclose(fp);
    CNV_LogSkip(src_name, "unknown_container_sig", *(hdr_probe + 0), *(hdr_probe + 1));
    return -1;
}

static int CNV_AdpcmNextChSample(cnv_src_stream_t *st, int ch, int *out_smp16)
{
    unsigned char b0;
    int code, mask, c, k;

    mask = (1 << st->adpcm_bits) - 1;
    while (st->adpcm_bit_cnt[ch] < st->adpcm_bits)
    {
        if (st->src_channels == 1)
        {
            if (st->adpcm_blk_bytes_rem <= 0 || !CNV_ReadByte(st, &b0))
                return 0;
            st->data_rem--;
            st->adpcm_blk_bytes_rem--;
        }
        else
        {
            if (st->adpcm_ch_fifo_pos[ch] >= 4)
            {
                if (st->adpcm_blk_bytes_rem < 8)
                    return 0;
                for (c = 0; c < 2; c++)
                {
                    for (k = 0; k < 4; k++)
                    {
                        if (!CNV_ReadByte(st, &st->adpcm_ch_fifo[c][k]))
                            return 0;
                    }
                    st->adpcm_ch_fifo_pos[c] = 0;
                }
                st->data_rem -= 8;
                st->adpcm_blk_bytes_rem -= 8;
            }
            b0 = st->adpcm_ch_fifo[ch][st->adpcm_ch_fifo_pos[ch]++];
        }

        st->adpcm_bit_buf[ch] |= ((unsigned int)b0) << st->adpcm_bit_cnt[ch];
        st->adpcm_bit_cnt[ch] += 8;
    }

    code = (int)(st->adpcm_bit_buf[ch] & mask);
    st->adpcm_bit_buf[ch] >>= st->adpcm_bits;
    st->adpcm_bit_cnt[ch] -= st->adpcm_bits;
    *out_smp16 = (int)Decode_ADPCM_DVI_smp(code, st->adpcm_bits,
                                           &st->adpcm_predictor[ch],
                                           &st->adpcm_step_index[ch]);
    return 1;
}

// Pull next 16-bit signed frame (out_l, out_r) from Mono or Stereo source
static int CNV_NextFrame16(cnv_src_stream_t *st, int *out_l, int *out_r)
{
    int i, cnt, voc_fmt, ch;
    int hdr_bytes, step_idx;
    unsigned int tc16;
    long blk_len, skip_pos;
    unsigned char b0, b1, b2, b3, bh[CNV_VOC_BH_SZ];

    if (st->eof) return 0;

    // --- Case A: DVI/IMA ADPCM WAV (2/3/4/5-bit, Mono or Stereo) ---
    if (st->in_kind == 3)
    {
        // Skip any remaining padding bytes once all wSamplesPerBlock frames are decoded
        if (st->adpcm_blk_bytes_rem > 0 && st->adpcm_blk_samples_rem <= 0)
        {
            while (st->adpcm_blk_bytes_rem > 0)
            {
                if (!CNV_ReadByte(st, &b0))
                {
                    st->eof = 1;
                    return 0;
                }
                st->data_rem--;
                st->adpcm_blk_bytes_rem--;
            }
        }

        if (st->src_channels == 1)
        {
            if (st->adpcm_blk_bytes_rem <= 0)
            {
                if (st->data_rem < (long)st->adpcm_block_align ||
                    !CNV_ReadByte(st, &b0) || !CNV_ReadByte(st, &b1) ||
                    !CNV_ReadByte(st, &b2) || !CNV_ReadByte(st, &b3))
                {
                    st->eof = 1;
                    return 0;
                }
                st->data_rem -= 4;
                *(st->adpcm_predictor + 0)  = (int)(short)(b0 | (b1 << 8));
                *(st->adpcm_step_index + 0) = (int)b2;
                if (*(st->adpcm_step_index + 0) < 0)  *(st->adpcm_step_index + 0) = 0;
                if (*(st->adpcm_step_index + 0) > 88) *(st->adpcm_step_index + 0) = 88;
                *(st->adpcm_bit_buf + 0)    = 0;
                *(st->adpcm_bit_cnt + 0)    = 0;
                st->adpcm_blk_bytes_rem     = st->adpcm_block_align - 4;
                st->adpcm_blk_samples_rem   = st->adpcm_samples_per_blk - 1;
                *out_l = *(st->adpcm_predictor + 0);
                *out_r = *(st->adpcm_predictor + 0);
                return 1;
            }
            if (!CNV_AdpcmNextChSample(st, 0, out_l))
            {
                st->eof = 1;
                return 0;
            }
            st->adpcm_blk_samples_rem--;
            *out_r = *out_l;
            return 1;
        }
        else
        {
            // Stereo IMA ADPCM: 4-byte header L + 4-byte header R, then 4-byte words L, R...
            if (st->adpcm_blk_bytes_rem <= 0)
            {

                hdr_bytes = 8;
                if (st->data_rem < (long)st->adpcm_block_align)
                {
                    st->eof = 1;
                    return 0;
                }
                for (ch = 0; ch < 2; ch++)
                {
                    if (!CNV_ReadByte(st, &b0) || !CNV_ReadByte(st, &b1) ||
                        !CNV_ReadByte(st, &b2) || !CNV_ReadByte(st, &b3))
                    {
                        st->eof = 1;
                        return 0;
                    }
                    step_idx = (int)b2;
                    if (step_idx > 88 && (int)b3 <= 88)
                    {
                        step_idx = (int)b3;
                    }
                    if (step_idx < 0)  step_idx = 0;
                    if (step_idx > 88) step_idx = 88;

                    st->adpcm_predictor[ch]   = (int)(short)(b0 | (b1 << 8));
                    st->adpcm_step_index[ch]  = step_idx;
                    st->adpcm_bit_buf[ch]     = 0;
                    st->adpcm_bit_cnt[ch]     = 0;
                    st->adpcm_ch_fifo_pos[ch] = 4;
                }
                st->data_rem -= hdr_bytes;
                st->adpcm_blk_bytes_rem   = st->adpcm_block_align - hdr_bytes;
                st->adpcm_blk_samples_rem = st->adpcm_samples_per_blk - 1;
                *out_l = st->adpcm_predictor[0];
                *out_r = st->adpcm_predictor[1];
                return 1;
            }

            if (!CNV_AdpcmNextChSample(st, 0, out_l) ||
                !CNV_AdpcmNextChSample(st, 1, out_r))
            {
                st->eof = 1;
                return 0;
            }
            st->adpcm_blk_samples_rem--;
            return 1;
        }
    }

    // --- Case B: Creative VOC or Uncompressed PCM WAV ---
    while (st->data_rem <= 0)
    {
        if (st->in_kind != 1)
        {
            st->eof = 1;
            return 0;
        }

        st->voc_silence = 0;
        if (!CNV_ReadByte(st, &b0) || b0 == 0x00)
        {
            st->eof = 1;
            return 0;
        }
        if (!CNV_ReadByte(st, bh + 0) || !CNV_ReadByte(st, bh + 1) || !CNV_ReadByte(st, bh + 2))
        {
            st->eof = 1;
            return 0;
        }
        blk_len = (long)(*(bh + 0) | (*(bh + 1) << 8) | ((long)*(bh + 2) << 16));
        if (blk_len < 0)
        {
            st->eof = 1;
            return 0;
        }

        if (b0 == 0x01 && blk_len > 2)
        {
            CNV_ReadByte(st, bh + 0); // TC
            CNV_ReadByte(st, bh + 1); // Pack
            if (*(bh + 1) != 0)
            {
                st->eof = 1;
                return 0;
            }
            if (st->src_channels != 2)
            {
                st->sample_rate  = 1000000L / (256L - (long)*(bh + 0));
                st->src_channels = 1;
            }
            st->src_bits = 8;
            st->data_rem = blk_len - 2;
        }
        else if (b0 == 0x02 && blk_len > 0)
        {
            st->data_rem = blk_len;
        }
        else if (b0 == 0x03 && blk_len >= 3)
        {
            CNV_ReadByte(st, bh + 0);
            CNV_ReadByte(st, bh + 1);
            CNV_ReadByte(st, bh + 2);
            st->data_rem = (long)(*(bh + 0) | (*(bh + 1) << 8)) + 1L;
            if (st->sample_rate <= 0)
            {
                st->sample_rate = 1000000L / (256L - (long)*(bh + 2));
            }
            st->voc_silence = 1;
        }
        else if (b0 == 0x06 && blk_len >= 2)
        {
            CNV_ReadByte(st, bh + 0);
            CNV_ReadByte(st, bh + 1);
            cnt = (int)(*(bh + 0) | (*(bh + 1) << 8));
            st->voc_loop_cnt = (cnt == 0xFFFF || cnt < 0) ? 0 : cnt;
            st->voc_loop_pos = (st->file_pos - (long)(st->buf_len - st->buf_pos));
        }
        else if (b0 == 0x07)
        {
            if (st->voc_loop_cnt > 0 && st->voc_loop_pos > 0)
            {
                st->voc_loop_cnt--;
                CNV_SeekAbs(st, st->voc_loop_pos);
            }
        }
        else if (b0 == 0x08 && blk_len >= 4)
        {
            CNV_ReadByte(st, bh + 0);
            CNV_ReadByte(st, bh + 1);
            CNV_ReadByte(st, bh + 2); // pack
            CNV_ReadByte(st, bh + 3); // mode: 0 = mono, 1 = stereo
            tc16 = (unsigned int)(*(bh + 0) | (*(bh + 1) << 8));
            st->src_channels = (*(bh + 3) == 1) ? 2 : 1;
            st->sample_rate  = (long)(256000000UL / ((unsigned long)st->src_channels * (65536UL - (unsigned long)tc16)));
        }
        else if (b0 == 0x09 && blk_len > 12)
        {
            for (i = 0; i < 12; i++)
            {
                CNV_ReadByte(st, bh + i);
            }
            st->sample_rate  = (long)(*(bh + 0) | (*(bh + 1) << 8) | (*(bh + 2) << 16) | ((long)*(bh + 3) << 24));
            st->src_bits     = (int)*(bh + 4);
            st->src_channels = (int)*(bh + 5);
            voc_fmt          = (int)(*(bh + 6) | (*(bh + 7) << 8));
            if ((voc_fmt != 0 && voc_fmt != 4) ||
                (st->src_channels != 1 && st->src_channels != 2) ||
                (st->src_bits != 8 && st->src_bits != 16))
            {
                st->eof = 1;
                return 0;
            }
            st->data_rem = blk_len - 12;
        }
        else
        {
            skip_pos = (st->file_pos - (long)(st->buf_len - st->buf_pos)) + blk_len;
            CNV_SeekAbs(st, skip_pos);
        }
    }

    if (st->voc_silence)
    {
        st->data_rem--;
        *out_l = 0;
        *out_r = 0;
        return 1;
    }

    if (st->src_bits == 16)
    {
        if (st->data_rem < 2 || !CNV_ReadByte(st, &b0) || !CNV_ReadByte(st, &b1))
        {
            st->eof = 1;
            return 0;
        }
        st->data_rem -= 2;
        *out_l = (int)(short)(b0 | (b1 << 8));

        if (st->src_channels == 2)
        {
            if (st->data_rem < 2 || !CNV_ReadByte(st, &b0) || !CNV_ReadByte(st, &b1))
            {
                st->eof = 1;
                return 0;
            }
            st->data_rem -= 2;
            *out_r = (int)(short)(b0 | (b1 << 8));
        }
        else
        {
            *out_r = *out_l;
        }
        return 1;
    }
    else
    {
        if (!CNV_ReadByte(st, &b0))
        {
            st->eof = 1;
            return 0;
        }
        st->data_rem--;
        *out_l = ((int)b0 - 128) << 8;

        if (st->src_channels == 2)
        {
            if (!CNV_ReadByte(st, &b1))
            {
                st->eof = 1;
                return 0;
            }
            st->data_rem--;
            *out_r = ((int)b1 - 128) << 8;
        }
        else
        {
            *out_r = *out_l;
        }
        return 1;
    }
}

// FX_ConvertSingleFileToADPCM() - Unified Mono/Stereo streaming -> ADPCM WAV
static int FX_ConvertSingleFileToADPCM(const char *src_name, const char *dst_path,
                                       int bits, long *out_orig_sz, long *out_new_sz)
{
    long blocks, out_data_sz, total_frames, avg_bytes_sec;
    int block_align, hdr_bytes, ch, half_bytes, dst_off, rc;
    int smp_in[2], code_ch, b_in_blk;
    int predictor[2], step_index[2], bit_cnt[2], ch_byte[2];
    unsigned long bit_buf[2], smp_per_blk, frame_in_blk;
    unsigned char blk_out[ADPCM_MAX_BLK_SZ];
    unsigned char wav_hdr[ADPCM_WAV_HDR_SZ];
    cnv_src_stream_t st;
    FILE *fout;

    rc = CNV_OpenSource(&st, src_name);
    if (rc <= 0) return rc;

    if (!CNV_NextFrame16(&st, &smp_in[0], &smp_in[1]))
    {
        kclose(st.fp);
        CNV_LogSkip(src_name, "no_audio_samples", st.src_bits, st.src_channels);
        return -1;
    }

    if      (st.sample_rate < 22050L) block_align = 256  * st.src_channels;
    else if (st.sample_rate < 44100L) block_align = 512  * st.src_channels;
    else                              block_align = 1024 * st.src_channels;
    if (block_align > ADPCM_MAX_BLK_SZ) block_align = ADPCM_MAX_BLK_SZ;

    fout = fopen(dst_path, "wb");
    if (!fout)
    {
        kclose(st.fp);
        CNV_LogSkip(src_name, "fopen_dst_fail", 0, 0);
        return -2;
    }

    memset(wav_hdr, 0, ADPCM_WAV_HDR_SZ);
    fwrite(wav_hdr, 1, ADPCM_WAV_HDR_SZ, fout);

    step_index[0] = 0;
    step_index[1] = 0;
    blocks        = 0;
    total_frames  = 0;
    hdr_bytes     = 4 * st.src_channels;
    half_bytes    = (block_align - hdr_bytes) / st.src_channels;
    smp_per_blk   = 1UL + (unsigned long)(((block_align - hdr_bytes) * 8) / (bits * st.src_channels));

    while (1)
    {
        memset(blk_out, 0, (size_t)block_align);

        // Write 4-byte block header for each channel (0=Left/Mono, 1=Right)
        for (ch = 0; ch < st.src_channels; ch++)
        {
            predictor[ch] = smp_in[ch];
            blk_out[ch * 4 + 0] = (unsigned char)(predictor[ch] & 0xFF);
            blk_out[ch * 4 + 1] = (unsigned char)((predictor[ch] >> 8) & 0xFF);
            blk_out[ch * 4 + 2] = (unsigned char)(step_index[ch] & 0xFF);
            blk_out[ch * 4 + 3] = 0;

            bit_buf[ch] = 0;
            bit_cnt[ch] = 0;
            ch_byte[ch] = 0;
        }
        total_frames++;
        frame_in_blk = 1;

        // Unified frame loop for both Mono and Stereo (exact smp_per_blk frames)
        while (frame_in_blk < smp_per_blk)
        {
            if (!CNV_NextFrame16(&st, &smp_in[0], &smp_in[1]))
            {
                smp_in[0] = 0;
                smp_in[1] = 0;
            }
            else
            {
                total_frames++;
            }

            for (ch = 0; ch < st.src_channels; ch++)
            {
                code_ch = Encode_ADPCM_DVI_smp(smp_in[ch], bits, &predictor[ch], &step_index[ch]);
                bit_buf[ch] |= ((unsigned long)code_ch) << bit_cnt[ch];
                bit_cnt[ch] += bits;

                while (bit_cnt[ch] >= 8 && ch_byte[ch] < half_bytes)
                {
                    if (st.src_channels == 1)
                        dst_off = 4 + ch_byte[ch];
                    else
                        dst_off = 8 + ((ch_byte[ch] >> 2) * 8) + (ch * 4) + (ch_byte[ch] & 3);

                    blk_out[dst_off] = (unsigned char)(bit_buf[ch] & 0xFF);
                    ch_byte[ch]++;
                    bit_buf[ch] >>= 8;
                    bit_cnt[ch] -= 8;
                }
            }
            frame_in_blk++;
        }

        // Flush any remaining sub-byte bits (for 3-bit and 5-bit modes)
        for (ch = 0; ch < st.src_channels; ch++)
        {
            if (bit_cnt[ch] > 0 && ch_byte[ch] < half_bytes)
            {
                if (st.src_channels == 1)
                    dst_off = 4 + ch_byte[ch];
                else
                    dst_off = 8 + ((ch_byte[ch] >> 2) * 8) + (ch * 4) + (ch_byte[ch] & 3);

                blk_out[dst_off] = (unsigned char)(bit_buf[ch] & 0xFF);
                ch_byte[ch]++;
            }
        }

        (void)b_in_blk;
        fwrite(blk_out, 1, (size_t)block_align, fout);
        blocks++;

        if (!CNV_NextFrame16(&st, &smp_in[0], &smp_in[1])) break;
    }

    kclose(st.fp);
    out_data_sz   = blocks * (long)block_align;
    avg_bytes_sec = (st.sample_rate * (long)block_align) / (long)smp_per_blk;
    if (avg_bytes_sec <= 0) avg_bytes_sec = 1;

    memset(wav_hdr, 0, ADPCM_WAV_HDR_SZ);
    memcpy(wav_hdr + 0,  "RIFF", 4);
    *(unsigned long *)(wav_hdr + 4)   = 52UL + (unsigned long)out_data_sz;
    memcpy(wav_hdr + 8,  "WAVE", 4);
    memcpy(wav_hdr + 12, "fmt ", 4);
    *(unsigned long *)(wav_hdr + 16)  = 20UL;
    *(unsigned short *)(wav_hdr + 20) = 0x0011;
    *(unsigned short *)(wav_hdr + 22) = (unsigned short)st.src_channels;
    *(unsigned long *)(wav_hdr + 24)  = (unsigned long)st.sample_rate;
    *(unsigned long *)(wav_hdr + 28)  = (unsigned long)avg_bytes_sec;
    *(unsigned short *)(wav_hdr + 32) = (unsigned short)block_align;
    *(unsigned short *)(wav_hdr + 34) = (unsigned short)bits;
    *(unsigned short *)(wav_hdr + 36) = 2;
    *(unsigned short *)(wav_hdr + 38) = (unsigned short)smp_per_blk;
    memcpy(wav_hdr + 40, "fact", 4);
    *(unsigned long *)(wav_hdr + 44)  = 4UL;
    *(unsigned long *)(wav_hdr + 48)  = (unsigned long)total_frames;
    memcpy(wav_hdr + 52, "data", 4);
    *(unsigned long *)(wav_hdr + 56)  = (unsigned long)out_data_sz;

    fseek(fout, 0L, SEEK_SET);
    fwrite(wav_hdr, 1, ADPCM_WAV_HDR_SZ, fout);
    fclose(fout);

    *out_orig_sz = st.file_len;
    *out_new_sz  = (long)ADPCM_WAV_HDR_SZ + out_data_sz;
    return 1;
}

// FX_ConvertSingleADPCMToPCM() - Zero-allocache streaming Mono/Stereo -> VOC (0) or PCM WAV (1)
static int FX_ConvertSingleADPCMToPCM(const char *src_name, const char *dst_path,
                                      int out_wav_mode, long *out_orig_sz, long *out_new_sz)
{
    long total_out_frames, out_data_sz, voc_blk_len;
    int smp_l, smp_r, tc, pcm_wpos, rc;
    unsigned char wav_hdr[WAV_PCM_HDR_SZ];
    unsigned char voc_hdr[VOC_STEREO_HDR_SZ];
    unsigned char voc_eof;
    cnv_src_stream_t st;
    FILE *fout;

    rc = CNV_OpenSource(&st, src_name);
    if (rc <= 0) return rc;

    if (!CNV_NextFrame16(&st, &smp_l, &smp_r))
    {
        kclose(st.fp);
        CNV_LogSkip(src_name, "no_audio_samples", st.src_bits, st.src_channels);
        return -1;
    }

    fout = fopen(dst_path, "wb");
    if (!fout)
    {
        kclose(st.fp);
        CNV_LogSkip(src_name, "fopen_dst_fail", 0, 0);
        return -2;
    }

    memset(voc_hdr, 0, sizeof(voc_hdr));
    fwrite(voc_hdr, 1, out_wav_mode ? WAV_PCM_HDR_SZ
                                    : ((st.src_channels == 2) ? VOC_STEREO_HDR_SZ : VOC_HDR_SZ), fout);

    total_out_frames = 0;
    pcm_wpos         = 0;

    do
    {
        if (smp_l > 32512)  smp_l = 32512;
        if (smp_l < -32768) smp_l = -32768;
        s_cnv_iobuf[pcm_wpos++] = (unsigned char)(((smp_l + 128) >> 8) + 128);

        if (st.src_channels == 2)
        {
            if (smp_r > 32512)  smp_r = 32512;
            if (smp_r < -32768) smp_r = -32768;
            s_cnv_iobuf[pcm_wpos++] = (unsigned char)(((smp_r + 128) >> 8) + 128);
        }

        total_out_frames++;
        if (pcm_wpos >= (CNV_STREAM_BUFSZ - 4))
        {
            fwrite(s_cnv_iobuf, 1, (size_t)pcm_wpos, fout);
            pcm_wpos = 0;
        }
    } while (CNV_NextFrame16(&st, &smp_l, &smp_r));

    if (pcm_wpos > 0)
    {
        fwrite(s_cnv_iobuf, 1, (size_t)pcm_wpos, fout);
    }

    kclose(st.fp);
    out_data_sz = total_out_frames * (long)st.src_channels;

    if (out_wav_mode)
    {
        memset(wav_hdr, 0, WAV_PCM_HDR_SZ);
        memcpy(wav_hdr + 0,  "RIFF", 4);
        *(unsigned long *)(wav_hdr + 4)   = 36UL + (unsigned long)out_data_sz;
        memcpy(wav_hdr + 8,  "WAVE", 4);
        memcpy(wav_hdr + 12, "fmt ", 4);
        *(unsigned long *)(wav_hdr + 16)  = 16UL;
        *(unsigned short *)(wav_hdr + 20) = 1;
        *(unsigned short *)(wav_hdr + 22) = (unsigned short)st.src_channels;
        *(unsigned long *)(wav_hdr + 24)  = (unsigned long)st.sample_rate;
        *(unsigned long *)(wav_hdr + 28)  = (unsigned long)(st.sample_rate * (long)st.src_channels);
        *(unsigned short *)(wav_hdr + 32) = (unsigned short)st.src_channels;
        *(unsigned short *)(wav_hdr + 34) = 8;
        memcpy(wav_hdr + 36, "data", 4);
        *(unsigned long *)(wav_hdr + 40)  = (unsigned long)out_data_sz;

        fseek(fout, 0L, SEEK_SET);
        fwrite(wav_hdr, 1, WAV_PCM_HDR_SZ, fout);
        *out_new_sz = (long)WAV_PCM_HDR_SZ + out_data_sz;
    }
    else
    {
        voc_eof = 0x00;
        fwrite(&voc_eof, 1, 1, fout);
        memset(voc_hdr, 0, sizeof(voc_hdr));
        memcpy(voc_hdr + 0, "Creative Voice File\x1A", 20);
        *(unsigned short *)(voc_hdr + 20) = 26;

        if (st.src_channels == 1)
        {
            tc = (int)(256L - (1000000L / st.sample_rate));
            if (tc < 0)   tc = 0;
            if (tc > 255) tc = 255;

            *(unsigned short *)(voc_hdr + 22) = 0x010A;
            *(unsigned short *)(voc_hdr + 24) = 0x1129;
            voc_blk_len = out_data_sz + 2L;
            *(voc_hdr + 26) = 0x01;
            *(voc_hdr + 27) = (unsigned char)(voc_blk_len & 0xFF);
            *(voc_hdr + 28) = (unsigned char)((voc_blk_len >> 8) & 0xFF);
            *(voc_hdr + 29) = (unsigned char)((voc_blk_len >> 16) & 0xFF);
            *(voc_hdr + 30) = (unsigned char)tc;
            *(voc_hdr + 31) = 0;

            fseek(fout, 0L, SEEK_SET);
            fwrite(voc_hdr, 1, VOC_HDR_SZ, fout);
            *out_new_sz = (long)VOC_HDR_SZ + 1L + out_data_sz;
        }
        else
        {
            *(unsigned short *)(voc_hdr + 22) = 0x0114;
            *(unsigned short *)(voc_hdr + 24) = 0x111F;
            voc_blk_len = out_data_sz + 12L;
            *(voc_hdr + 26) = 0x09;
            *(voc_hdr + 27) = (unsigned char)(voc_blk_len & 0xFF);
            *(voc_hdr + 28) = (unsigned char)((voc_blk_len >> 8) & 0xFF);
            *(voc_hdr + 29) = (unsigned char)((voc_blk_len >> 16) & 0xFF);
            *(unsigned long *)(voc_hdr + 30)  = (unsigned long)st.sample_rate;
            *(voc_hdr + 34) = 8;
            *(voc_hdr + 35) = 2;
            *(unsigned short *)(voc_hdr + 36) = 0x0000;

            fseek(fout, 0L, SEEK_SET);
            fwrite(voc_hdr, 1, VOC_STEREO_HDR_SZ, fout);
            *out_new_sz = (long)VOC_STEREO_HDR_SZ + 1L + out_data_sz;
        }
    }

    fclose(fout);
    *out_orig_sz = st.file_len;
    return 1;
}

static int FX_BatchAlreadySeen(const char *fname)
{
    int i;
    char key[16];
    char *dot;

    strncpy(key, fname, 15);
    *(key + 15) = '\0';

    if (cnv_override_basename)
    {
        dot = strrchr(key, '.');
        if (dot != NULL)
        {
            *dot = '\0';
        }
    }

    for (i = 0; i < s_seen_count; i++)
    {
        if (stricmp(s_seen_files[i], key) == 0)
        {
            return 1;
        }
    }
    if (s_seen_count < MAX_BATCH_FILES)
    {
        strcpy(s_seen_files[s_seen_count], key);
        s_seen_count++;
    }
    return 0;
}

static int FX_HasSoundExt(const char *fname)
{
    const char *dot = strrchr(fname, '.');
    if (!dot) return 0;
    return (stricmp(dot, ".VOC") == 0 || stricmp(dot, ".WAV") == 0);
}

static void FX_RunBatchOverAllSoundFiles(int direction_mode, int param)
{
    int g, f, converted, skipped, res;
    long orig_sz, new_sz, total_orig, total_new;
    char fname[16];
    char out_path[ADPCM_OUTPATH_LEN];
    char base_name[ADPCM_BASENAME_LEN];
    char *dot_ptr;
    char *dir_name = (direction_mode == 0) ? "ADPCMCNV" : "PCMCONV";
    char *ext_str  = (direction_mode == 0) ? "WAV" : (param ? "WAV" : "VOC");
    struct find_t ff;
    unsigned rc;
    FILE *rep_fp;

    s_skip_log_cnt = 0;
    s_seen_count   = 0;
    converted      = 0;
    skipped        = 0;
    total_orig     = 0;
    total_new      = 0;

    mkdir(dir_name);
    rep_fp = fopen("SNDCNVRP.TXT", "wt");
    if (rep_fp)
    {
        fprintf(rep_fp, "=== DUKE3D 2-WAY AUDIO CONVERTER REPORT ===\n");
        fprintf(rep_fp, "Mode: %s | Param: %d | Output dir: %s\\\n\n",
                (direction_mode == 0) ? "SND2WAVAD" : "ADPCMTOPCM", param, dir_name);
    }

    // 1. Scan loose *.VOC and *.WAV in game root directory first (overrides GRP!)
    for (g = 0; g < 2; g++)
    {
        rc = _dos_findfirst((g == 0) ? "*.VOC" : "*.WAV", _A_NORMAL | _A_RDONLY | _A_ARCH, &ff);
        while (rc == 0)
        {
            if (!FX_BatchAlreadySeen(ff.name))
            {
                strncpy(base_name, ff.name, ADPCM_BASENAME_LEN - 1);
                base_name[ADPCM_BASENAME_LEN - 1] = '\0';
                dot_ptr = strrchr(base_name, '.');
                if (dot_ptr) *dot_ptr = '\0';
                sprintf(out_path, "%s\\%s.%s", dir_name, base_name, ext_str);

                res = (direction_mode == 0)
                    ? FX_ConvertSingleFileToADPCM(ff.name, out_path, param, &orig_sz, &new_sz)
                    : FX_ConvertSingleADPCMToPCM(ff.name, out_path, param, &orig_sz, &new_sz);

                if (res == 1)
                {
                    converted++;
                    total_orig += orig_sz;
                    total_new  += new_sz;
                    printf("  [ROOT] %-14s -> %-22s (%ld -> %ld B)\n",
                           ff.name, out_path, orig_sz, new_sz);
                    if (rep_fp)
                    {
                        fprintf(rep_fp, "  [ROOT] %-14s -> %-22s (%ld -> %ld B)\n",
                                ff.name, out_path, orig_sz, new_sz);
                    }
                }
                else if (res < 0) skipped++;
            }
            rc = _dos_findnext(&ff);
        }
    }

    // 2. Scan ALL files inside all loaded .GRP archives
    for (g = 0; g < numgroupfiles; g++)
    {
        if (gfilelist[g] == NULL) continue;
        for (f = 0; f < gnumfiles[g]; f++)
        {
            memcpy(fname, gfilelist[g] + (f * 16), 12);
            *(fname + 12) = '\0';
            if (!FX_HasSoundExt(fname)) continue;
            if (FX_BatchAlreadySeen(fname)) continue;

            strncpy(base_name, fname, ADPCM_BASENAME_LEN - 1);
            base_name[ADPCM_BASENAME_LEN - 1] = '\0';
            dot_ptr = strrchr(base_name, '.');
            if (dot_ptr) *dot_ptr = '\0';
            sprintf(out_path, "%s\\%s.%s", dir_name, base_name, ext_str);

            res = (direction_mode == 0)
                ? FX_ConvertSingleFileToADPCM(fname, out_path, param, &orig_sz, &new_sz)
                : FX_ConvertSingleADPCMToPCM(fname, out_path, param, &orig_sz, &new_sz);

            if (res == 1)
            {
                converted++;
                total_orig += orig_sz;
                total_new  += new_sz;
                printf("  [GRP ] %-14s -> %-22s (%ld -> %ld B)\n",
                       fname, out_path, orig_sz, new_sz);
                if (rep_fp)
                {
                    fprintf(rep_fp, "  [GRP ] %-14s -> %-22s (%ld -> %ld B)\n",
                            fname, out_path, orig_sz, new_sz);
                }
            }
            else if (res < 0) skipped++;
        }
    }

    printf("[BATCH CNV] Done! Converted: %d, Skipped: %d | Total: %ld KB -> %ld KB\n",
           converted, skipped, total_orig >> 10, total_new >> 10);

    if (s_skip_log_cnt > 0)
    {
        printf("\n--- Skipped files report (%d logged) ---\n", s_skip_log_cnt);
        for (f = 0; f < s_skip_log_cnt; f++)
        {
            printf("%s\n", s_skip_log[f]);
        }
        if (skipped > s_skip_log_cnt)
        {
            printf("  ... and %d more skipped files.\n", skipped - s_skip_log_cnt);
        }
    }

    if (rep_fp)
    {
        fprintf(rep_fp, "\nSummary: Converted = %d, Skipped = %d | Total: %ld KB -> %ld KB\n",
                converted, skipped, total_orig >> 10, total_new >> 10);
        if (s_skip_log_cnt > 0)
        {
            fprintf(rep_fp, "\n--- Skipped files (%d) ---\n", s_skip_log_cnt);
            for (f = 0; f < s_skip_log_cnt; f++)
            {
                fprintf(rep_fp, "%s\n", s_skip_log[f]);
            }
            if (skipped > s_skip_log_cnt)
            {
                fprintf(rep_fp, "  ... and %d more skipped files.\n", skipped - s_skip_log_cnt);
            }
        }
        fclose(rep_fp);
        printf("[BATCH CNV] Report saved to SNDCNVRP.TXT\n");
    }
}

void FX_BatchConvertSoundsToADPCM(int target_bits)
{
    if (target_bits < 2 || target_bits > 5) target_bits = 4;
    printf("\n[CNVSND2WAVAD] Converting ALL root + GRP VOC/WAV files to %d-bit ADPCM...\n", target_bits);
    FX_RunBatchOverAllSoundFiles(0, target_bits);
}

void FX_BatchConvertADPCMToPCM(int out_wav_mode)
{
    printf("\n[CNVADPCMTOPCM] Decoding ALL root + GRP ADPCM WAVs to %s...\n",
           out_wav_mode ? "WAV" : "VOC");
    FX_RunBatchOverAllSoundFiles(1, out_wav_mode);
}

//-----------------------------------------------------------------------------
//******** 2-WAY PCM VOC/WAV TO IMA/DVI ADPCM WAV CONVERTER - FINISH **********
//*****************************************************************************

