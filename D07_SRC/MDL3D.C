//==============================================================================
// MDL3D.C - Integer 3D Model Loader & No-FPU Software Rasterizer for Build
// Written in Ken Silverman's ENGINE.C style for Watcom C 11.0c (DOS/4GW).
// by Darkcrafter07, darkcrafter774@gmail.com
//==============================================================================
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include "build.h"
#include "pragmas.h"
#include "md3dconv.h"

// External Build Engine globals (from ENGINE.C / CACHE1D.C)
extern long globalposx, globalposy, globalposz;
extern short globalang;
extern long globalhoriz;
extern long viewingrange;
extern long xdimen, ydimen, halfxdimen;
extern long xdimscale, xdimenscale, yxaspect;
extern long windowx1, windowy1;
extern long frameoffset;
extern long ylookup[];
extern short startumost[], startdmost[];
extern short sintable[];
extern long waloff[];
extern short tilesizx[], tilesizy[];
extern char *palookup[];
extern long krecipint(long num);
extern char *transluc;
extern long globalvisibility;
extern sectortype sector[];
extern long getpalookup(long davis, long dashade);
extern unsigned char tile_shift[];
extern long reciptabletextureint[];
extern unsigned short sqrtable[], shlookup[];
extern char alwaysdraw3dmdlpixelized; // Set to 1 to force LQX pixelization on all triangles

extern void setmdlpalookup(unsigned char *palookupoffs);
#pragma aux setmdlpalookup parm [eax] modify exact [eax];
extern void setupmdltrivlin2(unsigned char *bufplc, unsigned char *palookupoffs, int xsiz, int ysiz, int transmode);
#pragma aux setupmdltrivlin2 parm [eax] [edx] [ebx] [ecx] modify exact [eax ebx ecx edx];
extern void mdltrivlin2LQX(long uplc, long vplc, long uinc, long vinc, unsigned char *p, int cnt);
#pragma aux mdltrivlin2LQX parm [eax] [edx] [ebx] [ecx] modify exact [eax edx];
extern void mdltrivlin2LQ3X(long uplc, long vplc, long uinc, long vinc, unsigned char *p, int cnt);
#pragma aux mdltrivlin2LQ3X parm [eax] [edx] [ebx] [ecx] modify exact [eax edx];
extern void mdltrivlin2persp(long iz, long uz, long vz, long diz, long duz, long dvz, unsigned char *p, int cnt, int xstep);
#pragma aux mdltrivlin2persp parm [eax] [edx] [ebx] [ecx] [esi] [edi] modify exact [eax ebx ecx edx esi edi];
extern void mdlshadowvline(long uplc, long vplc, long uinc, long vinc, unsigned char *p, int cnt, int xstep);
#pragma aux mdlshadowvline parm [eax] [edx] [ebx] [ecx] modify exact [eax ebx ecx edx esi edi];

long mdlshddarkcol = 0;             // to be externed in asm
unsigned long *mdlshdmapptr = NULL; // to be externed in asm

char xpxlzfctr = 2; // Pixelization factor for near triangles (later extern from engine.c)

#define MAXMODELS3D      1024
#define MAXMODELVERTS    4096
#define MAXMODELTRIS     8192
#define DEFAULTLOD0DIST  12288L
#define DEFAULTLOD1DIST  24576L
#define DEFAULTLOD2DIST  49152L

#pragma aux nsqrtasm =\
	"test eax, 0xff000000",\
	"mov ebx, eax",\
	"jnz short over24",\
	"shr ebx, 12",\
	"mov cx, word ptr shlookup[ebx*2]",\
	"jmp short under24",\
	"over24: shr ebx, 24",\
	"mov cx, word ptr shlookup[ebx*2+8192]",\
	"under24: shr eax, cl",\
	"mov cl, ch",\
	"mov ax, word ptr sqrtable[eax*2]",\
	"shr eax, cl",\
	parm nomemory [eax]\
	modify exact [eax ebx ecx]\

#pragma aux krecipintfast =\
	"cmp eax, 4095",\
	"jbe short krfasttbl",\
	"bsr ecx, eax",\
	"sub ecx, 11",\
	"mov ebx, eax",\
	"shr ebx, cl",\
	"mov eax, dword ptr reciptabletextureint[ebx*4]",\
	"shr eax, cl",\
	"jmp short krfastend",\
"krfasttbl:",\
	"test eax, eax",\
	"jz short krfastzero",\
	"mov eax, dword ptr reciptabletextureint[eax*4]",\
	"jmp short krfastend",\
"krfastzero:",\
	"mov eax, 7FFFFFFFh",\
"krfastend:",\
	parm [eax]\
	value [eax]\
	modify exact [eax ebx ecx]

typedef struct
{
	char filename[32];
	short skinnum;
	short scalepct;
	long loddist[D3M_MAX_LODS];
	char spritefallback;
	char backfacecull;
	char floorceilclip;
	char wallclip;
	char voxelcoll;
	char castshadow;
	char maxpix;
	long boundrad;
	long lminx, lmaxx, lminy, lmaxy, lminz, lmaxz;
	long cacheptr;
	char cachelock;
	char failed;
} model3dslot;

typedef struct
{
	short triidx;
	long avgz;
} model3dsortitem;

typedef struct
{
	long sx, sy, sz;
	long cx, cy;
	long dceil, dflor;
} model3dprojvert;

typedef struct
{
	long x, y, z;
	long u, v;
	long dceil, dflor;
} clipvert3d;

static model3dslot modelslot[MAXMODELS3D];
static short tiletomodel[MAXTILES];
static int nummodels3d = 0;
static int models3dinited = 0;

static model3dprojvert projverts[MAXMODELVERTS];
static model3dsortitem sorttris[MAXMODELTRIS];

void initmodels3d(void)
{
	long i;

	memset(modelslot, 0, sizeof(modelslot));
	for (i = 0; i < MAXTILES; i++)
		tiletomodel[i] = -1;

	nummodels3d = 0;
	models3dinited = 1;

	loadmodeldefs("MODELS.DEF");
}

int registermodel3d(short tilenum, char *d3mfilename, short skinnum, int scalepct,
                    long lod0dist, long lod1dist, long lod2dist,
                    int spritefallback, int backfacecull, int floorceilclip,
                    int wallclip, int voxelcoll, int castshadow, int maxpix)
{
	int slot;
	long fil;
	char cached3m[64];

	if (!models3dinited) initmodels3d();
	if ((tilenum < 0) || (tilenum >= MAXTILES) || (!d3mfilename) || (!d3mfilename[0]))
		return(0);
	if (nummodels3d >= MAXMODELS3D)
		return(0);

	slot = nummodels3d++;
	memset(&modelslot[slot], 0, sizeof(model3dslot));
	strncpy(modelslot[slot].filename, d3mfilename, sizeof(modelslot[slot].filename) - 1);
	modelslot[slot].skinnum        = (skinnum >= 0) ? skinnum : tilenum;
	modelslot[slot].scalepct       = (scalepct > 0) ? (short)scalepct : 100;
	modelslot[slot].loddist[0]     = (lod0dist > 0) ? lod0dist : DEFAULTLOD0DIST;
	modelslot[slot].loddist[1]     = (lod1dist > 0) ? lod1dist : DEFAULTLOD1DIST;
	modelslot[slot].loddist[2]     = (lod2dist > 0) ? lod2dist : DEFAULTLOD2DIST;
	modelslot[slot].spritefallback = spritefallback ? 1 : 0;
	modelslot[slot].backfacecull   = backfacecull ? 1 : 0;
	modelslot[slot].floorceilclip  = floorceilclip ? 1 : 0;
	modelslot[slot].wallclip       = (char)wallclip;
	modelslot[slot].voxelcoll      = (char)voxelcoll;
	modelslot[slot].castshadow     = castshadow ? 1 : 0;

	if (maxpix < 1) maxpix = 1;
	if (maxpix > 3) maxpix = 3;
	modelslot[slot].maxpix = (char)maxpix;
	modelslot[slot].cachelock = 1;
	tiletomodel[tilenum] = (short)slot;

	if (ismd3orobjext(modelslot[slot].filename))
	{
		buildd3mcachepath(modelslot[slot].filename, cached3m, sizeof(cached3m));
		fil = kopen4load(cached3m, 0);
		if (fil >= 0)
		{
			kclose(fil);
		}
		else if (!convertmodeltod3m(modelslot[slot].filename, cached3m, 128, 128, 16.0f))
		{
			modelslot[slot].failed = 1;
		}
	}
	return(1);
}

// Helper: parse next token from line, supporting "quoted strings with spaces" and inline // or # comments
static char *nextdeftoken(char **pcur, char *outbuf, int maxlen)
{
	char *p;
	int len;

	p = *pcur;
	while ((*p == ' ') || (*p == '\t')) p++;

	// Stop at end of line or inline comment
	if ((*p == 0) || (*p == '#') || (*p == ';') || ((p[0] == '/') && (p[1] == '/')))
	{
		*pcur = p;
		return(NULL);
	}

	len = 0;
	if (*p == '"')
	{
		p++; // Skip opening quote
		while (*p && (*p != '"'))
		{
			if (len < maxlen - 1) outbuf[len++] = *p;
			p++;
		}
		if (*p == '"') p++; // Skip closing quote
	}
	else
	{
		while (*p && (*p != ' ') && (*p != '\t') && (*p != '#') && (*p != ';'))
		{
			if ((p[0] == '/') && (p[1] == '/')) break;
			if (len < maxlen - 1) outbuf[len++] = *p;
			p++;
		}
	}

	outbuf[len] = 0;
	*pcur = p;
	return(outbuf);
}

int loadmodeldefs(char *deffilename)
{
	int tnum, stnum, sc, fb, bfc, fcc, wclip;
	int vcoll, shd, mpix, pos_idx;
	long fil, flen, pos, linelen, count;
	long d0, d1, d2, val;
	char *buf, *pcur, *eq, ch, line[512];
	char tok[128], fname[64], key[32];

	fil = kopen4load(deffilename, 0);
	if (fil < 0) return(0);
	flen = kfilelength(fil);
	if ((flen <= 0) || (flen > 131072L))
	{
		kclose(fil);
		return(0);
	}
	buf = (char *)malloc((size_t)flen + 1);
	if (!buf)
	{
		kclose(fil);
		return(0);
	}
	kread(fil, buf, flen);
	kclose(fil);
	buf[flen] = 0;

	pos = 0; linelen = 0; count = 0;
	while (pos <= flen)
	{
		ch = buf[pos++];
		if ((ch == '\r') || (ch == '\n') || (ch == 0))
		{
			if (linelen > 0)
			{
				line[linelen] = 0;
				pcur = line;

				// 1. Keyword ("model")
				if (nextdeftoken(&pcur, tok, sizeof(tok)) && (stricmp(tok, "model") == 0))
				{
					// Default values if omitted
					tnum  = -1;
					stnum = -1;
					sc    = 100;
					d0    = DEFAULTLOD0DIST;
					d1    = DEFAULTLOD1DIST;
					d2    = DEFAULTLOD2DIST;
					fb    = 1;
					bfc   = 1;
					fcc   = 0;
					wclip = 0;
					vcoll = 1;
					shd   = 1;
					mpix  = 3;
					fname[0] = 0;

					// 2. Mandatory <tile> and <filename> (filename can be "quoted")
					if (nextdeftoken(&pcur, tok, sizeof(tok)))
						tnum = (int)atol(tok);
					if (nextdeftoken(&pcur, tok, sizeof(tok)))
					{
						strncpy(fname, tok, sizeof(fname) - 1);
						fname[sizeof(fname) - 1] = 0;
					}

					// 3. Remaining tokens: supports both named "key=val" and legacy positional numbers
					pos_idx = 0;
					while (nextdeftoken(&pcur, tok, sizeof(tok)) != NULL)
					{
						eq = strchr(tok, '=');
						if (eq != NULL)
						{
							int klen = (int)(eq - tok);
							if (klen >= (int)sizeof(key)) klen = (int)sizeof(key) - 1;
							memcpy(key, tok, (size_t)klen);
							key[klen] = 0;
							val = atol(eq + 1);

							if ((stricmp(key, "skin") == 0) || (stricmp(key, "skintile") == 0))
								stnum = (int)val;
							else if (stricmp(key, "scale") == 0)
								sc = (int)val;
							else if (stricmp(key, "lod0") == 0)
								d0 = val;
							else if (stricmp(key, "lod1") == 0)
								d1 = val;
							else if (stricmp(key, "lod2") == 0)
								d2 = val;
							else if ((stricmp(key, "sprite") == 0) || (stricmp(key, "fallback") == 0))
								fb = (int)val;
							else if ((stricmp(key, "bfc") == 0) || (stricmp(key, "backface") == 0))
								bfc = (int)val;
							else if ((stricmp(key, "flatsclip") == 0) || (stricmp(key, "fc") == 0))
								fcc = (int)val;
							else if ((stricmp(key, "wallclip") == 0) || (stricmp(key, "wc") == 0))
								wclip = (int)val;
							else if ((stricmp(key, "voxelcoll") == 0) || (stricmp(key, "coll") == 0))
								vcoll = (int)val;
							else if ((stricmp(key, "shadow") == 0) || (stricmp(key, "shd") == 0))
								shd = (int)val;
							else if ((stricmp(key, "maxpix") == 0) || (stricmp(key, "pix") == 0))
								mpix = (int)val;
						}
						else
						{
							// Legacy positional parameter fallback
							val = atol(tok);
							switch (pos_idx)
							{
								case 0:  stnum = (int)val; break;
								case 1:  sc    = (int)val; break;
								case 2:  d0    = val;      break;
								case 3:  d1    = val;      break;
								case 4:  d2    = val;      break;
								case 5:  fb    = (int)val; break;
								case 6:  bfc   = (int)val; break;
								case 7:  fcc   = (int)val; break;
								case 8:  wclip = (int)val; break;
								case 9:  vcoll = (int)val; break;
								case 10: shd   = (int)val; break;
								case 11: mpix  = (int)val; break;
							}
							pos_idx++;
						}
					}

					if ((tnum >= 0) && (fname[0] != 0))
					{
						if (registermodel3d((short)tnum, fname, (short)stnum, sc,
						                    d0, d1, d2, fb, bfc, fcc, wclip, vcoll, shd, mpix))
						{
							count++;
						}
					}
				}
				linelen = 0;
			}
			if (ch == 0) break;
		}
		else if (linelen < (long)(sizeof(line) - 1))
		{
			line[linelen++] = ch;
		}
	}

	free(buf);
	return((int)count);
}

int hasmodel3d(short tilenum)
{
	if ((!models3dinited) || (tilenum < 0) || (tilenum >= MAXTILES))
		return(0);
	return((tiletomodel[tilenum] >= 0) ? 1 : 0);
}

static int ismd3orobjext(char *path)
{
	char *dot;
	dot = strrchr(path, '.');
	if (!dot) return(0);
	if ((stricmp(dot, ".md3") == 0) || (stricmp(dot, ".obj") == 0))
		return(1);
	return(0);
}

static void buildd3mcachepath(char *srcpath, char *outpath, int maxlen)
{
	char *dot;
	strncpy(outpath, srcpath, maxlen - 1);
	outpath[maxlen - 1] = 0;
	dot = strrchr(outpath, '.');
	if (dot && ((dot - outpath) + 5 < maxlen))
	{
		strcpy(dot, ".D3M");
	}
	else if ((int)strlen(outpath) + 5 < maxlen)
	{
		strcat(outpath, ".D3M");
	}
}

