//==============================================================================
// MD3DCONV.H - Duke3D Integer 3D Model Format (.D3M) & Built-in Batch Converter
// Written in Ken Silverman's ENGINE.C style for Watcom C 11.0c (DOS/4GW).
//==============================================================================
#ifndef _MD3DCONV_H_
#define _MD3DCONV_H_

#define D3M_MAGIC        0x314D3344L  // "D3M1" in little-endian
#define D3M_VERSION      1
#define D3M_MAX_LODS     3            // LOD 0 (high), LOD 1 (medium), LOD 2 (low)

// voxel 3d model collision
#define D3M_VGRID_XY     64
#define D3M_VGRID_Z      64
#define D3M_VGRID_WORDS  (D3M_VGRID_XY * D3M_VGRID_XY * 2) // 8192 longs = 32768 bytes

// 3d model baked shadow model
#define D3M_SHD_XY       64
#define D3M_SHD_WORDS    ((D3M_SHD_XY * D3M_SHD_XY) >> 5)  // 128 longs = 512 bytes

#pragma pack(push, 1)

typedef struct
{
    long  magic;
    short version;
    short num_lods;
    short num_frames;
    short skin_tilenum;
    short skin_width;
    short skin_height;
    short scale_xz;
    short scale_y;
    long  lod_dist[D3M_MAX_LODS];
    long  lod_offset[D3M_MAX_LODS];
    long  vgrid_offset; // Offset to 64x64x64 voxel-frost collision hull (32768 bytes)
    long  shd_offset;   // Offset to 64x64 1-bit baked ground shadow silhouette (512 bytes)
} d3m_header_t;

typedef struct
{
    short num_verts;
    short num_tris;
    long  tris_offset;
    long  frames_offset;
} d3m_lod_header_t;

typedef struct
{
    unsigned short v[3];
    unsigned short pad;
    unsigned short u[3];
    unsigned short v_tex[3];
} d3m_tri_t;

typedef struct
{
    short x;
    short y;
    short z;
    signed char nx;
    signed char ny;
} d3m_vert_t;

#pragma pack(pop)

// Convert single .MD3 or .OBJ (from disk or .GRP via kopen4load) into .D3M on disk
int convertmodeltod3m(char *srcname, char *dstpath, int skinw, int skinh, float unitscale);

// Convert single .D3M (from disk or .GRP via kopen4load) into .MD3 or .OBJ on disk
int convertd3mtomodel(char *srcname, char *dstpath, int lodidx, int frameidx, float invscale);

// Convert .MD3 or .OBJ into a malloc'd .D3M buffer in RAM, and try saving to dstpath on disk
void *convertmodeltod3mmem(char *srcname, char *dstpath, int skinw, int skinh, float unitscale, long *outsize);

// Batch convert all .MD3/.OBJ/.D3M from loaded .GRP archives + root folder override
// outmode: 0 = output .D3M (copies existing .D3M), 1 = output .MD3 (copies existing .MD3)
void batchconvertmodels3d(int outmode);

// Set 3D mdl converter mode, to D3M when 0 and to MD3 if 1, to OBJ if 2
extern char cnvm3d_mode;

#endif // _MD3DCONV_H_


