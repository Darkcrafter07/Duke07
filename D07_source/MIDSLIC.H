//============================================================================
// MIDSLIC.H
// Ultra Low-RAM Disk/GRP Streaming MIDI & XMI Slicer for Duke3D (Watcom C)
// Uses ~18KB static BSS and renders directly into 72,000-byte MusicPtr.
//============================================================================

#ifndef MIDMIDISLIC_H
#define MIDMIDISLIC_H

// RAM tiers (based on Z_AvailHeap() / totalmemory AFTER DGROUP & Build cache)
#define MUS_HEAP_10MB         2200000L   // ~10 MB RAM
#define MUS_HEAP_12MB         3200000L   // ~12 MB RAM
#define MUS_HEAP_16MB         6500000L   // ~16 MB RAM
#define MUS_HEAP_24MB         12000000L  // ~24 MB RAM
#define MUS_HEAP_32MB         17000000L  // ~32 MB RAM
#define MUS_HEAP_64MB         40000000L  // ~64 MB+ RAM

// XMI slice limits per RAM tier
#define SLICE_LIMIT_8MB       32000U     // 32 KB slices
#define SLICE_LIMIT_10MB      49152U     // 48 KB slices
#define SLICE_LIMIT_12MB      65536U     // 64 KB slices
#define SLICE_LIMIT_16MB      131072U    // 128 KB slices
#define SLICE_LIMIT_24MB      262144U    // 256 KB slices
#define SLICE_LIMIT_32MB      524288U    // 512 KB slices
#define SLICE_LIMIT_64MB      1048576U   // 1024 KB slices

// Total ping-pong buffer sizes (2 pages + 8 KB header/alignment headroom)
#define MUS_BUF_8MB           72000L
#define MUS_BUF_10MB          106496L
#define MUS_BUF_12MB          139264L
#define MUS_BUF_16MB          270336L
#define MUS_BUF_24MB          532480L
#define MUS_BUF_32MB          1056768L
#define MUS_BUF_64MB          2105344L

//----------------------------------------------------------------------------
// - Sounds.c integration (may be placed before "playmusic" instead - START -
//----------------------------------------------------------------------------
extern int m_midislic_busy;
extern int m_midislic_activepage;
extern int m_midislic_slice_count;
extern int m_midislic_cur_slice;
extern int m_midislic_disk_mode;
extern unsigned int m_midislic_nextbytes;

extern char midram;          // comline parameter declared in game.c
extern char midforcestream;  // engage MIDI/XMIDI streaming regardless of RAM
extern long midslicesize_kb; // force midi/xmidi stream chunk size, in game.c
//----------------------------------------------------------------------------
// - Sounds.c integration (may be placed before "playmusic" instead - FINISH -
//----------------------------------------------------------------------------


// Opens a MIDI ("MThd") or XMI ("FORM") file from GRP or disk for streaming.
// Returns 1 on success, 0 on error.
int MIDISLIC_OpenStreamFile(const char *filename);

// Renders the next <= slice_max_bytes XMI chunk directly into out_music_ptr.
// Automatically seeks back to track starts when EOF is reached (if loop != 0).
// Returns byte size of rendered XMI slice, or 0 on error/finish.
unsigned int MIDISLIC_RenderNextSlice(unsigned char *out_music_ptr,
                                  unsigned int slice_max_bytes,
                                  int loop_song);

// Returns 1 if a stream is currently open, 0 otherwise.
int MIDISLIC_IsStreamActive(void);

// Closes file handle and resets static stream state.
void MIDISLIC_CloseStream(void);

unsigned long MIDISLIC_GetLastSliceTicks(void);

#endif // MIDMIDISLIC_H