static d3m_header_t *acquiremodel3d(int slot)
{
	void *rambuf;
	int v, need_rebuild;
	long fil, flen, maxr2, r2, vx, vy;
	char loadpath[64];
	model3dslot *ms;
	d3m_header_t *hdr, test_hdr;
	d3m_lod_header_t *lhdr0;
	d3m_vert_t *verts0;

	ms = &modelslot[slot];
	if (ms->failed) return(NULL);

	if (ms->cacheptr != 0)
	{
		ms->cachelock = 200;
		return((d3m_header_t *)ms->cacheptr);
	}

	if (ismd3orobjext(ms->filename))
	{
		buildd3mcachepath(ms->filename, loadpath, sizeof(loadpath));
		need_rebuild = 1;
		fil = kopen4load(loadpath, 0);
		if (fil >= 0)
		{
			flen = kfilelength(fil);
			if ((kread(fil, &test_hdr, sizeof(test_hdr)) == sizeof(test_hdr)) &&
			    (test_hdr.magic == D3M_MAGIC) && (test_hdr.version == D3M_VERSION) &&
			    (test_hdr.vgrid_offset > 0) && (test_hdr.shd_offset > 0) &&
			    (flen >= test_hdr.shd_offset + (long)(D3M_SHD_WORDS * sizeof(unsigned long))))
			{
				klseek(fil, 0L, SEEK_SET);
				need_rebuild = 0;
			}
			else
			{
				kclose(fil);
				fil = -1;
			}
		}

		if (need_rebuild)
		{
			rambuf = convertmodeltod3mmem(ms->filename, loadpath, 128, 128, 16.0f, &flen);
			if (!rambuf)
			{
				ms->failed = 1;
				return(NULL);
			}
			ms->cachelock = 200;
			allocache(&ms->cacheptr, flen, &ms->cachelock);
			if (ms->cacheptr == 0)
			{
				free(rambuf);
				return(NULL);
			}
			memcpy((void *)ms->cacheptr, rambuf, (size_t)flen);
			free(rambuf);
		}
		else
		{
			flen = kfilelength(fil);
			ms->cachelock = 200;
			allocache(&ms->cacheptr, flen, &ms->cachelock);
			if (ms->cacheptr == 0)
			{
				kclose(fil);
				return(NULL);
			}
			kread(fil, (void *)ms->cacheptr, flen);
			kclose(fil);
		}
	}
	else
	{
		strncpy(loadpath, ms->filename, sizeof(loadpath) - 1);
		loadpath[sizeof(loadpath) - 1] = 0;
		fil = kopen4load(loadpath, 0);
		if (fil < 0)
		{
			ms->failed = 1;
			return(NULL);
		}
		flen = kfilelength(fil);
		if (flen < (long)sizeof(d3m_header_t))
		{
			kclose(fil);
			ms->failed = 1;
			return(NULL);
		}
		ms->cachelock = 200;
		allocache(&ms->cacheptr, flen, &ms->cachelock);
		if (ms->cacheptr == 0)
		{
			kclose(fil);
			return(NULL);
		}
		kread(fil, (void *)ms->cacheptr, flen);
		kclose(fil);
	}

	hdr = (d3m_header_t *)ms->cacheptr;
	if ((hdr->magic != D3M_MAGIC) || (hdr->version != D3M_VERSION) ||
	    (hdr->num_lods <= 0) || (hdr->num_frames <= 0))
	{
		ms->cachelock = 1;
		ms->failed = 1;
		return(NULL);
	}

	// Precompute exact horizontal bounding radius & local AABB once on load
	lhdr0 = (d3m_lod_header_t *)((char *)hdr + hdr->lod_offset[0]);
	verts0 = (d3m_vert_t *)((char *)hdr + lhdr0->frames_offset);
	maxr2 = 0;
	ms->lminx = ms->lminy = ms->lminz =  0x7fffffffL;
	ms->lmaxx = ms->lmaxy = ms->lmaxz = -0x7fffffffL;
	for (v = 0; v < lhdr0->num_verts; v++)
	{
		vx = (long)verts0[v].x;
		vy = (long)verts0[v].y;
		if (vx < ms->lminx) ms->lminx = vx;
		if (vx > ms->lmaxx) ms->lmaxx = vx;
		if (vy < ms->lminy) ms->lminy = vy;
		if (vy > ms->lmaxy) ms->lmaxy = vy;
		if ((long)verts0[v].z < ms->lminz) ms->lminz = (long)verts0[v].z;
		if ((long)verts0[v].z > ms->lmaxz) ms->lmaxz = (long)verts0[v].z;

		vx >>= 2;
		vy >>= 2;
		r2 = vx * vx + vy * vy;
		if (r2 > maxr2) maxr2 = r2;
	}
	ms->boundrad = (maxr2 > 0) ? (nsqrtasm(maxr2) << 2) : 0L;

	return(hdr);
}

static long approxdist3d(long dx, long dy)
{
	dx = klabs(dx);
	dy = klabs(dy);
	if (dx > dy) return(dx + (dy >> 1));
	return(dy + (dx >> 1));
}



#define SORT_BUCKETS 256
#define MAX_MODEL_TRIS 2048
static short bucket_head[SORT_BUCKETS];
static short bucket_next[MAX_MODEL_TRIS];
static long  tri_avgz[MAX_MODEL_TRIS];

// Single-pass O(N) bucket sort without comparisons or struct swaps.
// Returns the head triangle index in back-to-front order, or -1 if empty.
static short sortmodeltris_bucket(int numtris, long minz, long maxz)
{
    int i, b;
    long range, inv_range, z;
    short head, curr, nxt;

    head = -1;

    if (numtris <= 0) return -1;
    if (numtris > MAX_MODEL_TRIS) numtris = MAX_MODEL_TRIS;

    // Reset bucket heads
    memset(bucket_head, -1, sizeof(bucket_head));

    range = maxz - minz;
    if (range <= 0) range = 1;

    // Scale factor to map (z - minz) into [0..255] without division in loop
    inv_range = divscale16(255L, range);

    for (i = 0; i < numtris; i++)
    {
        z = tri_avgz[i];
        if (z < 0)
        {
            bucket_next[i] = -2; // Mark culled triangle
            continue;
        }

        b = mulscale16(z - minz, inv_range);
        if (b < 0) b = 0;
        else if (b >= SORT_BUCKETS) b = SORT_BUCKETS - 1;

        bucket_next[i] = bucket_head[b];
        bucket_head[b] = (short)i;
    }

    // Link buckets into a single back-to-front list (255 down to 0)
    for (b = 0; b < SORT_BUCKETS; b++)
    {
        curr = bucket_head[b];
        while (curr != -1)
        {
            nxt = bucket_next[curr];
            bucket_next[curr] = head;
            head = curr;
            curr = nxt;
        }
    }

    return head;
}

// ---=== The C version of triangle rendering for porting - START ===---
// ---
static unsigned char *mdlC_bufplc = NULL;
static unsigned char *mdlC_palookupoffs = NULL;
static int mdlC_xmask = 0;
static int mdlC_ymask = 0;
static int mdlC_ybits = 0;
static int mdlC_transmode = 0;
static long mdlC_pinc = 0;

void setupmdltrivlinC(unsigned char *bufplc, unsigned char *palookupoffs,
                      int xsiz, int ysiz, int transmode)
{
	int ybits, tmp;

	mdlC_bufplc = bufplc;
	mdlC_palookupoffs = palookupoffs;
	mdlC_xmask = xsiz - 1;
	mdlC_ymask = ysiz - 1;
	mdlC_pinc = ylookup[1];

	// Compute log2(ysiz) equivalent to BSF instruction in A.ASM
	ybits = 0;
	tmp = ysiz;
	while (tmp > 1)
	{
		tmp >>= 1;
		ybits++;
	}
	mdlC_ybits = ybits;

	if ((transmode != 0) && (!transluc))
		mdlC_transmode = 0;
	else
		mdlC_transmode = transmode;
}

void setmdlpalookupC(unsigned char *palookupoffs)
{
	mdlC_palookupoffs = palookupoffs;
}

// 1x1 vertical span renderer
void mdltrivlinC(long uplc, long vplc, long uinc, long vinc,
                 unsigned char *p, int cnt)
{
	int i, tu, tv;
	long pinc;
	unsigned char texel, *xlut;

	if (cnt <= 0) return;
	pinc = mdlC_pinc;

	if (mdlC_transmode == 0)
	{
		// Branch 0: Opaque / masked (color index 255 = transparent)
		for (i = 0; i < cnt; i++)
		{
			tu = ((int)(uplc >> 8)) & mdlC_xmask;
			tv = ((int)(vplc >> 8)) & mdlC_ymask;
			texel = mdlC_bufplc[(tu << mdlC_ybits) + tv];
			if (texel != 255)
				p[0] = mdlC_palookupoffs[texel];
			uplc += uinc;
			vplc += vinc;
			p += pinc;
		}
	}
	else if (mdlC_transmode == 1)
	{
		// Branch 1: Translucent mode 1 (bg << 8 | fg)
		xlut = (unsigned char *)transluc;
		for (i = 0; i < cnt; i++)
		{
			tu = ((int)(uplc >> 8)) & mdlC_xmask;
			tv = ((int)(vplc >> 8)) & mdlC_ymask;
			texel = mdlC_bufplc[(tu << mdlC_ybits) + tv];
			if (texel != 255)
			{
				texel = mdlC_palookupoffs[texel];
				p[0] = xlut[((unsigned int)p[0] << 8) | texel];
			}
			uplc += uinc;
			vplc += vinc;
			p += pinc;
		}
	}
	else
	{
		// Branch 2: Translucent mode 2 (fg << 8 | bg)
		xlut = (unsigned char *)transluc;
		for (i = 0; i < cnt; i++)
		{
			tu = ((int)(uplc >> 8)) & mdlC_xmask;
			tv = ((int)(vplc >> 8)) & mdlC_ymask;
			texel = mdlC_bufplc[(tu << mdlC_ybits) + tv];
			if (texel != 255)
			{
				texel = mdlC_palookupoffs[texel];
				p[0] = xlut[((unsigned int)texel << 8) | p[0]];
			}
			uplc += uinc;
			vplc += vinc;
			p += pinc;
		}
	}
}

// LQ2X vertical span renderer (2px horizontal write for near triangles)
void mdltrivlinCLQX(long uplc, long vplc, long uinc, long vinc,
                    unsigned char *p, int cnt)
{
	int i, tu, tv;
	long pinc;
	unsigned char texel;

	if (cnt <= 0) return;
	pinc = mdlC_pinc;

	for (i = 0; i < cnt; i++)
	{
		tu = ((int)(uplc >> 8)) & mdlC_xmask;
		tv = ((int)(vplc >> 8)) & mdlC_ymask;
		texel = mdlC_bufplc[(tu << mdlC_ybits) + tv];
		if (texel != 255)
		{
			texel = mdlC_palookupoffs[texel];
			p[0] = texel;
			p[1] = texel;
		}
		uplc += uinc;
		vplc += vinc;
		p += pinc;
	}
}

// LQ3X vertical span renderer (3px horizontal write for ultra-near triangles)
void mdltrivlinCLQ3X(long uplc, long vplc, long uinc, long vinc,
                     unsigned char *p, int cnt)
{
	int i, tu, tv;
	long pinc;
	unsigned char texel;

	if (cnt <= 0) return;
	pinc = mdlC_pinc;

	for (i = 0; i < cnt; i++)
	{
		tu = ((int)(uplc >> 8)) & mdlC_xmask;
		tv = ((int)(vplc >> 8)) & mdlC_ymask;
		texel = mdlC_bufplc[(tu << mdlC_ybits) + tv];
		if (texel != 255)
		{
			texel = mdlC_palookupoffs[texel];
			p[0] = texel;
			p[1] = texel;
			p[2] = texel;
		}
		uplc += uinc;
		vplc += vinc;
		p += pinc;
	}
}
// ---
// ---=== The C version of triangle rendering for porting - FINISH ===---

#define MAXCOLRECIP 1024
static long colrecip[MAXCOLRECIP];
static int  colrecipinited = 0;

static void initcolrecip(void)
{
	int i;
	colrecip[0] = 0;
	for (i = 1; i < MAXCOLRECIP; i++)
		colrecip[i] = divscale24(1L, (long)i);
	colrecipinited = 1;
}

// Hybrid Perspective/Affine triangle rasterizer:
// Uses 32px perspective correction for near triangles (minsz < AFFINETHRESHDIST)
// and switches to fast L1-cached affine mapping for mid/far triangles.
#define AFFINETHRESHDIST 4096L
static void drawmodeltri(model3dprojvert *p0, model3dprojvert *p1, model3dprojvert *p2,
	long u0, long v0, long u1, long v1, long u2, long v2,
	unsigned char *bufplc, int xsiz, int ysiz, unsigned char *palookupoffs,
	int transmode, int doclipfc, long *daumost, long *dadmost, int maxpix)
{
	model3dprojvert *tptr;
	long tmp, x, x1, x2, totalw, segleftw, segrightw, minsz;
	long invtotalw, invsegleft, invsegright;
	long iz0, iz1, iz2, uz0, vz0, uz1, vz1, uz2, vz2;
	long dcz0, dfz0, dcz1, dfz1, dcz2, dfz2;
	int xstep, use_affine, xnice, ynice, xmask, ymask, secondhalf, rem, step, k, tu, tv;
	long alphanum, betanum, invseg, edgefrac;
	long ya, ua, va, iza, uza, vza, dcza, dfza;
	long yb, ub, vb, izb, uzb, vzb, dczb, dfzb;
	long y, ly, ry, colh, invcol, dyfrac, bpl;
	long diztot, duztot, dvztot;
	long curiz, curuz, curvz;
	long nxtiz, nxtuz, nxtvz;
	long z0, z1, uplc, vplc;
	long uend, vend;
	long uinc, vinc, invrem;
	long dc0, dc1, df0, df1, ycut;
	unsigned char *p, *xlut, texel;

	if (!colrecipinited) initcolrecip();

	// 1. Sort vertices left-to-right: p0->sx <= p1->sx <= p2->sx
	if (p0->sx > p1->sx)
	{
		tptr = p0; p0 = p1; p1 = tptr;
		tmp = u0; u0 = u1; u1 = tmp;
		tmp = v0; v0 = v1; v1 = tmp;
	}
	if (p1->sx > p2->sx)
	{
		tptr = p1; p1 = p2; p2 = tptr;
		tmp = u1; u1 = u2; u2 = tmp;
		tmp = v1; v1 = v2; v2 = tmp;
	}
	if (p0->sx > p1->sx)
	{
		tptr = p0; p0 = p1; p1 = tptr;
		tmp = u0; u0 = u1; u1 = tmp;
		tmp = v0; v0 = v1; v1 = tmp;
	}

	totalw = p2->sx - p0->sx;
	if (totalw <= 0) return;

	x1 = (p0->sx < 0) ? 0 : p0->sx;
	x2 = (p2->sx > xdimen) ? xdimen : p2->sx;
	if (x1 >= x2) return;

	// 2. Determine LQX pixelation step & Perspective vs Affine switch
	minsz = p0->sz;
	if (p1->sz < minsz) minsz = p1->sz;
	if (p2->sz < minsz) minsz = p2->sz;

	xstep = 1;
	if ((transmode == 0) && (maxpix > 1))
	{
		if (alwaysdraw3dmdlpixelized)
		{
			xstep = maxpix;
		}
		else if (minsz < 384L)
		{
			xstep = (maxpix >= 3) ? 3 : 2;
		}
		else if ((minsz < 768L) || (totalw > 48))
		{
			xstep = 2;
		}
	}
	if (xstep > 1)
	{
		if (x2 > xdimen - (xstep - 1)) x2 = xdimen - (xstep - 1);
		if (x1 >= x2) return;
	}

	use_affine = (minsz >= AFFINETHRESHDIST) ? 1 : 0;

	invtotalw   = (totalw < MAXCOLRECIP) ? colrecip[totalw] : divscale24(1L, totalw);
	segleftw    = p1->sx - p0->sx;
	segrightw   = p2->sx - p1->sx;
	invsegleft  = (segleftw > 0)  ? ((segleftw  < MAXCOLRECIP) ? colrecip[segleftw]  : divscale24(1L, segleftw))  : 0L;
	invsegright = (segrightw > 0) ? ((segrightw < MAXCOLRECIP) ? colrecip[segrightw] : divscale24(1L, segrightw)) : 0L;

	xnice = ((xsiz & (xsiz - 1)) == 0);
	ynice = ((ysiz & (ysiz - 1)) == 0);
	xmask = xsiz - 1;
	ymask = ysiz - 1;
	xlut  = (unsigned char *)transluc;
	bpl   = ylookup[1];

	// Precompute floor/ceiling 1/Z distances if clipping is enabled
	if (doclipfc)
	{
		if ((p0->dceil >= 0) && (p1->dceil >= 0) && (p2->dceil >= 0) &&
		    (p0->dflor >= 0) && (p1->dflor >= 0) && (p2->dflor >= 0))
		{
			doclipfc = 0;
		}
		else if (((p0->dceil < 0) && (p1->dceil < 0) && (p2->dceil < 0)) ||
		         ((p0->dflor < 0) && (p1->dflor < 0) && (p2->dflor < 0)))
		{
			return;
		}
		else
		{
			iz0 = krecipintfast(p0->sz);
			iz1 = krecipintfast(p1->sz);
			iz2 = krecipintfast(p2->sz);
			dcz0 = mulscale20(p0->dceil, iz0); dfz0 = mulscale20(p0->dflor, iz0);
			dcz1 = mulscale20(p1->dceil, iz1); dfz1 = mulscale20(p1->dflor, iz1);
			dcz2 = mulscale20(p2->dceil, iz2); dfz2 = mulscale20(p2->dflor, iz2);
		}
	}

	// ---=== FAST AFFINE PATH (Mid / Far triangles: zero krecip calls, single span)
	if (use_affine)
	{
		for (x = x1; x < x2; x += xstep)
		{
			secondhalf = (x >= p1->sx) || (segleftw <= 0);
			alphanum   = x - p0->sx;
			betanum    = secondhalf ? (x - p1->sx) : (x - p0->sx);
			invseg     = secondhalf ? invsegright : invsegleft;
			if (invseg == 0) continue;

			edgefrac = mulscale(alphanum, invtotalw, 0);
			ya = p0->sy + mulscale24(p2->sy - p0->sy, edgefrac);
			ua = u0     + mulscale24(u2     - u0,     edgefrac);
			va = v0     + mulscale24(v2     - v0,     edgefrac);
			if (doclipfc)
			{
				dcza = dcz0 + mulscale24(dcz2 - dcz0, edgefrac);
				dfza = dfz0 + mulscale24(dfz2 - dfz0, edgefrac);
			}

			edgefrac = mulscale(betanum, invseg, 0);
			if (!secondhalf)
			{
				yb = p0->sy + mulscale24(p1->sy - p0->sy, edgefrac);
				ub = u0     + mulscale24(u1     - u0,     edgefrac);
				vb = v0     + mulscale24(v1     - v0,     edgefrac);
				if (doclipfc)
				{
					dczb = dcz0 + mulscale24(dcz1 - dcz0, edgefrac);
					dfzb = dfz0 + mulscale24(dfz1 - dfz0, edgefrac);
				}
			}
			else
			{
				yb = p1->sy + mulscale24(p2->sy - p1->sy, edgefrac);
				ub = u1     + mulscale24(u2     - u1,     edgefrac);
				vb = v1     + mulscale24(v2     - v1,     edgefrac);
				if (doclipfc)
				{
					dczb = dcz1 + mulscale24(dcz2 - dcz1, edgefrac);
					dfzb = dfz1 + mulscale24(dfz2 - dfz1, edgefrac);
				}
			}

			if (ya > yb)
			{
				tmp = ya; ya = yb; yb = tmp;
				tmp = ua; ua = ub; ub = tmp;
				tmp = va; va = vb; vb = tmp;
				if (doclipfc)
				{
					tmp = dcza; dcza = dczb; dczb = tmp;
					tmp = dfza; dfza = dfzb; dfzb = tmp;
				}
			}

			colh = yb - ya;
			if (colh <= 0) continue;

			ly = (ya < daumost[x]) ? daumost[x] : ya;
			ry = (yb > dadmost[x]) ? dadmost[x] : yb;
			if (ly < 0) ly = 0;
			if (ry > ydimen) ry = ydimen;
			if (ly >= ry) continue;

			invcol = (colh < MAXCOLRECIP) ? colrecip[colh] : divscale24(1L, colh);

			// Analytical floor & ceiling span clipping (zero per-pixel overhead in ASM)
			if (doclipfc)
			{
				if (ly == ya) { dc0 = dcza; df0 = dfza; }
				else
				{
					dyfrac = mulscale(ly - ya, invcol, 0);
					dc0 = dcza + mulscale24(dczb - dcza, dyfrac);
					df0 = dfza + mulscale24(dfzb - dfza, dyfrac);
				}
				if (ry == yb) { dc1 = dczb; df1 = dfzb; }
				else
				{
					dyfrac = mulscale(ry - ya, invcol, 0);
					dc1 = dcza + mulscale24(dczb - dcza, dyfrac);
					df1 = dfza + mulscale24(dfzb - dfza, dyfrac);
				}

				if ((dc0 < 0) && (dc1 < 0)) continue;
				if (dc0 < 0)
				{
					ycut = ly + scale(ry - ly, -dc0, dc1 - dc0);
					if (ycut > ly) ly = ycut;
				}
				else if (dc1 < 0)
				{
					ycut = ly + scale(ry - ly, dc0, dc0 - dc1);
					if (ycut < ry) ry = ycut;
				}
				if (ly >= ry) continue;

				if ((df0 < 0) && (df1 < 0)) continue;
				if (df0 < 0)
				{
					ycut = ly + scale(ry - ly, -df0, df1 - df0);
					if (ycut > ly) ly = ycut;
				}
				else if (df1 < 0)
				{
					ycut = ly + scale(ry - ly, df0, df0 - df1);
					if (ycut < ry) ry = ycut;
				}
				if (ly >= ry) continue;
			}

			uinc = mulscale24(ub - ua, invcol);
			vinc = mulscale24(vb - va, invcol);

			if (ly > ya)
			{
				dyfrac = mulscale(ly - ya, invcol, 0);
				uplc   = ua + mulscale24(ub - ua, dyfrac);
				vplc   = va + mulscale24(vb - va, dyfrac);
			}
			else
			{
				uplc = ua;
				vplc = va;
			}

			p = (unsigned char *)(frameoffset + ylookup[ly] + x);

			if (xnice && ynice)
			{
				if (xstep == 3)
					mdltrivlin2LQ3X(uplc, vplc, uinc, vinc, p, (int)(ry - ly));
				else if (xstep == 2)
					mdltrivlin2LQX(uplc, vplc, uinc, vinc, p, (int)(ry - ly));
				else
					mdltrivlin2(uplc, vplc, uinc, vinc, p, (int)(ry - ly));
			}
			else
			{
				for (k = (int)(ry - ly); k > 0; k--, p += bpl)
				{
					tu = (int)(uplc >> 8);
					tv = (int)(vplc >> 8);
					while (tu >= xsiz) tu -= xsiz;
					while (tu < 0)     tu += xsiz;
					while (tv >= ysiz) tv -= ysiz;
					while (tv < 0)     tv += ysiz;
					texel = bufplc[tu * ysiz + tv];
					if (texel != 255)
					{
						texel = palookupoffs[texel];
						if ((transmode == 0) || (!xlut))
						{
							p[0] = texel;
							if (xstep > 1) p[1] = texel;
							if (xstep > 2) p[2] = texel;
						}
						else if (transmode == 1)
							p[0] = xlut[((unsigned int)p[0] << 8) | texel];
						else
							p[0] = xlut[((unsigned int)texel << 8) | p[0]];
					}
					uplc += uinc;
					vplc += vinc;
				}
			}
		}
		return;
	}
	// ---=== PERSPECTIVE-CORRECT PATH (Near triangles: 32px subdivision step in ASM)
	iz0 = krecipintfast(p0->sz);
	iz1 = krecipintfast(p1->sz);
	iz2 = krecipintfast(p2->sz);

	uz0 = mulscale20(u0, iz0); vz0 = mulscale20(v0, iz0);
	uz1 = mulscale20(u1, iz1); vz1 = mulscale20(v1, iz1);
	uz2 = mulscale20(u2, iz2); vz2 = mulscale20(v2, iz2);

	for (x = x1; x < x2; x += xstep)
	{
		secondhalf = (x >= p1->sx) || (segleftw <= 0);
		alphanum   = x - p0->sx;
		betanum    = secondhalf ? (x - p1->sx) : (x - p0->sx);
		invseg     = secondhalf ? invsegright : invsegleft;
		if (invseg == 0) continue;

		edgefrac = mulscale(alphanum, invtotalw, 0);
		ya  = p0->sy + mulscale24(p2->sy - p0->sy, edgefrac);
		iza = iz0    + mulscale24(iz2    - iz0,    edgefrac);
		uza = uz0    + mulscale24(uz2    - uz0,    edgefrac);
		vza = vz0    + mulscale24(vz2    - vz0,    edgefrac);
		if (doclipfc)
		{
			dcza = dcz0 + mulscale24(dcz2 - dcz0, edgefrac);
			dfza = dfz0 + mulscale24(dfz2 - dfz0, edgefrac);
		}

		edgefrac = mulscale(betanum, invseg, 0);
		if (!secondhalf)
		{
			yb  = p0->sy + mulscale24(p1->sy - p0->sy, edgefrac);
			izb = iz0    + mulscale24(iz1    - iz0,    edgefrac);
			uzb = uz0    + mulscale24(uz1    - uz0,    edgefrac);
			vzb = vz0    + mulscale24(vz1    - vz0,    edgefrac);
			if (doclipfc)
			{
				dczb = dcz0 + mulscale24(dcz1 - dcz0, edgefrac);
				dfzb = dfz0 + mulscale24(dfz1 - dfz0, edgefrac);
			}
		}
		else
		{
			yb  = p1->sy + mulscale24(p2->sy - p1->sy, edgefrac);
			izb = iz1    + mulscale24(iz2    - iz1,    edgefrac);
			uzb = uz1    + mulscale24(uz2    - uz1,    edgefrac);
			vzb = vz1    + mulscale24(vz2    - vz1,    edgefrac);
			if (doclipfc)
			{
				dczb = dcz1 + mulscale24(dcz2 - dcz1, edgefrac);
				dfzb = dfz1 + mulscale24(dfz2 - dfz1, edgefrac);
			}
		}

		if (ya > yb)
		{
			tmp = ya;  ya  = yb;  yb  = tmp;
			tmp = iza; iza = izb; izb = tmp;
			tmp = uza; uza = uzb; uzb = tmp;
			tmp = vza; vza = vzb; vzb = tmp;
			if (doclipfc)
			{
				tmp = dcza; dcza = dczb; dczb = tmp;
				tmp = dfza; dfza = dfzb; dfzb = tmp;
			}
		}

		colh = yb - ya;
		if (colh <= 0) continue;

		ly = (ya < daumost[x]) ? daumost[x] : ya;
		ry = (yb > dadmost[x]) ? dadmost[x] : yb;
		if (ly < 0) ly = 0;
		if (ry > ydimen) ry = ydimen;
		if (ly >= ry) continue;

		invcol = (colh < MAXCOLRECIP) ? colrecip[colh] : divscale24(1L, colh);

		// Analytical floor & ceiling span clipping (zero per-pixel overhead in ASM)
		if (doclipfc)
		{
			if (ly == ya) { dc0 = dcza; df0 = dfza; }
			else
			{
				dyfrac = mulscale(ly - ya, invcol, 0);
				dc0 = dcza + mulscale24(dczb - dcza, dyfrac);
				df0 = dfza + mulscale24(dfzb - dfza, dyfrac);
			}
			if (ry == yb) { dc1 = dczb; df1 = dfzb; }
			else
			{
				dyfrac = mulscale(ry - ya, invcol, 0);
				dc1 = dcza + mulscale24(dczb - dcza, dyfrac);
				df1 = dfza + mulscale24(dfzb - dfza, dyfrac);
			}

			if ((dc0 < 0) && (dc1 < 0)) continue;
			if (dc0 < 0)
			{
				ycut = ly + scale(ry - ly, -dc0, dc1 - dc0);
				if (ycut > ly) ly = ycut;
			}
			else if (dc1 < 0)
			{
				ycut = ly + scale(ry - ly, dc0, dc0 - dc1);
				if (ycut < ry) ry = ycut;
			}
			if (ly >= ry) continue;

			if ((df0 < 0) && (df1 < 0)) continue;
			if (df0 < 0)
			{
				ycut = ly + scale(ry - ly, -df0, df1 - df0);
				if (ycut > ly) ly = ycut;
			}
			else if (df1 < 0)
			{
				ycut = ly + scale(ry - ly, df0, df0 - df1);
				if (ycut < ry) ry = ycut;
			}
			if (ly >= ry) continue;
		}

		diztot = izb - iza;
		duztot = uzb - uza;
		dvztot = vzb - vza;

		if (ly == ya)
		{
			curiz = iza;
			curuz = uza;
			curvz = vza;
		}
		else
		{
			dyfrac = mulscale(ly - ya, invcol, 0);
			curiz  = iza + mulscale24(diztot, dyfrac);
			curuz  = uza + mulscale24(duztot, dyfrac);
			curvz  = vza + mulscale24(dvztot, dyfrac);
		}

		p = (unsigned char *)(frameoffset + ylookup[ly] + x);

		// Fast ASM perspective-correct path (handles 32px subdivision & 1x/2x/3x internally)
		if (xnice && ynice && (transmode == 0))
		{
			mdltrivlin2persp(curiz, curuz, curvz,
			                 mulscale24(diztot, invcol),
			                 mulscale24(duztot, invcol),
			                 mulscale24(dvztot, invcol),
			                 p, (int)(ry - ly), xstep);
			continue;
		}

		// Fallback C path for translucency or non-power-of-2 textures
		z0   = krecipintfast((curiz >> 10) > 1 ? (curiz >> 10) : 1);
		uplc = mulscale20(curuz, z0);
		vplc = mulscale20(curvz, z0);

		y = ly;
		while (y < ry)
		{
			rem  = (int)(ry - y);
			step = (rem >= 32) ? 32 : rem;

			if ((y + step) == yb)
			{
				nxtiz = izb;
				nxtuz = uzb;
				nxtvz = vzb;
			}
			else
			{
				dyfrac = mulscale((y + step) - ya, invcol, 0);
				nxtiz  = iza + mulscale24(diztot, dyfrac);
				nxtuz  = uza + mulscale24(duztot, dyfrac);
				nxtvz  = vza + mulscale24(dvztot, dyfrac);
			}

			z1   = krecipintfast((nxtiz >> 10) > 1 ? (nxtiz >> 10) : 1);
			uend = mulscale20(nxtuz, z1);
			vend = mulscale20(nxtvz, z1);

			if (step == 32)
			{
				uinc = (uend - uplc) >> 5;
				vinc = (vend - vplc) >> 5;
			}
			else
			{
				invrem = colrecip[step] >> 8;
				uinc   = mulscale16(uend - uplc, invrem);
				vinc   = mulscale16(vend - vplc, invrem);
			}

			if (xnice && ynice)
			{
				mdltrivlin2(uplc, vplc, uinc, vinc, p, step);
				p += (long)step * bpl;
				y += step;
			}
			else
			{
				for (k = (int)(step); k > 0; k--, p += bpl)
				{
					tu = (int)(uplc >> 8);
					tv = (int)(vplc >> 8);
					while (tu >= xsiz) tu -= xsiz;
					while (tu < 0)     tu += xsiz;
					while (tv >= ysiz) tv -= ysiz;
					while (tv < 0)     tv += ysiz;
					texel = bufplc[tu * ysiz + tv];
					if (texel != 255)
					{
						texel = palookupoffs[texel];
						if ((transmode == 0) || (!xlut))
						{
							p[0] = texel;
							if (xstep > 1) p[1] = texel;
							if (xstep > 2) p[2] = texel;
						}
						else if (transmode == 1)
							p[0] = xlut[((unsigned int)p[0] << 8) | texel];
						else
							p[0] = xlut[((unsigned int)texel << 8) | p[0]];
					}
					uplc += uinc;
					vplc += vinc;
				}
				y += step;
			}

			uplc = uend;
			vplc = vend;
		}
	}
}

void drawslopedquadtri(long sx0, long sy0, long sz0, long u0, long v0,
                       long sx1, long sy1, long sz1, long u1, long v1,
                       long sx2, long sy2, long sz2, long u2, long v2,
                       unsigned char *bufplc, int xsiz, int ysiz,
                       unsigned char *palookupoffs, int transmode,
                       long *daumost, long *dadmost)
{
	int isnice;
	model3dprojvert p0, p1, p2;

	p0.sx = sx0; p0.sy = sy0; p0.sz = sz0; p0.cx = 0; p0.cy = 0; p0.dceil = 1024; p0.dflor = 1024;
	p1.sx = sx1; p1.sy = sy1; p1.sz = sz1; p1.cx = 0; p1.cy = 0; p1.dceil = 1024; p1.dflor = 1024;
	p2.sx = sx2; p2.sy = sy2; p2.sz = sz2; p2.cx = 0; p2.cy = 0; p2.dceil = 1024; p2.dflor = 1024;
	isnice = (((xsiz & (xsiz - 1)) == 0) && ((ysiz & (ysiz - 1)) == 0));
	if (isnice) setupmdltrivlin2(bufplc, palookupoffs, xsiz, ysiz, transmode);
	drawmodeltri(&p0, &p1, &p2, u0, v0, u1, v1, u2, v2,
	             bufplc, xsiz, ysiz, palookupoffs, transmode, 0, daumost, dadmost, 1);
}

// Clip a 3D triangle against near plane Z = 8 (Sutherland-Hodgman).
// Returns output polygon vertex count (0, 3, or 4).
static int clipnear3d(clipvert3d *inverts, clipvert3d *outverts)
{
	int i, j, outcnt;
	long z1, z2, num, den;
	clipvert3d *v1, *v2;

	outcnt = 0;
	for (i = 0; i < 3; i++)
	{
		j = (i + 1 == 3) ? 0 : (i + 1);
		v1 = &inverts[i];
		v2 = &inverts[j];
		z1 = v1->z;
		z2 = v2->z;

		if (z1 > 8)
		{
			outverts[outcnt++] = *v1;
			if (z2 <= 8)
			{
				num = z1 - 8;
				den = z1 - z2;
				outverts[outcnt].x = v1->x + scale(v2->x - v1->x, num, den);
				outverts[outcnt].y = v1->y + scale(v2->y - v1->y, num, den);
				outverts[outcnt].z = 8;
				outverts[outcnt].u = v1->u + scale(v2->u - v1->u, num, den);
				outverts[outcnt].v = v1->v + scale(v2->v - v1->v, num, den);
				outverts[outcnt].dceil = v1->dceil + scale(v2->dceil - v1->dceil, num, den);
				outverts[outcnt].dflor = v1->dflor + scale(v2->dflor - v1->dflor, num, den);
				outcnt++;
			}
		}
		else if (z2 > 8)
		{
			num = 8 - z1;
			den = z2 - z1;
			outverts[outcnt].x = v1->x + scale(v2->x - v1->x, num, den);
			outverts[outcnt].y = v1->y + scale(v2->y - v1->y, num, den);
			outverts[outcnt].z = 8;
			outverts[outcnt].u = v1->u + scale(v2->u - v1->u, num, den);
			outverts[outcnt].v = v1->v + scale(v2->v - v1->v, num, den);
			outverts[outcnt].dceil = v1->dceil + scale(v2->dceil - v1->dceil, num, den);
			outverts[outcnt].dflor = v1->dflor + scale(v2->dflor - v1->dflor, num, den);
			outcnt++;
		}
	}
	return(outcnt);
}

// Returns world-space horizontal bounding radius of a 3D model 
// for early wall occlusion (cached via nsqrtasm)
long getmodel3dradius(spritetype *tspr)
{
	int slot;
	model3dslot *ms;
	d3m_header_t *hdr;
	long scalexz;

	if ((!models3dinited) || (!tspr)) return(0);
	if ((tspr->picnum < 0) || (tspr->picnum >= MAXTILES)) return(0);
	slot = tiletomodel[tspr->picnum];
	if (slot < 0) return(0);

	ms = &modelslot[slot];
	hdr = acquiremodel3d(slot);
	if (!hdr) return(0);

	scalexz = scale((long)tspr->xrepeat * (long)ms->scalepct * (long)hdr->scale_xz, 5L, 6400L * 7L);
	if (scalexz <= 0) scalexz = 1;

	return((ms->boundrad * scalexz) >> 8);
}

// Perspective-correct 1-bit shadow triangle rasterizer (1/Z interpolated at column top & bottom)
static void drawmodelshadowquadtri(model3dprojvert *p0, model3dprojvert *p1, model3dprojvert *p2,
                                   long u0, long v0, long u1, long v1, long u2, long v2,
                                   long *daumost, long *dadmost, int xstep)
{
	int secondhalf;
	long tmp, x, x1, x2, totalw, segleftw, segrightw;
	long invtotalw, invsegleft, invsegright;
	long iz0, iz1, iz2, uz0, vz0, uz1, vz1, uz2, vz2;
	long iza, uza, vza, izb, uzb, vzb, curiz, curuz, curvz, endiz, enduz, endvz;
	long alphanum, betanum, invseg, edgefrac;
	long ya, yb, ly, ry, colh, invcol, dyfrac, z0, z1, uplc, vplc, uend, vend, uinc, vinc;
	unsigned char *p;
	model3dprojvert *tptr;

	if (p0->sx > p1->sx) { tptr = p0; p0 = p1; p1 = tptr; tmp = u0; u0 = u1; u1 = tmp; tmp = v0; v0 = v1; v1 = tmp; }
	if (p1->sx > p2->sx) { tptr = p1; p1 = p2; p2 = tptr; tmp = u1; u1 = u2; u2 = tmp; tmp = v1; v1 = v2; v2 = tmp; }
	if (p0->sx > p1->sx) { tptr = p0; p0 = p1; p1 = tptr; tmp = u0; u0 = u1; u1 = tmp; tmp = v0; v0 = v1; v1 = tmp; }

	totalw = p2->sx - p0->sx;
	if (totalw <= 0) return;

	x1 = (p0->sx < 0) ? 0 : p0->sx;
	x2 = (p2->sx > xdimen) ? xdimen : p2->sx;

	// Snap grid start to screen-space xstep phase to prevent horizontal shimmer during motion
	if (xstep > 1)
	{
		x1 -= (x1 % xstep);
		if (x1 < 0) x1 += xstep;
		if (x2 > xdimen - (xstep - 1)) x2 = xdimen - (xstep - 1);
	}
	if (x1 >= x2) return;

	invtotalw   = (totalw < MAXCOLRECIP) ? colrecip[totalw] : divscale24(1L, totalw);
	segleftw    = p1->sx - p0->sx;
	segrightw   = p2->sx - p1->sx;
	invsegleft  = (segleftw > 0)  ? ((segleftw  < MAXCOLRECIP) ? colrecip[segleftw]  : divscale24(1L, segleftw))  : 0L;
	invsegright = (segrightw > 0) ? ((segrightw < MAXCOLRECIP) ? colrecip[segrightw] : divscale24(1L, segrightw)) : 0L;

	iz0 = krecipintfast(p0->sz);
	iz1 = krecipintfast(p1->sz);
	iz2 = krecipintfast(p2->sz);

	// Shift UVs right by 2 bits before mulscale20 so mulscale16(..., z0) never overflows 32-bit long
	uz0 = mulscale20(u0 >> 2, iz0); vz0 = mulscale20(v0 >> 2, iz0);
	uz1 = mulscale20(u1 >> 2, iz1); vz1 = mulscale20(v1 >> 2, iz1);
	uz2 = mulscale20(u2 >> 2, iz2); vz2 = mulscale20(v2 >> 2, iz2);

	for (x = x1; x < x2; x += xstep)
	{
		secondhalf = (x >= p1->sx) || (segleftw <= 0);
		alphanum   = x - p0->sx;
		betanum    = secondhalf ? (x - p1->sx) : (x - p0->sx);
		invseg     = secondhalf ? invsegright : invsegleft;
		if (invseg == 0) continue;

		edgefrac = mulscale(alphanum, invtotalw, 0);
		ya  = p0->sy + mulscale24(p2->sy - p0->sy, edgefrac);
		iza = iz0    + mulscale24(iz2    - iz0,    edgefrac);
		uza = uz0    + mulscale24(uz2    - uz0,    edgefrac);
		vza = vz0    + mulscale24(vz2    - vz0,    edgefrac);

		edgefrac = mulscale(betanum, invseg, 0);
		if (!secondhalf)
		{
			yb  = p0->sy + mulscale24(p1->sy - p0->sy, edgefrac);
			izb = iz0    + mulscale24(iz1    - iz0,    edgefrac);
			uzb = uz0    + mulscale24(uz1    - uz0,    edgefrac);
			vzb = vz0    + mulscale24(vz1    - vz0,    edgefrac);
		}
		else
		{
			yb  = p1->sy + mulscale24(p2->sy - p1->sy, edgefrac);
			izb = iz1    + mulscale24(iz2    - iz1,    edgefrac);
			uzb = uz1    + mulscale24(uz2    - uz1,    edgefrac);
			vzb = vz1    + mulscale24(vz2    - vz1,    edgefrac);
		}

		if (ya > yb)
		{
			tmp = ya;  ya  = yb;  yb  = tmp;
			tmp = iza; iza = izb; izb = tmp;
			tmp = uza; uza = uzb; uzb = tmp;
			tmp = vza; vza = vzb; vzb = tmp;
		}

		colh = yb - ya;
		if (colh <= 0) continue;

		ly = (ya < daumost[x]) ? daumost[x] : ya;
		ry = (yb > dadmost[x]) ? dadmost[x] : yb;
		if (ly < 0) ly = 0;
		if (ry > ydimen) ry = ydimen;
		if (ly >= ry) continue;

		invcol = (colh < MAXCOLRECIP) ? colrecip[colh] : divscale24(1L, colh);

		if (ly == ya)
		{
			curiz = iza; curuz = uza; curvz = vza;
		}
		else
		{
			dyfrac = mulscale(ly - ya, invcol, 0);
			curiz  = iza + mulscale24(izb - iza, dyfrac);
			curuz  = uza + mulscale24(uzb - uza, dyfrac);
			curvz  = vza + mulscale24(vzb - vza, dyfrac);
		}

		if (ry == yb)
		{
			endiz = izb; enduz = uzb; endvz = vzb;
		}
		else
		{
			dyfrac = mulscale(ry - ya, invcol, 0);
			endiz  = iza + mulscale24(izb - iza, dyfrac);
			enduz  = uza + mulscale24(uzb - uza, dyfrac);
			endvz  = vza + mulscale24(vzb - vza, dyfrac);
		}

		// Exact 30-bit shift balance: (-2) + (-20) + 6 - 16 + 2 = -30 with 16x finer depth precision
		z0   = krecipintfast((curiz >> 6) > 1 ? (curiz >> 6) : 1);
		z1   = krecipintfast((endiz >> 6) > 1 ? (endiz >> 6) : 1);
		uplc = mulscale16(curuz, z0) << 2;
		vplc = mulscale16(curvz, z0) << 2;
		uend = mulscale16(enduz, z1) << 2;
		vend = mulscale16(endvz, z1) << 2;

		uinc = mulscale24(uend - uplc, invcol);
		vinc = mulscale24(vend - vplc, invcol);

		p = (unsigned char *)(frameoffset + ylookup[ly] + x);
		mdlshadowvline(uplc, vplc, uinc, vinc, p, (int)(ry - ly), xstep);
	}
}

static void drawmodelshadow(spritetype *tspr, model3dslot *ms, d3m_header_t *hdr,
                            long dax, long day, long dist, long *daumost, long *dadmost)
{
	int i, j, nverts, cverts, xflip, is_sloped, xstep;
	long relang, camang, angdiff, coscomb, sincomb, coscam, sincam;
	long scalexz, scaley, perspz, yprojscale, daz, dz_clamped, tprojy;
	long mxx, mxy, cam_daz, cam_dax, lx, ly, wx, wy, wz, t;
	long qx[4], qy[4], qu[4], qv[4], flat_florz;
	long ceilz, florz, lzmin, lzmax, zoff, height_above;
	long poly_cx[8], poly_cz[8], poly_u[8], poly_v[8];
	long clip_cx[8], clip_cz[8], clip_u[8], clip_v[8];
	unsigned char *palbase;
	model3dprojvert qp[8];

	if ((!ms->castshadow) || (hdr->shd_offset <= 0) || (hdr->shd_offset < (long)sizeof(d3m_header_t)))
		return;
	if ((tspr->sectnum < 0) || (dist > 32768L))
		return;
	if (!colrecipinited) initcolrecip();

	relang  = (tspr->ang - 512) & 2047;
	camang  = globalang & 2047;
	coscam  = sintable[(camang + 512) & 2047];
	sincam  = sintable[camang];
	angdiff = (relang - camang) & 2047;
	coscomb = sintable[(angdiff + 512) & 2047];
	sincomb = sintable[angdiff];

	scalexz = scale((long)tspr->xrepeat * (long)ms->scalepct * (long)hdr->scale_xz, 5L, 6400L * 7L);
	scaley  = scale((long)tspr->yrepeat * (long)ms->scalepct * (long)hdr->scale_y,  5L, 6400L * 7L);
	if (scalexz <= 0) scalexz = 1;
	if (scaley  <= 0) scaley  = 1;

	xflip = (tspr->cstat & 4) ? 1 : 0;
	mxx = (coscomb * scalexz) >> 8;
	mxy = (sincomb * scalexz) >> 8;
	if (xflip) mxx = -mxx;

	cam_daz = dmulscale14(dax, coscam,  day, sincam);
	cam_dax = dmulscale14(day, coscam, -dax, sincam);

	is_sloped  = (sector[tspr->sectnum].floorstat & 2) ? 1 : 0;
	flat_florz = sector[tspr->sectnum].floorz;
	if (is_sloped)
		getzsofslope(tspr->sectnum, globalposx + dax, globalposy + day, &ceilz, &flat_florz);

	lzmin = (ms->lminz * scaley) >> 8;
	lzmax = (ms->lmaxz * scaley) >> 8;
	zoff  = (tspr->cstat & 128) ? -((lzmin + max(lzmax, lzmin)) >> 1) : -lzmax;
	height_above = (flat_florz - (tspr->z + ((lzmax + zoff) << 4))) >> 4;
	if (height_above > 2048L) return;

	// 4 corners of the model's unscaled local XY bounding box (matches baked 64x64 shadow texture)
	qx[0] = ms->lminx; qy[0] = ms->lminy; qu[0] = 0L;        qv[0] = 0L;
	qx[1] = ms->lmaxx; qy[1] = ms->lminy; qu[1] = 63L << 16; qv[1] = 0L;
	qx[2] = ms->lmaxx; qy[2] = ms->lmaxy; qu[2] = 63L << 16; qv[2] = 63L << 16;
	qx[3] = ms->lminx; qy[3] = ms->lmaxy; qu[3] = 0L;        qv[3] = 63L << 16;

	for (i = 0; i < 4; i++)
	{
		lx = qx[i];
		ly = qy[i];
		if (xflip)
		{
			poly_cz[i] = cam_daz + dmulscale14(lx, mxx, -ly, mxy);
			poly_cx[i] = cam_dax + dmulscale14(lx, -mxy, -ly, mxx);
		}
		else
		{
			poly_cz[i] = cam_daz + dmulscale14(lx, mxx, -ly, mxy);
			poly_cx[i] = cam_dax + dmulscale14(lx, mxy,  ly, mxx);
		}
		poly_u[i] = qu[i];
		poly_v[i] = qv[i];
	}

	// Near-plane 3D clipping at cz = 16 (prevents shadow vertices behind camera from shooting up walls)
	nverts = 4;
	cverts = 0;
	for (i = 0; i < nverts; i++)
	{
		j = (i + 1) % nverts;
		if (poly_cz[i] >= 16)
		{
			clip_cx[cverts] = poly_cx[i];
			clip_cz[cverts] = poly_cz[i];
			clip_u[cverts]  = poly_u[i];
			clip_v[cverts]  = poly_v[i];
			cverts++;
		}
		if (((poly_cz[i] >= 16) && (poly_cz[j] < 16)) ||
		    ((poly_cz[i] < 16)  && (poly_cz[j] >= 16)))
		{
			t = divscale16(16 - poly_cz[i], poly_cz[j] - poly_cz[i]);
			clip_cx[cverts] = poly_cx[i] + mulscale16(poly_cx[j] - poly_cx[i], t);
			clip_cz[cverts] = 16;
			clip_u[cverts]  = poly_u[i]  + mulscale16(poly_u[j]  - poly_u[i],  t);
			clip_v[cverts]  = poly_v[i]  + mulscale16(poly_v[j]  - poly_v[i],  t);
			cverts++;
		}
	}
	if (cverts < 3) return;

	// Match exact vertical projection scale (including high-altitude ramp) from drawmodelsprite()
	daz = (tspr->z - globalposz) >> 4;
	yprojscale = mulscale16(halfxdimen, yxaspect);
	yprojscale = yprojscale - (yprojscale >> 3);
	yprojscale = yprojscale - (yprojscale >> 3);
	if (daz > 64L)
	{
		dz_clamped = daz - 64L;
		if (dz_clamped > 2048L) dz_clamped = 2048L;
		tprojy = (dz_clamped * dz_clamped) >> 14;
		if (tprojy > 256L) tprojy = 256L;
		yprojscale += mulscale13(yprojscale, tprojy);
	}

	// Project clipped floor polygon vertices using exact 64-bit scale() to avoid quantization jumps
	for (i = 0; i < cverts; i++)
	{
		if (is_sloped)
		{
			wx = dmulscale14(clip_cx[i], -sincam, clip_cz[i], coscam);
			wy = dmulscale14(clip_cx[i],  coscam, clip_cz[i], sincam);
			getzsofslope(tspr->sectnum, globalposx + wx, globalposy + wy, &ceilz, &florz);
		}
		else
		{
			florz = flat_florz;
		}

		// Flush with floor plane to avoid vertical parallax drift against model base
		wz = (florz - globalposz) >> 4;
		qp[i].sz = clip_cz[i];
		perspz = mulscale16(clip_cz[i], viewingrange);
		if (perspz < 1) perspz = 1;

		qp[i].sx = halfxdimen  + scale(clip_cx[i], halfxdimen, perspz);
		qp[i].sy = globalhoriz + scale(wz, yprojscale, perspz);

		if (qp[i].sx < -4096) qp[i].sx = -4096;
		if (qp[i].sx >  4096) qp[i].sx =  4096;
		if (qp[i].sy < -4096) qp[i].sy = -4096;
		if (qp[i].sy >  4096) qp[i].sy =  4096;
	}

	mdlshdmapptr = (unsigned long *)((char *)hdr + hdr->shd_offset);
	palbase = (unsigned char *)(palookup[tspr->pal] ? palookup[tspr->pal] : palookup[0]);
	mdlshddarkcol = (long)palbase[(31 << 8) + 0];

	// Render shadow with 3x horizontal pixelization near and 2x mid/far for maximum FPS & soft edges
	xstep = (dist < 8192L) ? 3 : 2;

	// Triangulate clipped convex shadow polygon as triangle fan
	for (i = 1; i < cverts - 1; i++)
	{
		drawmodelshadowquadtri(&qp[0], &qp[i], &qp[i + 1],
		                       clip_u[0], clip_v[0], clip_u[i], clip_v[i], clip_u[i + 1], clip_v[i + 1],
		                       daumost, dadmost, xstep);
	}
}

int drawmodelsprite(spritetype *tspr, long *daumost, long *dadmost)
{
	// Slot, LOD & frame selection
	int slot, lodidx, frameidx, vistris, nocull, transmode;
	int xflip, yflip, flipinv, doclipfc, isnice, is_sloped_sec;
	int i, t, i0, i1, i2, ccnt, k;
	short skinnum, tidx;
	// World & camera space transform (from ENGINE.C drawsprite / drawvox)
	long dax, day, daz, dist, relang, camang;
	long cosobj, sinobj, coscam, sincam;
	long scalexz, scaley, yprojscale, perspz;
	long minlz, maxlz, zoff, ceilz, florz, flat_ceilz, flat_florz;
	long lx, ly, lz, wx, wy, wz, cz, cx, cross2d;
	long u0, v0, u1, v1, u2, v2, max_sz;
	long minz, maxz, avgz;
	// Texture, lighting & fog variables
	int xsiz, ysiz, shadeidx, last_shadeidx;
	long angdiff, coscomb, sincomb, mxx, mxy, cam_dax, cam_daz;
	long invp, zscale_y, dz_clamped, tprojy;
	long vis, tri_cz;
	unsigned char *bufplc, *palookupoffs, *palbase;
	unsigned char sh;
	// Model pointers & near-plane clip scratch buffers
	model3dslot *ms;
	d3m_header_t *hdr;
	d3m_lod_header_t *lhdr;
	d3m_tri_t *tris, *tri;
	d3m_vert_t *verts;
	model3dprojvert *p0, *p1, *p2;
	model3dprojvert cproj[4];
	clipvert3d cin[3], cout[4];

	if ((!models3dinited) || (!tspr) || (!daumost) || (!dadmost)) return(0);
	if ((tspr->picnum < 0) || (tspr->picnum >= MAXTILES)) return(0);
	slot = tiletomodel[tspr->picnum];

	if (slot < 0) return(0);

	ms = &modelslot[slot];
	dax = tspr->x - globalposx;
	day = tspr->y - globalposy;
	dist = approxdist3d(dax, day);

	if ((ms->spritefallback) && (ms->loddist[D3M_MAX_LODS - 1] > 0) &&
		(dist > ms->loddist[D3M_MAX_LODS - 1])) return(0);
	hdr = acquiremodel3d(slot);
	if (!hdr) return(0);

	// Render planar translucent ground shadow using coarsest LOD before drawing the 3D model
	drawmodelshadow(tspr, ms, hdr, dax, day, dist, daumost, dadmost);

	lodidx = hdr->num_lods - 1;

	for (i = 0; i < hdr->num_lods; i++)
	{
		if (dist <= ms->loddist[i])
		{
			lodidx = i;
			break;
		}
	}

	skinnum = (hdr->skin_tilenum >= 0) ? hdr->skin_tilenum : ms->skinnum;

	if ((skinnum < 0) || (skinnum >= MAXTILES))
	{
		ms->cachelock = 1;
		return(0);
	}

	if (waloff[skinnum] == 0)
	{
		loadtile(skinnum);
		if (waloff[skinnum] == 0)
		{
			ms->cachelock = 1;
			return(0);
		}
	}

	// ---=== lowram - START
	sh = tile_shift[skinnum];
	xsiz = tilesizx[skinnum] >> sh;
	ysiz = tilesizy[skinnum] >> sh;
	// ---=== lowram - FINISH

	bufplc = (unsigned char *)waloff[skinnum];
	if ((xsiz <= 0) || (ysiz <= 0) || (!bufplc))
	{
		ms->cachelock = 1;
		return(0);
	}

	lhdr = (d3m_lod_header_t *)((char *)hdr + hdr->lod_offset[lodidx]);
	if ((lhdr->num_verts <= 0) || (lhdr->num_tris <= 0) ||
		(lhdr->num_verts > MAXMODELVERTS) || (lhdr->num_tris > MAXMODELTRIS))
	{
		ms->cachelock = 1;
		return(0);
	}

	frameidx = 0;

	if (frameidx >= hdr->num_frames) frameidx = 0;

	tris = (d3m_tri_t *)((char *)hdr + lhdr->tris_offset);
	verts = (d3m_vert_t *)((char *)hdr + lhdr->frames_offset) + (frameidx * lhdr->num_verts);
	relang = (tspr->ang - 512) & 2047;
	camang = globalang & 2047;
	cosobj = sintable[(relang + 512) & 2047];
	sinobj = sintable[relang];
	coscam = sintable[(camang + 512) & 2047];
	sincam = sintable[camang];
	scalexz = scale((long)tspr->xrepeat * (long)ms->scalepct * (long)hdr->scale_xz, 5L, 6400L * 7L);
	scaley = scale((long)tspr->yrepeat * (long)ms->scalepct * (long)hdr->scale_y, 5L, 6400L * 7L);

	if (scalexz <= 0) scalexz = 1;
	if (scaley <= 0) scaley = 1;

	// ---=== Base vertical projection scale
	// Daz is a vert diff (by height or z-axis) between spritemodel and camera
	// translated from 28.4 units of Build's Z to regular world X/Y units.
	daz = (tspr->z - globalposz) >> 4;

	yprojscale = mulscale16(halfxdimen, yxaspect);
	yprojscale = yprojscale - (yprojscale >> 3);
	yprojscale = yprojscale - (yprojscale >> 3);

	// Smoothly add the two "+ (yprojscale >> 6)" shifts only when flying above ground
	// Deadzone of 64 units prevents camera walk-bobbing from jittering the model on ground
	if (daz > 64L)
	{
		dz_clamped = daz - 64L;
		if (dz_clamped > 2048L) dz_clamped = 2048L;

		// Smooth quadratic ramp in [0..256] without overflow
		tprojy = (dz_clamped * dz_clamped) >> 14;
		if (tprojy > 256L) tprojy = 256L;

		// At tprojy = 256, adds exact equivalent of two "+ (yprojscale >> 6)" shifts (+3.15%)
		yprojscale += mulscale13(yprojscale, tprojy);
	}

	//	// Another option for an extra case...
	//	yprojscale = mulscale16(halfxdimen, yxaspect);
	//	// Compensate vertical 20% (1/1.2=0.833) excessive vertical drift
	//	yprojscale = yprojscale - (yprojscale >> 3);
	//	// Subtract itself shifted by 3 again
	//	yprojscale = yprojscale - (yprojscale >> 3);
	//	// Add itself shifted by 6 cause it's a bit too high if you fly above
	//	yprojscale = yprojscale + (yprojscale >> 6);
	//	// Add itself shifted by 6 cause it's a bit too high if you fly above again
	//	yprojscale = yprojscale + (yprojscale >> 6);
	// ---==================================

	xflip = (tspr->cstat & 4) ? 1 : 0;
	yflip = (tspr->cstat & 8) ? 1 : 0;
	flipinv = xflip ^ yflip;

	doclipfc = (ms->floorceilclip && (tspr->sectnum >= 0)) ? 1 : 0;

	// Check if sector has sloped floor or ceiling
	is_sloped_sec = 0;
	flat_ceilz = 0; flat_florz = 0;
	ceilz = 0; florz = 0;
	if (doclipfc)
	{
		is_sloped_sec = ((sector[tspr->sectnum].ceilingstat | sector[tspr->sectnum].floorstat) & 2) ? 1 : 0;
		if (!is_sloped_sec)
			getzsofslope(tspr->sectnum, globalposx + dax, globalposy + day, &flat_ceilz, &flat_florz);
	}

	// Compute Z bounds once (no need to loop over all vertices twice)
	minlz =  0x7fffffffL;
	maxlz = -0x7fffffffL;
	for (i = 0; i < lhdr->num_verts; i += 4)
	{
		lz = ((long)(verts[i].z >> 4) * scaley) >> 8;
		if (lz < minlz) minlz = lz;
		if (lz > maxlz) maxlz = lz;
	}
	if (minlz > maxlz) { minlz = 0; maxlz = 0; }
	if (tspr->cstat & 128)
		zoff = -((minlz + maxlz) >> 1);
	else
		zoff = -maxlz;

	// Pre-combine Object -> World -> Camera 2D rotation and scalexz into 2 basis vectors!
	// Original math:
	//   wx = ((lx*cosobj - ly*sinobj)>>14) + dax
	//   wy = ((lx*sinobj + ly*cosobj)>>14) + day
	//   cz = (wx*coscam + wy*sincam)>>14
	//   cx = (wy*coscam - wx*sincam)>>14
	// Combined:
	//   cz = cam_daz + (lx * cos(relang - camang) - ly * sin(relang - camang)) >> 14
	//   cx = cam_dax + (lx * sin(relang - camang) + ly * cos(relang - camang)) >> 14
	angdiff = (relang - camang) & 2047;
	coscomb = sintable[(angdiff + 512) & 2047];
	sincomb = sintable[angdiff];

	mxx = (coscomb * scalexz) >> 8;
	mxy = (sincomb * scalexz) >> 8;
	if (xflip) mxx = -mxx;

	cam_daz = dmulscale14(dax, coscam,  day, sincam);
	cam_dax = dmulscale14(day, coscam, -dax, sincam);

	// Precompute vertical Z scale factor
	zscale_y = scaley;
	if (yflip) zscale_y = -zscale_y;

	for (i = 0; i < lhdr->num_verts; i++)
	{
		lx = (long)verts[i].x;
		ly = (long)verts[i].y;

		// Single combined 2D rotation + scale (4 multiplies instead of 8!)
		if (xflip)
		{
			cz = cam_daz + dmulscale14(lx, mxx, -ly, mxy);
			cx = cam_dax + dmulscale14(lx, -mxy, -ly, mxx);
		}
		else
		{
			cz = cam_daz + dmulscale14(lx, mxx, -ly, mxy);
			cx = cam_dax + dmulscale14(lx, mxy,  ly, mxx);
		}

		lz = ((long)(verts[i].z >> 4) * zscale_y) >> 8;
		if (yflip) lz += (minlz + maxlz);
		wz = lz + zoff + daz;

		projverts[i].sz = cz;
		projverts[i].cx = cx;
		projverts[i].cy = wz;

		if (doclipfc)
		{
			if (is_sloped_sec)
			{
				if ((i & 3) == 0)
				{
					wx = dmulscale14(cx, -sincam, cz, coscam);
					wy = dmulscale14(cx,  coscam, cz, sincam);
					getzsofslope(tspr->sectnum, globalposx + wx, globalposy + wy, &ceilz, &florz);
				}
			}
			else
			{
				ceilz = flat_ceilz;
				florz = flat_florz;
			}
			projverts[i].dceil = wz - ((ceilz - globalposz) >> 4);
			projverts[i].dflor = ((florz - globalposz) >> 4) - wz;
		}
		else
		{
			projverts[i].dceil = 1024;
			projverts[i].dflor = 1024;
		}

		if (cz > 8)
		{
			perspz = mulscale16(cz, viewingrange);
			if (perspz < 1) perspz = 1;
			// Fast table reciprocal + 64-bit mulscale30 (remove 2 hardware IDIVs per vertex)
			invp = krecipintfast(perspz);
			projverts[i].sx = halfxdimen  + mulscale30(cx * halfxdimen, invp);
			projverts[i].sy = globalhoriz + mulscale30(wz * yprojscale, invp);
		}
		else
		{
			projverts[i].sx = halfxdimen;
			projverts[i].sy = globalhoriz;
		}
	}

	nocull = (!ms->backfacecull) ? 1 : 0;
	vistris = 0;
	minz = 0x7fffffffL;
	maxz = -0x7fffffffL;

	for (t = 0; t < lhdr->num_tris; t++)
	{
		i0 = tris[t].v[0];
		i1 = tris[t].v[1];
		i2 = tris[t].v[2];
		p0 = &projverts[i0];
		p1 = &projverts[i1];
		p2 = &projverts[i2];

		if ((p0->sz <= 8) && (p1->sz <= 8) && (p2->sz <= 8))
		{
			tri_avgz[t] = -1;
			continue;
		}

		if ((p0->sz > 8) && (p1->sz > 8) && (p2->sz > 8))
		{
			// Fast off-screen frustum reject before sorting
			if ((p0->sx < 0) && (p1->sx < 0) && (p2->sx < 0))                   { tri_avgz[t] = -1; continue; }
			if ((p0->sx >= xdimen) && (p1->sx >= xdimen) && (p2->sx >= xdimen)) { tri_avgz[t] = -1; continue; }
			if ((p0->sy < 0) && (p1->sy < 0) && (p2->sy < 0))                   { tri_avgz[t] = -1; continue; }
			if ((p0->sy >= ydimen) && (p1->sy >= ydimen) && (p2->sy >= ydimen)) { tri_avgz[t] = -1; continue; }
			if (!nocull)
			{
				cross2d = (p1->sx - p0->sx) * (p2->sy - p0->sy) - (p1->sy - p0->sy) * (p2->sx - p0->sx);
				if (flipinv ? (cross2d <= 0) : (cross2d >= 0))
				{
					tri_avgz[t] = -1;
					continue;
				}
			}
		}

		max_sz = p0->sz;
		if (p1->sz > max_sz) max_sz = p1->sz;
		if (p2->sz > max_sz) max_sz = p2->sz;
		avgz = p0->sz + p1->sz + p2->sz + (max_sz << 1);
		tri_avgz[t] = avgz;
		if (avgz < minz) minz = avgz;
		if (avgz > maxz) maxz = avgz;
		vistris++;
	}

	if (vistris > 0)
	{
		// O(N) single-pass bucket sort instead of Shell sort
		tidx = sortmodeltris_bucket(lhdr->num_tris, minz, maxz);

		// Compute sector visibility (supports gun flashes & fog)
		// Normalize by xdimscale (320 / xdimen) so shading is identical in 320x200,640x400,800x600 and so on...
		vis = mulscale16(globalvisibility, xdimscale);
		if ((tspr->sectnum >= 0) && (sector[tspr->sectnum].visibility != 0))
			vis = mulscale4(vis, (long)((unsigned char)(sector[tspr->sectnum].visibility + 16)));
		transmode = 0;

		if (tspr->cstat & 2) transmode = (tspr->cstat & 512) ? 2 : 1;
		palbase = (unsigned char *)(palookup[tspr->pal] ? palookup[tspr->pal] : palookup[0]);

		// Initial shade based on model distance
		shadeidx = getpalookup((long)mulscale15(dist, vis), tspr->shade);
		palookupoffs = palbase + (shadeidx << 8);
		last_shadeidx = shadeidx;

		// Patch SMC rasterizer once per model for power-of-two textures
		isnice = (((xsiz & (xsiz - 1)) == 0) && ((ysiz & (ysiz - 1)) == 0));
		if (isnice) setupmdltrivlin2(bufplc, palookupoffs, xsiz, ysiz, transmode);

		while (tidx != -1)
		{
			tri = &tris[tidx];
			p0 = &projverts[tri->v[0]];
			p1 = &projverts[tri->v[1]];
			p2 = &projverts[tri->v[2]];

			// Per-triangle lighting, gun flash & fog attenuation (fast multiply instead of / 5)
			tri_cz = (tri_avgz[tidx] * 51L) >> 8;

			if (tri_cz < 1) tri_cz = 1;

			shadeidx = getpalookup((long)mulscale11(tri_cz, vis), tspr->shade);

			if (shadeidx != last_shadeidx)
			{
				palookupoffs = palbase + (shadeidx << 8);
				if (isnice) setmdlpalookup(palookupoffs);
				last_shadeidx = shadeidx;
			}

			u0 = ((long)(short)tri->u[0] * xsiz) >> 6;
			v0 = ((long)(short)tri->v_tex[0] * ysiz) >> 6;
			u1 = ((long)(short)tri->u[1] * xsiz) >> 6;
			v1 = ((long)(short)tri->v_tex[1] * ysiz) >> 6;
			u2 = ((long)(short)tri->u[2] * xsiz) >> 6;
			v2 = ((long)(short)tri->v_tex[2] * ysiz) >> 6;

			if ((p0->sz > 8) && (p1->sz > 8) && (p2->sz > 8))
			{
				drawmodeltri(p0, p1, p2, u0, v0, u1, v1, u2, v2,
					bufplc, xsiz, ysiz, palookupoffs, transmode,
					doclipfc, daumost, dadmost, ms->maxpix);
			}
			else
			{
				cin[0].x = p0->cx; cin[0].y = p0->cy; cin[0].z = p0->sz;
				cin[0].u = u0;     cin[0].v = v0;     cin[0].dceil = p0->dceil; cin[0].dflor = p0->dflor;
				cin[1].x = p1->cx; cin[1].y = p1->cy; cin[1].z = p1->sz;
				cin[1].u = u1;     cin[1].v = v1;     cin[1].dceil = p1->dceil; cin[1].dflor = p1->dflor;
				cin[2].x = p2->cx; cin[2].y = p2->cy; cin[2].z = p2->sz;
				cin[2].u = u2;     cin[2].v = v2;     cin[2].dceil = p2->dceil; cin[2].dflor = p2->dflor;
				ccnt = clipnear3d(cin, cout);

				if (ccnt >= 3)
				{
					for (k = 0; k < ccnt; k++)
					{
						cproj[k].sz    = cout[k].z;
						cproj[k].cx    = cout[k].x;
						cproj[k].cy    = cout[k].y;
						cproj[k].dceil = cout[k].dceil;
						cproj[k].dflor = cout[k].dflor;
						perspz = mulscale16(cout[k].z, viewingrange);
						if (perspz < 1) perspz = 1;
						cproj[k].sx = halfxdimen  + scale(cout[k].x, halfxdimen, perspz);
						cproj[k].sy = globalhoriz + scale(cout[k].y, yprojscale, perspz);
					}

					for (k = 1; k < ccnt - 1; k++)
					{
						if (!nocull)
						{
							cross2d = (cproj[k].sx - cproj[0].sx) * (cproj[k + 1].sy - cproj[0].sy) -
								(cproj[k].sy - cproj[0].sy) * (cproj[k + 1].sx - cproj[0].sx);
							if (flipinv ? (cross2d <= 0) : (cross2d >= 0)) continue;
						}
						drawmodeltri(&cproj[0], &cproj[k], &cproj[k + 1],
							cout[0].u, cout[0].v, cout[k].u, cout[k].v, cout[k + 1].u, cout[k + 1].v,
							bufplc, xsiz, ysiz, palookupoffs, transmode,
							doclipfc, daumost, dadmost, ms->maxpix);
					}
				}
			}

			tidx = bucket_next[tidx];
		}
	}

	ms->cachelock = 1;
	return(1);

}







//        --------------------------****************************---------------------------
// ---============================== 3D model collision - START ===============================

//====================================================================================
// 3D MODEL VOXEL-FROST & DUAL-BAND COLLISION ARCHITECTURE (TECHNICAL SPECIFICATION)
// Written for Duke3D Integer 3D Renderer (Watcom C 11.0c / DOS/4GW, No-FPU runtime)
//====================================================================================
//
// 1. OVERVIEW & CORE INNOVATION ("VOXEL FROST" + CONTEXTUAL CAPSULE SOLVER):
//    Traditional 90s software engines (Build Engine, Quake) rely either on crude 2D
//    vertical cylinders (sprite->clipdist) or expensive mesh BSP collision, which is
//    too slow on 486/Pentium/K6 CPUs for 1600+ triangle models.
//    This subsystem provides full 3D walk-on-surfaces, crouch-under-roofs, sloped hoods,
//    smooth wall sliding, ledge drop-offs, and open-window projectile raycasting using
//    a pre-baked 64x64x64 bit-packed voxel shell ("Voxel Frost") embedded inside .D3M.
//
// 2. MODIFIED FILES & RESPONSIBILITIES:
//    * MD3DCONV.H / MD3DCONV.C (Offline / On-Load .D3M Compiler):
//      - Defines D3M_VGRID_XY = 64, D3M_VGRID_Z = 64, D3M_VGRID_WORDS = 8192 (32 KB).
//      - Adds 'long vgrid_offset' to d3m_header_t (keeping D3M_VERSION = 1).
//      - frost_stamp_tri() & bake_d3m_voxel_frost(): Recursively subdivides every LOD 0
//        triangle in float space until sub-edge length < 0.75 voxel, stamping a 4-layer
//        thick (dz = -2..+1) hollow shell ("frost") into the 64x64x64 bitmask without
//        artificial hole-sealing, preserving authentic open cabins, windows, and arches.
//      - convertmodeltod3mmem(): Builds the .D3M + 32 KB voxel table in RAM first,
//        attempts to write/overwrite the .D3M cache on disk, and falls back seamlessly
//        to the RAM buffer if running from read-only media (CD-ROM).
//
//    * MDL3D.H / MDL3D.C (Runtime Integer Physics, Broadphase & Hybrid DEF Parser):
//      - loadmodeldefs() / nextdeftoken() / registermodel3d(): Hybrid parser supporting
//        both modern quoted/named syntax (model 4444 "CAR.MD3" skin=5555 voxelcoll=1 ...)
//        and legacy positional syntax. Parses the [voxelcoll] flag before [maxpix]:
//          1 = 64x64x64 Voxel-Frost shell collision (default)
//          0 = Fast Oriented Bounding Box (OBB) without voxel grid scan
//         -1 = Fallback to standard Build 2D cylinder clipdist
//      - acquiremodel3d(): Validates existing .D3M files on disk by checking both
//        vgrid_offset > 0 and file length >= vgrid_offset + 32768 bytes, auto-rebuilding
//        legacy .D3M files on the fly; caches local AABB (lminx..lmaxz) and nsqrtasm
//        horizontal bounding radius (boundrad).
//      - checkmodel3dbroadphase(): Rejects 99% of distant entities in < 5 CPU cycles using
//        world-space bounding radius (invariant to yaw rotation & flips) and Z bounds.
//      - getzrangemodel3d(): FPS-independent Dual-Band Vertical Ground Solver for Build's
//        getzrange(), separating walkable surfaces from blocking wall columns (is_wall_col).
//      - clipmodel3d() / test_vgrid_point(): 8-Step Swept Minimum-Translation-Vector
//        (MTV) solver with FPS-independent ground curb lock and vertical Headroom Gate.
//      - hitscanmodel3d(): Adaptive Nyquist 3D raymarcher (up to 256 sub-steps in 18.14
//        fixed-point) for Build's hitscan().
//
//    * ENGINE.C (Build Engine Integration Hooks):
//      - MAXCLIPDIST increased from 1024 to 4096 so large multi-tile models (cars,
//        bridges) are never skipped across sector boundaries in clipmove().
//      - clipmove(): Calls clipmodel3d() in case 0 (face sprites) to compute the last
//        guaranteed safe point (sx, sy) and outward normal (nx, ny), removing normal
//        velocity via pure tangent projection (rem - n * dot(rem, n)) without per-frame
//        bias accumulation. Includes a post-raytrace verification pass before return so
//        wall-corner bounces cannot push the player back into a 3D model.
//      - getzrange(): Calls getzrangemodel3d() to dynamically raise *florz (walking on
//        hoods/roofs/seats) and lower *ceilz (ducking under arches/cabin roofs).
//      - pushmove(): Calls clipmodel3d() to gently depenetrate entities without violent
//        teleportation when landing or crouching.
//      - hitscan(): Calls hitscanmodel3d() for accurate bullet/projectile impacts.
//
// 3. KEY EDGE CASES SOLVED:
//    * Problem A: Player snapping onto car roof when touching vertical side doors/gaps.
//      Solution: Bit 0 is model top (ztop) and bit 63 is bottom (zbot). Solved by
//      scanning strictly within the player's foot window [search_top_bit .. search_bot_bit]
//      and rejecting any column as walkable floor if solid voxels exist above step-up
//      height in the body/head zone (is_wall_col = 1).
//    * Problem B: Player sinking through roof/hood when pressing Crouch (C).
//      Solution: Duke3D lowers eye/torso 'z' by ~20<<8 when crouching, which pushed a
//      hardcoded 'z + 32<<8' foot offset beneath the roof shell. Solved via Dual-Band
//      Ground Lock: once player torso 'z' is above ground step height (is_above_ground),
//      the floor search starts right under the chin (z + 4<<8) down to z + 44<<8,
//      keeping roof/hood support locked in both standing and crouching states.
//    * Problem C: Rockets/projectiles passing straight through models.
//      Solution: Rockets have small flordist (4<<8) compared to player flordist (32<<8).
//      Subtracting the actor step-up allowance inverted b_top > b_bot for projectiles.
//      Solved by applying step_allow only when flordist >= 14<<8.
//    * Problem D: High-speed sprint tunneling & "chess-piece" backward teleportation.
//      Solution: Replaced single-point endpoint tests and stale multi-tick contact memory
//      with an 8-step swept ray from (x0, y0) to (x1, y1) and a clamped outward
//      depenetration nudge (<= 16 units) when already touching at step 0.
//    * Problem E: Getting wedged under chassis / low gaps when sprinting into bumper.
//      Solution: Added a vertical Headroom/Clearance Gate in test_vgrid_point() that
//      measures the bit gap between overhead roof/chassis and floor/seat below; if
//      (floor_b - ceil_b) < current player height (ceildist + flordist), the column
//      acts as a solid wall, automatically shrinking when the player crouches.
//    * Problem F: Getting sucked inside the radiator/cabin when sliding crouched off
//      a bumper/hood onto the ground.
//      Solution: Never flip the voxel center-of-mass repulsion vector (sdx, sdy) against
//      incoming velocity when (sdx, sdy) is non-zero (since it already points outward
//      from the occupied voxels toward the player), and keep step_allow = 12<<8 active
//      for crouching actors (flordist >= 14<<8) so heels never snag on ledge drop-offs.
//    * Problem G: High-FPS (Pentium 4) walk-bobbing & tangent bias letting players climb
//      up side doors that block properly on slower CPUs (K6-233).
//      Solution: Anchored the ground-level curb threshold in both getzrangemodel3d()
//      and clipmodel3d() to the model's static bottom plane (zbot - 9<<8) rather than
//      the bobbing camera 'z', and removed the per-frame +(nx >> 12) push bias from
//      clipmove() tangent sliding so physics behaves identically at 30 FPS or 200 FPS.
//====================================================================================

// Sample 64x64x64 voxel-frost bitmask (out_lo = bits 0..31, out_hi = bits 32..63)
static void sample_vgrid_box64(unsigned long *vgrid, int xflip,
                               long minx, long maxx, long miny, long maxy,
                               long qx1, long qx2, long qy1, long qy2,
                               unsigned long *out_lo, unsigned long *out_hi)
{
	long gx1, gx2, gy1, gy2, spanx, spany, x, y, sx, idx;
	unsigned long mlo, mhi;

	spanx = maxx - minx; if (spanx <= 0) spanx = 1;
	spany = maxy - miny; if (spany <= 0) spany = 1;

	gx1 = scale(qx1 - minx, D3M_VGRID_XY, spanx);
	gx2 = scale(qx2 - minx, D3M_VGRID_XY, spanx);
	gy1 = scale(qy1 - miny, D3M_VGRID_XY, spany);
	gy2 = scale(qy2 - miny, D3M_VGRID_XY, spany);

	if (gx1 < 0) gx1 = 0; if (gx2 >= D3M_VGRID_XY) gx2 = D3M_VGRID_XY - 1;
	if (gy1 < 0) gy1 = 0; if (gy2 >= D3M_VGRID_XY) gy2 = D3M_VGRID_XY - 1;

	mlo = 0;
	mhi = 0;
	for (y = gy1; y <= gy2; y++)
	{
		for (x = gx1; x <= gx2; x++)
		{
			sx = xflip ? (D3M_VGRID_XY - 1 - x) : x;
			idx = ((y << 6) + sx) << 1;
			mlo |= vgrid[idx];
			mhi |= vgrid[idx + 1];
		}
	}
	*out_lo = mlo;
	*out_hi = mhi;
}

// Ultra-fast world-space broadphase reject before rotating into model's local space.
// Accounts for model scale, rotation (via horizontal bounding radius), flips, and Z height.
// Returns slot >= 0 if inside broadphase & 3D collision is enabled (voxelcoll >= 0), else -1.
static int checkmodel3dbroadphase(spritetype *spr, long x, long y, long z, long margin_xy, long margin_z)
{
	int slot;
	long scalexz, scaley, max_r, lzmin, lzmax, zoff, ztop, zbot;
	model3dslot *ms;
	d3m_header_t *hdr;

	if ((!models3dinited) || (!spr)) return(-1);
	if ((spr->picnum < 0) || (spr->picnum >= MAXTILES)) return(-1);
	slot = tiletomodel[spr->picnum];
	if (slot < 0) return(-1);

	ms = &modelslot[slot];
	if (ms->voxelcoll < 0) return(-1); // 3D collision disabled for this model in MODELS.DEF

	hdr = acquiremodel3d(slot);
	if (!hdr) return(-1);

	scalexz = scale((long)spr->xrepeat * (long)ms->scalepct * (long)hdr->scale_xz, 5L, 6400L * 7L);
	if (scalexz <= 0) scalexz = 1;

	// Horizontal bounding radius covers any arbitrary yaw angle and X/Y flip
	max_r = ((ms->boundrad * scalexz) >> 8) + margin_xy;
	if ((klabs(x - spr->x) > max_r) || (klabs(y - spr->y) > max_r))
		return(-1);

	// Vertical Z bounds check (with Y-flip and center-pivot cstat&128 support)
	scaley = scale((long)spr->yrepeat * (long)ms->scalepct * (long)hdr->scale_y, 5L, 6400L * 7L);
	if (scaley <= 0) scaley = 1;
	lzmin = (ms->lminz * scaley) >> 8;
	lzmax = (ms->lmaxz * scaley) >> 8;
	zoff  = (spr->cstat & 128) ? -((lzmin + lzmax) >> 1) : -lzmax;
	ztop  = spr->z + lzmin + zoff;
	zbot  = spr->z + lzmax + zoff;

	if ((z < ztop - margin_z) || (z > zbot + margin_z))
		return(-1);

	return(slot);
}

// Compute scaled local bounding box and world Z top/bottom for a sprite's 3D model
int getmodel3dbounds(spritetype *spr, long *minx, long *maxx, long *miny, long *maxy, long *ztop, long *zbot)
{
	int slot;
	long scalexz, scaley, lzmin, lzmax, zoff, tmp;
	model3dslot *ms;
	d3m_header_t *hdr;


	if ((!models3dinited) || (!spr)) return(0);
	if ((spr->picnum < 0) || (spr->picnum >= MAXTILES)) return(0);
	slot = tiletomodel[spr->picnum];
	if (slot < 0) return(0);

	ms = &modelslot[slot];
	hdr = acquiremodel3d(slot);
	if (!hdr) return(0);

	scalexz = scale((long)spr->xrepeat * (long)ms->scalepct * (long)hdr->scale_xz, 5L, 6400L * 7L);
	scaley  = scale((long)spr->yrepeat * (long)ms->scalepct * (long)hdr->scale_y,  5L, 6400L * 7L);
	if (scalexz <= 0) scalexz = 1;
	if (scaley  <= 0) scaley  = 1;

	*minx = (ms->lminx * scalexz) >> 8;
	*maxx = (ms->lmaxx * scalexz) >> 8;
	*miny = (ms->lminy * scalexz) >> 8;
	*maxy = (ms->lmaxy * scalexz) >> 8;

	if (spr->cstat & 4) // X-flip
	{
		tmp = -(*maxx);
		*maxx = -(*minx);
		*minx = tmp;
	}

	lzmin = (ms->lminz * scaley) >> 8;
	lzmax = (ms->lmaxz * scaley) >> 8;
	if (spr->cstat & 128)
		zoff = -((lzmin + lzmax) >> 1);
	else
		zoff = -lzmax;

	*ztop = spr->z + lzmin + zoff;
	*zbot = spr->z + lzmax + zoff;
	return(1);
}

// Dual-Band Vertical Ground Solver for getzrange:
// Band 1 (Approach from ground): enforces strict 10<<8 step-up limit and rejects wall columns (is_wall_col)
// so sprinting against side doors/fenders never vaults the player onto the roof.
// Band 2 (Already on/above model): locks onto surface from z+4<<8 down to z+44<<8 so crouching NEVER sinks.
int getzrangemodel3d(spritetype *spr, long x, long y, long z, long walldist,
                     long *out_ceilz, long *out_florz)
{
	int slot, b, xflip, search_top_bit, search_bot_bit, chest_bit, found_b, is_above_ground;
	int is_wall_col, wall_top_b;
	long minx, maxx, miny, maxy, ztop, zbot, spanz, spanx, spany, foot_rad;
	long dx, dy, relang, cosobj, sinobj, lx, ly;
        long gx1, gx2, gy1, gy2, gx, gy, sx, idx, support_cols;
	long highest_floor_z, lowest_ceil_z, surf_z;
	unsigned long *vgrid, mlo, mhi, bit;
	d3m_header_t *hdr;

	// Fast world-space broadphase reject (exits in < 5 cycles if player is not near model)
	slot = checkmodel3dbroadphase(spr, x, y, z, walldist + 48, 48 << 8);
	if (slot < 0) return(0);

	if (!getmodel3dbounds(spr, &minx, &maxx, &miny, &maxy, &ztop, &zbot))
		return(0);

	dx = x - spr->x;
	dy = y - spr->y;
	relang = (spr->ang - 512) & 2047;
	cosobj = sintable[(relang + 512) & 2047];
	sinobj = sintable[relang];

	lx = dmulscale14(dx,  cosobj, dy, sinobj);
	ly = dmulscale14(dy,  cosobj, -dx, sinobj);

	foot_rad = walldist >> 1;
	if (foot_rad < 40) foot_rad = 40;

	if ((lx < minx - foot_rad) || (lx > maxx + foot_rad) ||
	    (ly < miny - foot_rad) || (ly > maxy + foot_rad))
		return(0);

	// Mode 0 in MODELS.DEF: fast OBB floor/ceiling without 64x64x64 voxel grid scan
	if (modelslot[slot].voxelcoll == 0)
	{
		*out_ceilz = (z > zbot) ? zbot : 0x80000000L;
		*out_florz = (z + (32 << 8) <= ztop + (12 << 8)) ? ztop : 0x7fffffffL;
		return((*out_florz != 0x7fffffffL) || (*out_ceilz != 0x80000000L));
	}

	hdr = acquiremodel3d(slot);
	if ((!hdr) || (hdr->vgrid_offset <= 0)) return(0);
	vgrid = (unsigned long *)((char *)hdr + hdr->vgrid_offset);

	spanx = maxx - minx; if (spanx <= 0) spanx = 1;
	spany = maxy - miny; if (spany <= 0) spany = 1;
	spanz = zbot - ztop; if (spanz <= 0) spanz = 1;

	gx1 = scale((lx - foot_rad) - minx, D3M_VGRID_XY, spanx);
	gx2 = scale((lx + foot_rad) - minx, D3M_VGRID_XY, spanx);
	gy1 = scale((ly - foot_rad) - miny, D3M_VGRID_XY, spany);
	gy2 = scale((ly + foot_rad) - miny, D3M_VGRID_XY, spany);

	if (gx1 < 0) gx1 = 0; if (gx2 >= D3M_VGRID_XY) gx2 = D3M_VGRID_XY - 1;
	if (gy1 < 0) gy1 = 0; if (gy2 >= D3M_VGRID_XY) gy2 = D3M_VGRID_XY - 1;

	// Check if player has already jumped onto the upper model (torso z is above ground step threshold)
	// Require higher step-up clearance (44<<8 above bottom) so side curves/fenders can't be climbed on sprint
	is_above_ground = (z < zbot - (44 << 8)) ? 1 : 0;
	if (is_above_ground)
	{
		// Band 2 (On hood/roof): start right below chin/chest (z + 4<<8) so crouching never sinks
		search_top_bit = scale((z + (4 << 8)) - ztop, D3M_VGRID_Z, spanz);
	}
	else
	{
		// Band 1 (Approaching from ground): strict 6<<8 step-up limit (feet = z + 32<<8)
		search_top_bit = scale((z + (26 << 8)) - ztop, D3M_VGRID_Z, spanz);
	}
	search_bot_bit = scale((z + (44 << 8)) - ztop, D3M_VGRID_Z, spanz);
	chest_bit      = scale(z - ztop, D3M_VGRID_Z, spanz);

	if (search_top_bit < 0) search_top_bit = 0;
	if (search_bot_bit >= D3M_VGRID_Z) search_bot_bit = D3M_VGRID_Z - 1;
	if (chest_bit >= D3M_VGRID_Z) chest_bit = D3M_VGRID_Z - 1;

	xflip = (spr->cstat & 4) ? 1 : 0;
	highest_floor_z = 0x7fffffffL;
	lowest_ceil_z   = 0x7fffffffL;

	for (gy = gy1; gy <= gy2; gy++)
	{
		for (gx = gx1; gx <= gx2; gx++)
		{
			sx = xflip ? (D3M_VGRID_XY - 1 - gx) : gx;
			idx = ((gy << 6) + sx) << 1;
			mlo = vgrid[idx];
			mhi = vgrid[idx + 1];
			if ((mlo | mhi) == 0) continue;

			// 1. Check if this column has a solid wall/door/cabin above step-up height (blocking body/head)
			is_wall_col = 0;
			if (search_top_bit > 0)
			{
				wall_top_b = scale((z - (24 << 8)) - ztop, D3M_VGRID_Z, spanz);
				if (wall_top_b < 0) wall_top_b = 0;
				for (b = search_top_bit - 1; b >= wall_top_b; b--)
				{
					bit = (b < 32) ? (mlo & (1UL << b)) : (mhi & (1UL << (b - 32)));
					if (bit)
					{
						is_wall_col = 1;
						break;
					}
				}
			}

			// 2. Find highest walkable floor ONLY if column is open air above step-up height
			if ((!is_wall_col) && (search_top_bit <= search_bot_bit))
			{
				found_b = -1;
				for (b = search_top_bit; b <= search_bot_bit; b++)
				{
					bit = (b < 32) ? (mlo & (1UL << b)) : (mhi & (1UL << (b - 32)));
					if (bit)
					{
						found_b = b;
						break;
					}
				}
				if (found_b >= 0)
				{
					surf_z = ztop + scale(found_b, spanz, D3M_VGRID_Z);
					if (surf_z < highest_floor_z)
						highest_floor_z = surf_z;
					support_cols++;
				}
			}

			// 3. Find lowest overhead ceiling strictly above player's chest (z)
			if (chest_bit >= 0)
			{
				for (b = chest_bit; b >= 0; b--)
				{
					bit = (b < 32) ? (mlo & (1UL << b)) : (mhi & (1UL << (b - 32)));
					if (bit)
					{
						surf_z = ztop + scale(b + 1, spanz, D3M_VGRID_Z);
						if (surf_z < lowest_ceil_z)
							lowest_ceil_z = surf_z;
						break;
					}
				}
			}
		}
	}

	//	// Ignore tiny 1-voxel gaps/cracks in doors when approaching from ground (require >= 3 solid support columns)
	//if ((!is_above_ground) && (support_cols < 3))
	//	highest_floor_z = 0x7fffffffL;

	*out_ceilz = (lowest_ceil_z != 0x7fffffffL) ? lowest_ceil_z : 0x80000000L;
	*out_florz = highest_floor_z;

	return((*out_florz != 0x7fffffffL) || (*out_ceilz != 0x80000000L));
}

// Short-term contact normal memory (prevents high-speed tunneling through 3D models)
static short mdl_contact_spr   = -1;
static long  mdl_contact_clock = -1000L;
static long  mdl_contact_nx    = 0L;
static long  mdl_contact_ny    = 0L;

// Helper: test a single point (lx, ly) against the 64x64x64 voxel-frost hull
// Includes body overlap check AND vertical headroom/clearance gate (blocks squeezing under chassis)
static int test_vgrid_point(unsigned long *vgrid, int xflip,
                            long minx, long maxx, long miny, long maxy,
                            long lx, long ly, long walldist,
                            unsigned long body_lo, unsigned long body_hi,
                            int z_mid_bit, int req_bits,
                            long *out_sdx, long *out_sdy, long *out_pen)
{
	long spanx, spany, gx1, gx2, gy1, gy2, gx, gy, sx, idx;
	long cell_cx, cell_cy, vdx, vdy, max_pen, pen, sdx, sdy;
	unsigned long col_lo, col_hi, mlo, mhi;
	int b, ceil_b, floor_b, hit, block_vol;

	if ((lx <= minx - walldist) || (lx >= maxx + walldist) ||
	    (ly <= miny - walldist) || (ly >= maxy + walldist))
		return(0);

	spanx = maxx - minx; if (spanx <= 0) spanx = 1;
	spany = maxy - miny; if (spany <= 0) spany = 1;

	gx1 = scale((lx - walldist) - minx, D3M_VGRID_XY, spanx);
	gx2 = scale((lx + walldist) - minx, D3M_VGRID_XY, spanx);
	gy1 = scale((ly - walldist) - miny, D3M_VGRID_XY, spany);
	gy2 = scale((ly + walldist) - miny, D3M_VGRID_XY, spany);

	if (gx1 < 0) gx1 = 0; if (gx2 >= D3M_VGRID_XY) gx2 = D3M_VGRID_XY - 1;
	if (gy1 < 0) gy1 = 0; if (gy2 >= D3M_VGRID_XY) gy2 = D3M_VGRID_XY - 1;

	block_vol = 0;
	sdx = 0;
	sdy = 0;
	max_pen = 0;

	for (gy = gy1; gy <= gy2; gy++)
	{
		cell_cy = miny + scale((gy << 1) + 1, spany, D3M_VGRID_XY << 1);
		vdy = ly - cell_cy;
		if (klabs(vdy) >= walldist) continue;

		for (gx = gx1; gx <= gx2; gx++)
		{
			sx = xflip ? (D3M_VGRID_XY - 1 - gx) : gx;
			idx = ((gy << 6) + sx) << 1;
			col_lo = vgrid[idx];
			col_hi = vgrid[idx + 1];
			if ((col_lo | col_hi) == 0) continue;

			mlo = col_lo & body_lo;
			mhi = col_hi & body_hi;
			hit = (mlo | mhi) ? 1 : 0;

			// Headroom / Clearance Gate: if there is a low roof/chassis overhead and the vertical gap
			// to the floor/seat below is smaller than player's current height, block entry like a solid wall!
			if (!hit && (req_bits > 0))
			{
				ceil_b = -1;
				for (b = z_mid_bit; b >= 0; b--)
				{
					if ((b < 32) ? (col_lo & (1UL << b)) : (col_hi & (1UL << (b - 32))))
					{
						ceil_b = b;
						break;
					}
				}
				if (ceil_b >= 0)
				{
					floor_b = D3M_VGRID_Z;
					for (b = z_mid_bit; b < D3M_VGRID_Z; b++)
					{
						if ((b < 32) ? (col_lo & (1UL << b)) : (col_hi & (1UL << (b - 32))))
						{
							floor_b = b;
							break;
						}
					}
					if ((floor_b - ceil_b) < req_bits)
						hit = 1;
				}
			}

			if (hit)
			{
				cell_cx = minx + scale((gx << 1) + 1, spanx, D3M_VGRID_XY << 1);
				vdx = lx - cell_cx;
				if (klabs(vdx) >= walldist) continue;

				pen = walldist - ((klabs(vdx) > klabs(vdy)) ? klabs(vdx) : klabs(vdy));
				if (pen > max_pen) max_pen = pen;

				sdx += vdx;
				sdy += vdy;
				block_vol++;
			}
		}
	}

	if (block_vol == 0) return(0);
	if (out_sdx) *out_sdx = sdx;
	if (out_sdy) *out_sdy = sdy;
	if (out_pen) *out_pen = max_pen;
	return(1);
}

// Minimum-Translation-Vector (MTV) Swept Solver with FPS-Independent Ground Lock & Headroom Gate
int clipmodel3d(spritetype *spr, long x0, long y0, long x1, long y1, long z,
                long walldist, long ceildist, long flordist,
                long *safe_x, long *safe_y, long *out_nx, long *out_ny)
{
	int slot, b, b_top, b_bot, xflip, step;
	int first_hit_step, req_bits, z_mid_bit, prev_step;
	long minx, maxx, miny, maxy, ztop, zbot, spanz, step_reach, bot_limit_z;
	long relang, cosobj, sinobj, lx0, ly0, lx1, ly1, ldx, ldy, lpx, lpy;
	long sdx, sdy, max_pen, lnx, lny, nlen, wnx, wny, nudge, eminx, eminy;
        long pen_l, pen_r, pen_f, pen_b, min_pen, tx, ty, tlx, tly, emaxx, emaxy;
	unsigned long *vgrid, body_lo, body_hi;
	d3m_header_t *hdr;

	eminx = minx - walldist, emaxx = maxx + walldist;
	eminy = miny - walldist, emaxy = maxy + walldist;

	// Fast world-space broadphase reject (accounts for step vector, scale, rotation & height)
	step_reach = klabs(x1 - x0) + klabs(y1 - y0) + walldist + 32;
	slot = checkmodel3dbroadphase(spr, x0, y0, z, step_reach, (ceildist + flordist) + (16 << 8));
	if (slot < 0) return(0);

	if (!getmodel3dbounds(spr, &minx, &maxx, &miny, &maxy, &ztop, &zbot))
		return(0);

	if ((z - ceildist >= zbot) || (z + flordist <= ztop))
		return(0);

	relang = (spr->ang - 512) & 2047;
	cosobj = sintable[(relang + 512) & 2047];
	sinobj = sintable[relang];

	lx0 = dmulscale14(x0 - spr->x, cosobj,  y0 - spr->y, sinobj);
	ly0 = dmulscale14(y0 - spr->y, cosobj, -(x0 - spr->x), sinobj);
	lx1 = dmulscale14(x1 - spr->x, cosobj,  y1 - spr->y, sinobj);
	ly1 = dmulscale14(y1 - spr->y, cosobj, -(x1 - spr->x), sinobj);

	if (((lx0 <= minx - walldist) && (lx1 <= minx - walldist)) ||
	    ((lx0 >= maxx + walldist) && (lx1 >= maxx + walldist)) ||
	    ((ly0 <= miny - walldist) && (ly1 <= miny - walldist)) ||
	    ((ly0 >= maxy + walldist) && (ly1 >= maxy + walldist)))
		return(0);

	// Mode 0 in MODELS.DEF: fast OBB collision without 64x64x64 voxel grid scan
	if (modelslot[slot].voxelcoll == 0)
	{
		if ((lx1 <= eminx) || (lx1 >= emaxx) || (ly1 <= eminy) || (ly1 >= emaxy))
			return(0);

		pen_l = lx1 - eminx; pen_r = emaxx - lx1;
		pen_f = ly1 - eminy; pen_b = emaxy - ly1;
		min_pen = pen_l; lnx = -16384L; lny = 0L;
		if (pen_r < min_pen) { min_pen = pen_r; lnx =  16384L; lny = 0L; }
		if (pen_f < min_pen) { min_pen = pen_f; lnx = 0L; lny = -16384L; }
		if (pen_b < min_pen) { min_pen = pen_b; lnx = 0L; lny =  16384L; }

		wnx = dmulscale14(lnx, cosobj, -lny, sinobj);
		wny = dmulscale14(lnx, sinobj,  lny, cosobj);
		if (safe_x) *safe_x = x1 + mulscale14(wnx, min_pen + 2);
		if (safe_y) *safe_y = y1 + mulscale14(wny, min_pen + 2);
		if (out_nx) *out_nx = wnx;
		if (out_ny) *out_ny = wny;
		return(1);
	}

	hdr = acquiremodel3d(slot);
	if ((!hdr) || (hdr->vgrid_offset <= 0)) return(0);
	vgrid = (unsigned long *)((char *)hdr + hdr->vgrid_offset);

	spanz = zbot - ztop;
	if (spanz <= 0) spanz = 1;

	// FPS-independent bottom collision bound:
	// When approaching on ground (z >= zbot - 34<<8), lock bottom wall threshold strictly to zbot - 9<<8
	// so walk-bobbing at high FPS (Pentium 4) never lets the player climb over doors/bumpers!
	if (flordist < (14 << 8))
	{
		bot_limit_z = z + flordist; // Rockets/projectiles: exact bottom
	}
	else if (z >= zbot - (34 << 8))
	{
		bot_limit_z = zbot - (9 << 8); // On ground: fixed 9-unit curb height immune to camera bobbing
	}
	else
	{
		bot_limit_z = z + flordist - (12 << 8); // Already on hood/roof: allow smooth step-up/down
	}

	b_top = scale((z - ceildist) - ztop, D3M_VGRID_Z, spanz);
	b_bot = scale(bot_limit_z - ztop, D3M_VGRID_Z, spanz);
	if (b_top < 0) b_top = 0;
	if (b_bot >= D3M_VGRID_Z) b_bot = D3M_VGRID_Z - 1;
	if (b_top > b_bot) return(0);

	body_lo = 0;
	body_hi = 0;
	for (b = b_top; b <= b_bot; b++)
	{
		if (b < 32) body_lo |= (1UL << b);
		else        body_hi |= (1UL << (b - 32));
	}

	// Required vertical clearance in voxel layers (0 for rockets/projectiles)
	if (flordist >= (14 << 8))
		req_bits = scale((ceildist + flordist) - (4 << 8), D3M_VGRID_Z, spanz);
	else
		req_bits = 0;

	z_mid_bit = scale(z - ztop, D3M_VGRID_Z, spanz);
	if (z_mid_bit < 0) z_mid_bit = 0;
	if (z_mid_bit >= D3M_VGRID_Z) z_mid_bit = D3M_VGRID_Z - 1;

	xflip = (spr->cstat & 4) ? 1 : 0;
	ldx = lx1 - lx0;
	ldy = ly1 - ly0;
	first_hit_step = -1;
	for (step = 0; step <= 16; step++)
	{
		lpx = lx0 + ((ldx * step) >> 4);
		lpy = ly0 + ((ldy * step) >> 4);
		if (test_vgrid_point(vgrid, xflip, minx, maxx, miny, maxy,
		                     lpx, lpy, walldist, body_lo, body_hi,
		                     z_mid_bit, req_bits, &sdx, &sdy, &max_pen))
		{
			first_hit_step = step;
			break;
		}
	}
	if (first_hit_step < 0) return(0);

	if ((sdx == 0) && (sdy == 0))
	{
		sdx = -ldx;
		sdy = -ldy;
	}
	nlen = nsqrtasm((sdx >> 2) * (sdx >> 2) + (sdy >> 2) * (sdy >> 2)) << 2;
	if (nlen <= 0) { lnx = 16384L; lny = 0L; }
	else
	{
		lnx = scale(sdx, 16384L, nlen);
		lny = scale(sdy, 16384L, nlen);
	}
	wnx = dmulscale14(lnx, cosobj, -lny, sinobj);
	wny = dmulscale14(lnx, sinobj,  lny, cosobj);

	if (first_hit_step > 0)
	{
		prev_step = first_hit_step - 1;
		if (safe_x) *safe_x = x0 + (((x1 - x0) * prev_step) >> 4);
		if (safe_y) *safe_y = y0 + (((y1 - y0) * prev_step) >> 4);
	}
	else
	{
		// Already touching at step 0: iteratively push outward along normal until completely clear
		tx = x0, ty = y0, tlx, tly;
		for (nudge = 4; nudge <= walldist; nudge += 4)
		{
			tx  = x0 + mulscale14(wnx, nudge);
			ty  = y0 + mulscale14(wny, nudge);
			tlx = dmulscale14(tx - spr->x, cosobj,  ty - spr->y, sinobj);
			tly = dmulscale14(ty - spr->y, cosobj, -(tx - spr->x), sinobj);
			if (!test_vgrid_point(vgrid, xflip, minx, maxx, miny, maxy,
			                      tlx, tly, walldist, body_lo, body_hi,
			                      z_mid_bit, req_bits, NULL, NULL, NULL))
			{
				// Add +4 units buffer so continuous pressing never re-penetrates
				tx += mulscale14(wnx, 4L);
				ty += mulscale14(wny, 4L);
				break;
			}
		}
		if (safe_x) *safe_x = tx;
		if (safe_y) *safe_y = ty;
	}
	if (out_nx) *out_nx = wnx;
	if (out_ny) *out_ny = wny;
	return(1);
}

// 64x64x64 Voxel-Frost Raycast for hitscan (uses Build 18.14 unit ray direction vx, vy, vz)
int hitscanmodel3d(spritetype *spr, long xs, long ys, long zs, long vx, long vy, long vz,
                   long *intx, long *inty, long *intz)
{
	int slot, step, max_steps, xflip;
	d3m_header_t *hdr;
	long minx, maxx, miny, maxy, ztop, zbot, spanx, spany, spanz;
	long dx, dy, relang, cosobj, sinobj, lxs, lys, lvx, lvy;
	long tmin, tmax, t1, t2, tmp, tcur, tstep, px, py, pz, gx, gy, gz, idx;
	long ray_dx, ray_dy, ray_dz, vox_steps;
	unsigned long *vgrid, bit;

	if (!getmodel3dbounds(spr, &minx, &maxx, &miny, &maxy, &ztop, &zbot))
		return(0);

	slot = tiletomodel[spr->picnum];
	hdr = acquiremodel3d(slot);
	if ((!hdr) || (hdr->vgrid_offset <= 0)) return(0);
	vgrid = (unsigned long *)((char *)hdr + hdr->vgrid_offset);

	dx = xs - spr->x;
	dy = ys - spr->y;
	relang = (spr->ang - 512) & 2047;
	cosobj = sintable[(relang + 512) & 2047];
	sinobj = sintable[relang];

	lxs = dmulscale14(dx, cosobj, dy, sinobj);
	lys = dmulscale14(dy, cosobj, -dx, sinobj);
	lvx = dmulscale14(vx, cosobj, vy, sinobj);
	lvy = dmulscale14(vy, cosobj, -vx, sinobj);

	tmin = 0L;
	tmax = 0x7fffffffL;

	if (lvx == 0)
	{
		if ((lxs < minx) || (lxs > maxx)) return(0);
	}
	else
	{
		t1 = divscale14(minx - lxs, lvx);
		t2 = divscale14(maxx - lxs, lvx);
		if (t1 > t2) { tmp = t1; t1 = t2; t2 = tmp; }
		if (t1 > tmin) tmin = t1;
		if (t2 < tmax) tmax = t2;
		if (tmin > tmax) return(0);
	}

	if (lvy == 0)
	{
		if ((lys < miny) || (lys > maxy)) return(0);
	}
	else
	{
		t1 = divscale14(miny - lys, lvy);
		t2 = divscale14(maxy - lys, lvy);
		if (t1 > t2) { tmp = t1; t1 = t2; t2 = tmp; }
		if (t1 > tmin) tmin = t1;
		if (t2 < tmax) tmax = t2;
		if (tmin > tmax) return(0);
	}

	if (vz == 0)
	{
		if ((zs < ztop) || (zs > zbot)) return(0);
	}
	else
	{
		t1 = divscale14(ztop - zs, vz);
		t2 = divscale14(zbot - zs, vz);
		if (t1 > t2) { tmp = t1; t1 = t2; t2 = tmp; }
		if (t1 > tmin) tmin = t1;
		if (t2 < tmax) tmax = t2;
		if (tmin > tmax) return(0);
	}

	if (tmax <= 0) return(0);
	if (tmin < 0) tmin = 0;

	spanx = maxx - minx; if (spanx <= 0) spanx = 1;
	spany = maxy - miny; if (spany <= 0) spany = 1;
	spanz = zbot - ztop; if (spanz <= 0) spanz = 1;
	xflip = (spr->cstat & 4) ? 1 : 0;

	// Compute adaptive step count so we never skip a single 64x64x64 voxel cell (2x Nyquist sampling)
	ray_dx = klabs(mulscale14(lvx, tmax - tmin));
	ray_dy = klabs(mulscale14(lvy, tmax - tmin));
	ray_dz = klabs(mulscale14(vz,  tmax - tmin));

	vox_steps = scale(ray_dx, D3M_VGRID_XY * 2, spanx) +
	            scale(ray_dy, D3M_VGRID_XY * 2, spany) +
	            scale(ray_dz, D3M_VGRID_Z  * 2, spanz);

	max_steps = (int)vox_steps;
	if (max_steps < 32)  max_steps = 32;
	if (max_steps > 256) max_steps = 256;

	tstep = (tmax - tmin) / max_steps;
	if (tstep < 1) tstep = 1;
	tcur = tmin;

	for (step = 0; step <= max_steps && tcur <= tmax; step++, tcur += tstep)
	{
		px = lxs + mulscale14(lvx, tcur);
		py = lys + mulscale14(lvy, tcur);
		pz = zs  + mulscale14(vz,  tcur);

		gx = scale(px - minx, D3M_VGRID_XY, spanx);
		gy = scale(py - miny, D3M_VGRID_XY, spany);
		gz = scale(pz - ztop, D3M_VGRID_Z,  spanz);

		if ((gx >= 0) && (gx < D3M_VGRID_XY) && (gy >= 0) && (gy < D3M_VGRID_XY) && (gz >= 0) && (gz < D3M_VGRID_Z))
		{
			if (xflip) gx = D3M_VGRID_XY - 1 - gx;
			idx = ((gy << 6) + gx) << 1;
			bit = (gz < 32) ? (vgrid[idx] & (1UL << gz)) : (vgrid[idx + 1] & (1UL << (gz - 32)));
			if (bit)
			{
				*intx = xs + mulscale14(vx, tcur);
				*inty = ys + mulscale14(vy, tcur);
				*intz = pz;
				return(1);
			}
		}
	}

	return(0);
}

// ---============================== 3D model collision - FINISH ==============================
//        --------------------------****************************---------------------------



