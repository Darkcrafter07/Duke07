//==============================================================================
// MD3DCONV.C - Built-in Bidirectional 3D Model Converter (.MD3 / .OBJ <-> .D3M)
// Written in Ken Silverman's ENGINE.C style for Watcom C 11.0c (DOS/4GW).
// by Darkcrafter07, darkcrafter774@gmail.com
//==============================================================================
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <math.h>
#include <dos.h>
#include <direct.h>
#include "build.h"
#include "md3dconv.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

// External Build Engine GRP directory tables (from CACHE1D.C)
extern long numgroupfiles;
extern long gnumfiles[];
extern long groupfil[];
extern char *gfilelist[];

#define MD3IDENT      0x33504449L   // "IDP3"
#define MD3VERSION    15
#define MD3XYZSCALE   (1.0f / 64.0f)
#define MAXBATCHFILES 2048

#pragma pack(push, 1)
typedef struct
{
	long ident;
	long version;
	char name[64];
	long flags;
	long numframes;
	long numtags;
	long numsurfaces;
	long numskins;
	long ofsframes;
	long ofstags;
	long ofssurfaces;
	long ofseof;
} md3header;

typedef struct
{
	float bounds[2][3];
	float localorigin[3];
	float radius;
	char name[16];
} md3frame;

typedef struct
{
	long ident;
	char name[64];
	long flags;
	long numframes;
	long numshaders;
	long numverts;
	long numtriangles;
	long ofstriangles;
	long ofsshaders;
	long ofsst;
	long ofsxyznormal;
	long ofsend;
} md3surface;

typedef struct
{
	long indexes[3];
} md3triangle;

typedef struct
{
	float st[2];
} md3texcoord;

typedef struct
{
	short coord[3];
	unsigned char normal[2];
} md3vertex;
#pragma pack(pop)

typedef struct
{
	float x, y, z;
	float nx, ny, nz;
} srcvert;

typedef struct
{
	int v[3];
	float u[3];
	float vt[3];
} srctri;

typedef struct
{
	int numverts;
	int numtris;
	int numframes;
	int skinw;
	int skinh;
	srcvert *frames;
	srctri *tris;
} srcmesh;

static void freesrcmesh(srcmesh *m)
{
	if (!m) return;
	if (m->frames) free(m->frames);
	if (m->tris) free(m->tris);
	memset(m, 0, sizeof(*m));
}

static int hasextci(char *path, char *ext)
{
	char *dot;

	dot = strrchr(path, '.');
	if (!dot) return(0);
	while (*dot && *ext)
	{
		if (tolower((unsigned char)*dot) != tolower((unsigned char)*ext))
			return(0);
		dot++;
		ext++;
	}
	return((*dot == 0) && (*ext == 0));
}

static void getbasenamenoext(char *src, char *dst, int maxlen)
{
	int len;
	char *slash1, *slash2, *base, *dot;

	slash1 = strrchr(src, '\\');
	slash2 = strrchr(src, '/');
	base = src;
	if (slash1 && (slash1 + 1 > base)) base = slash1 + 1;
	if (slash2 && (slash2 + 1 > base)) base = slash2 + 1;

	strncpy(dst, base, maxlen - 1);
	dst[maxlen - 1] = 0;

	dot = strrchr(dst, '.');
	if (dot) *dot = 0;

	len = (int)strlen(dst);
	while (len > 0)
	{
		dst[len - 1] = (char)toupper((unsigned char)dst[len - 1]);
		len--;
	}
}

static void decodemd3normal(unsigned char lat, unsigned char lng, float *nx, float *ny, float *nz)
{
	float flat, flng;

	flat = (float)lat * (2.0f * M_PI / 255.0f);
	flng = (float)lng * (2.0f * M_PI / 255.0f);
	*nx = (float)(cos(flng) * sin(flat));
	*ny = (float)(sin(flng) * sin(flat));
	*nz = (float)(cos(flat));
}

static void encodemd3normal(float nx, float ny, float nz, unsigned char *outlat, unsigned char *outlng)
{
	float len, flat, flng;
	int ilat, ilng;

	len = sqrt((float)nx * nx + (float)ny * ny + (float)nz * nz);
	if (len < 1e-6)
	{
		*outlat = 0;
		*outlng = 0;
		return;
	}
	nx = (float)(nx / len);
	ny = (float)(ny / len);
	nz = (float)(nz / len);

	if (nz >  1.0f) nz =  1.0f;
	if (nz < -1.0f) nz = -1.0f;

	flat = acos((float)nz);
	flng = atan2((float)ny, (float)nx);
	if (flng < 0.0f) flng += 2.0f * M_PI;

	ilat = (int)(flat * (255.0f / (2.0f * M_PI)) + 0.5) & 255;
	ilng = (int)(flng * (255.0f / (2.0f * M_PI)) + 0.5) & 255;

	*outlat = (unsigned char)ilat;
	*outlng = (unsigned char)ilng;
}

// Load .MD3 via Build kopen4load (supports both loose disk files and .GRP entries)
static int loadmd3build(char *path, srcmesh *out)
{
	int s, f, v, t, k, lv;
	int totalverts, totaltris, basevert, basetri;
	long fil, surfofs;
	float qx, qy, qz, qnx, qny, qnz;
	md3header hdr;
	md3surface surf;
	md3triangle *md3tris;
	md3texcoord *md3uvs;
	md3vertex *md3verts;
	md3vertex *mv;
	srcvert *dv;

	memset(out, 0, sizeof(*out));
	fil = kopen4load(path, 0);
	if (fil < 0) return(0);

	if (kread(fil, &hdr, sizeof(hdr)) != sizeof(hdr) || hdr.ident != MD3IDENT)
	{
		kclose(fil);
		return(0);
	}
	if ((hdr.numsurfaces <= 0) || (hdr.numframes <= 0))
	{
		kclose(fil);
		return(0);
	}

	totalverts = 0; totaltris = 0;
	surfofs = hdr.ofssurfaces;
	for (s = 0; s < hdr.numsurfaces; s++)
	{
		klseek(fil, surfofs, SEEK_SET);
		if (kread(fil, &surf, sizeof(surf)) != sizeof(surf))
		{
			kclose(fil);
			return(0);
		}
		totalverts += surf.numverts;
		totaltris  += surf.numtriangles;
		surfofs    += surf.ofsend;
	}

	out->numverts  = totalverts;
	out->numtris   = totaltris;
	out->numframes = hdr.numframes;
	out->frames    = (srcvert *)calloc((size_t)totalverts * (size_t)hdr.numframes, sizeof(srcvert));
	out->tris      = (srctri *)calloc((size_t)totaltris, sizeof(srctri));

	if ((!out->frames) || (!out->tris))
	{
		freesrcmesh(out);
		kclose(fil);
		return(0);
	}

	basevert = 0; basetri = 0;
	surfofs = hdr.ofssurfaces;
	for (s = 0; s < hdr.numsurfaces; s++)
	{
		klseek(fil, surfofs, SEEK_SET);
		kread(fil, &surf, sizeof(surf));

		md3tris  = (md3triangle *)malloc((size_t)surf.numtriangles * sizeof(md3triangle));
		md3uvs   = (md3texcoord *)malloc((size_t)surf.numverts * sizeof(md3texcoord));
		md3verts = (md3vertex *)malloc((size_t)surf.numverts * (size_t)surf.numframes * sizeof(md3vertex));

		if ((!md3tris) || (!md3uvs) || (!md3verts))
		{
			if (md3tris)  free(md3tris);
			if (md3uvs)   free(md3uvs);
			if (md3verts) free(md3verts);
			freesrcmesh(out);
			kclose(fil);
			return(0);
		}

		klseek(fil, surfofs + surf.ofstriangles, SEEK_SET);
		kread(fil, md3tris, (long)surf.numtriangles * (long)sizeof(md3triangle));

		klseek(fil, surfofs + surf.ofsst, SEEK_SET);
		kread(fil, md3uvs, (long)surf.numverts * (long)sizeof(md3texcoord));

		klseek(fil, surfofs + surf.ofsxyznormal, SEEK_SET);
		kread(fil, md3verts, (long)surf.numverts * (long)surf.numframes * (long)sizeof(md3vertex));

		for (t = 0; t < surf.numtriangles; t++)
		{
			for (k = 0; k < 3; k++)
			{
				lv = md3tris[t].indexes[k];
				out->tris[basetri + t].v[k]  = basevert + lv;
				out->tris[basetri + t].u[k]  = md3uvs[lv].st[0];
				out->tris[basetri + t].vt[k] = md3uvs[lv].st[1];
			}
		}

		for (f = 0; f < surf.numframes; f++)
		{
			for (v = 0; v < surf.numverts; v++)
			{
				mv = &md3verts[f * surf.numverts + v];
				dv = &out->frames[f * totalverts + basevert + v];
				qx = (float)mv->coord[0] * MD3XYZSCALE;
				qy = (float)mv->coord[1] * MD3XYZSCALE;
				qz = (float)mv->coord[2] * MD3XYZSCALE;

				decodemd3normal(mv->normal[0], mv->normal[1], &qnx, &qny, &qnz);

				// Convert Quake axes (X=forward, Y=left, Z=up) to Build (X=right, Y=forward, Z=down)
				dv->x  = -qy;
				dv->y  =  qx;
				dv->z  = -qz;
				dv->nx = -qny;
				dv->ny =  qnx;
				dv->nz = -qnz;
			}
		}

		free(md3tris);
		free(md3uvs);
		free(md3verts);

		basevert += surf.numverts;
		basetri  += surf.numtriangles;
		surfofs  += surf.ofsend;
	}

	kclose(fil);
	return(1);
}

// Load .OBJ via Build kopen4load (supports both loose disk files and .GRP entries)
static int loadobjbuild(char *path, srcmesh *out)
{
	int vcnt, vcap, uvcnt, uvcap, tcnt, tcap;
	int fv[16], fuv[16], npoly, vi, vti, k, i, i0, i1, i2, idx;
	long fil, flen, pos, linelen;
	char *buf, *p, *tok, ch, line[512];
	float x, y, z, u, v, len;
	float *vx, *vy, *vz, *tu, *tv;
	float e1x, e1y, e1z, e2x, e2y, e2z, nx, ny, nz;
	srctri *tris;

	memset(out, 0, sizeof(*out));
	fil = kopen4load(path, 0);
	if (fil < 0) return(0);

	flen = kfilelength(fil);
	if (flen <= 0)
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

	vx = NULL; vy = NULL; vz = NULL;
	tu = NULL; tv = NULL;
	tris = NULL;
	vcnt = 0; vcap = 0;
	uvcnt = 0; uvcap = 0;
	tcnt = 0; tcap = 0;

	pos = 0; linelen = 0;
	while (pos <= flen)
	{
		ch = buf[pos++];
		if ((ch == '\r') || (ch == '\n') || (ch == 0))
		{
			if (linelen > 0)
			{
				line[linelen] = 0;
				p = line;
				while ((*p == ' ') || (*p == '\t')) p++;

				if ((p[0] == 'v') && ((p[1] == ' ') || (p[1] == '\t')))
				{
					if (sscanf(p + 2, "%f %f %f", &x, &y, &z) == 3)
					{
						if (vcnt >= vcap)
						{
							vcap = vcap ? (vcap * 2) : 256;
							vx = (float *)realloc(vx, (size_t)vcap * sizeof(float));
							vy = (float *)realloc(vy, (size_t)vcap * sizeof(float));
							vz = (float *)realloc(vz, (size_t)vcap * sizeof(float));
						}
						vx[vcnt] =  x;
						vy[vcnt] = -z;
						vz[vcnt] = -y;
						vcnt++;
					}
				}
				else if ((p[0] == 'v') && (p[1] == 't') && ((p[2] == ' ') || (p[2] == '\t')))
				{
					if (sscanf(p + 3, "%f %f", &u, &v) == 2)
					{
						if (uvcnt >= uvcap)
						{
							uvcap = uvcap ? (uvcap * 2) : 256;
							tu = (float *)realloc(tu, (size_t)uvcap * sizeof(float));
							tv = (float *)realloc(tv, (size_t)uvcap * sizeof(float));
						}
						tu[uvcnt] = u;
						tv[uvcnt] = 1.0f - v;
						uvcnt++;
					}
				}
				else if ((p[0] == 'f') && ((p[1] == ' ') || (p[1] == '\t')))
				{
					npoly = 0;
					tok = strtok(p + 2, " \t\r\n");
					while (tok && (npoly < 16))
					{
						vi = 0; vti = 0;
						if (sscanf(tok, "%d/%d", &vi, &vti) >= 1)
						{
							fv[npoly]  = (vi > 0)  ? (vi - 1)  : (vcnt + vi);
							fuv[npoly] = (vti > 0) ? (vti - 1) : (vti < 0 ? uvcnt + vti : -1);
							npoly++;
						}
						tok = strtok(NULL, " \t\r\n");
					}
					if (npoly >= 3)
					{
						for (k = 1; k < npoly - 1; k++)
						{
							if (tcnt >= tcap)
							{
								tcap = tcap ? (tcap * 2) : 256;
								tris = (srctri *)realloc(tris, (size_t)tcap * sizeof(srctri));
							}
							tris[tcnt].v[0]  = fv[0];
							tris[tcnt].v[1]  = fv[k];
							tris[tcnt].v[2]  = fv[k + 1];
							tris[tcnt].u[0]  = ((fuv[0] >= 0) && (fuv[0] < uvcnt))         ? tu[fuv[0]]     : 0.0f;
							tris[tcnt].vt[0] = ((fuv[0] >= 0) && (fuv[0] < uvcnt))         ? tv[fuv[0]]     : 0.0f;
							tris[tcnt].u[1]  = ((fuv[k] >= 0) && (fuv[k] < uvcnt))         ? tu[fuv[k]]     : 0.0f;
							tris[tcnt].vt[1] = ((fuv[k] >= 0) && (fuv[k] < uvcnt))         ? tv[fuv[k]]     : 0.0f;
							tris[tcnt].u[2]  = ((fuv[k + 1] >= 0) && (fuv[k + 1] < uvcnt)) ? tu[fuv[k + 1]] : 0.0f;
							tris[tcnt].vt[2] = ((fuv[k + 1] >= 0) && (fuv[k + 1] < uvcnt)) ? tv[fuv[k + 1]] : 0.0f;
							tcnt++;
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

	if ((vcnt <= 0) || (tcnt <= 0))
	{
		if (vx) free(vx);
		if (vy) free(vy);
		if (vz) free(vz);
		if (tu) free(tu);
		if (tv) free(tv);
		if (tris) free(tris);
		return(0);
	}

	out->numverts  = vcnt;
	out->numtris   = tcnt;
	out->numframes = 1;
	out->frames    = (srcvert *)calloc((size_t)vcnt, sizeof(srcvert));
	out->tris      = tris;

	for (i = 0; i < vcnt; i++)
	{
		out->frames[i].x  = vx[i];
		out->frames[i].y  = vy[i];
		out->frames[i].z  = vz[i];
		out->frames[i].nz = -1.0f;
	}
	for (i = 0; i < tcnt; i++)
	{
		i0 = tris[i].v[0]; i1 = tris[i].v[1]; i2 = tris[i].v[2];
		e1x = vx[i1] - vx[i0]; e1y = vy[i1] - vy[i0]; e1z = vz[i1] - vz[i0];
		e2x = vx[i2] - vx[i0]; e2y = vy[i2] - vy[i0]; e2z = vz[i2] - vz[i0];
		nx = e1y * e2z - e1z * e2y;
		ny = e1z * e2x - e1x * e2z;
		nz = e1x * e2y - e1y * e2x;
		for (k = 0; k < 3; k++)
		{
			idx = tris[i].v[k];
			out->frames[idx].nx += nx;
			out->frames[idx].ny += ny;
			out->frames[idx].nz += nz;
		}
	}
	for (i = 0; i < vcnt; i++)
	{
		len = (float)sqrt(out->frames[i].nx * out->frames[i].nx +
		                  out->frames[i].ny * out->frames[i].ny +
		                  out->frames[i].nz * out->frames[i].nz);
		if (len > 1e-6f)
		{
			out->frames[i].nx /= len;
			out->frames[i].ny /= len;
			out->frames[i].nz /= len;
		}
	}

	free(vx); free(vy); free(vz);
	free(tu); free(tv);
	return(1);
}

// Load .D3M via Build kopen4load (supports both loose disk files and .GRP entries)
static int loadd3mbuild(char *path, int lodidx, float invscale, srcmesh *out)
{
	int t, v, k, totalverts;
	long fil;
	float nx, ny, nzsq;
	d3m_header_t hdr;
	d3m_lod_header_t lhdr;
	d3m_tri_t *dtris;
	d3m_vert_t *dverts;

	memset(out, 0, sizeof(*out));
	fil = kopen4load(path, 0);
	if (fil < 0) return(0);

	if (kread(fil, &hdr, sizeof(hdr)) != sizeof(hdr) || hdr.magic != D3M_MAGIC)
	{
		kclose(fil);
		return(0);
	}
	if ((lodidx < 0) || (lodidx >= hdr.num_lods))
	{
		kclose(fil);
		return(0);
	}

	klseek(fil, hdr.lod_offset[lodidx], SEEK_SET);
	if (kread(fil, &lhdr, sizeof(lhdr)) != sizeof(lhdr))
	{
		kclose(fil);
		return(0);
	}

	totalverts     = (int)lhdr.num_verts * (int)hdr.num_frames;
	out->numverts  = lhdr.num_verts;
	out->numtris   = lhdr.num_tris;
	out->numframes = hdr.num_frames;
	out->skinw     = hdr.skin_width;
	out->skinh     = hdr.skin_height;
	out->frames    = (srcvert *)calloc((size_t)totalverts, sizeof(srcvert));
	out->tris      = (srctri *)calloc((size_t)lhdr.num_tris, sizeof(srctri));

	dtris  = (d3m_tri_t *)malloc((size_t)lhdr.num_tris * sizeof(d3m_tri_t));
	dverts = (d3m_vert_t *)malloc((size_t)totalverts * sizeof(d3m_vert_t));

	if ((!out->frames) || (!out->tris) || (!dtris) || (!dverts))
	{
		if (dtris)  free(dtris);
		if (dverts) free(dverts);
		freesrcmesh(out);
		kclose(fil);
		return(0);
	}

	klseek(fil, lhdr.tris_offset, SEEK_SET);
	kread(fil, dtris, (long)lhdr.num_tris * (long)sizeof(d3m_tri_t));

	klseek(fil, lhdr.frames_offset, SEEK_SET);
	kread(fil, dverts, (long)totalverts * (long)sizeof(d3m_vert_t));
	kclose(fil);

	for (t = 0; t < lhdr.num_tris; t++)
	{
		for (k = 0; k < 3; k++)
		{
			out->tris[t].v[k]  = dtris[t].v[k];
			out->tris[t].u[k]  = (float)(short)dtris[t].u[k] / 16384.0f;
			out->tris[t].vt[k] = (float)(short)dtris[t].v_tex[k] / 16384.0f;
		}
	}

	for (v = 0; v < totalverts; v++)
	{
		nx = (float)dverts[v].nx / 127.0f;
		ny = (float)dverts[v].ny / 127.0f;
		nzsq = 1.0f - (nx * nx + ny * ny);
		out->frames[v].x  = (float)dverts[v].x / invscale;
		out->frames[v].y  = (float)dverts[v].y / invscale;
		out->frames[v].z  = (float)dverts[v].z / (invscale * 16.0f);
		out->frames[v].nx = nx;
		out->frames[v].ny = ny;
		out->frames[v].nz = (nzsq > 0.0f) ? -(float)sqrt(nzsq) : 0.0f;
	}

	free(dtris);
	free(dverts);
	return(1);
}

static int saveobjdisk(char *path, srcmesh *mesh, int frameidx)
{
	int v, t, k;
	FILE *fp;
	srcvert *fv;

	if ((frameidx < 0) || (frameidx >= mesh->numframes)) frameidx = 0;

	fp = fopen(path, "wt");
	if (!fp) return(0);

	fprintf(fp, "# Exported by Duke3D Built-in Converter (verts=%d, tris=%d, frame=%d/%d)\n",
	        mesh->numverts, mesh->numtris, frameidx, mesh->numframes);

	fv = &mesh->frames[frameidx * mesh->numverts];

	for (v = 0; v < mesh->numverts; v++)
		fprintf(fp, "v %.6f %.6f %.6f\n", fv[v].x, -fv[v].z, -fv[v].y);

	for (v = 0; v < mesh->numverts; v++)
		fprintf(fp, "vn %.6f %.6f %.6f\n", fv[v].nx, -fv[v].nz, -fv[v].ny);

	for (t = 0; t < mesh->numtris; t++)
	{
		for (k = 0; k < 3; k++)
			fprintf(fp, "vt %.6f %.6f\n", mesh->tris[t].u[k], 1.0f - mesh->tris[t].vt[k]);

		fprintf(fp, "f %d/%d/%d %d/%d/%d %d/%d/%d\n",
		        mesh->tris[t].v[0] + 1, t * 3 + 1, mesh->tris[t].v[0] + 1,
		        mesh->tris[t].v[1] + 1, t * 3 + 2, mesh->tris[t].v[1] + 1,
		        mesh->tris[t].v[2] + 1, t * 3 + 3, mesh->tris[t].v[2] + 1);
	}

	fclose(fp);
	return(1);
}

static int savemd3disk(char *path, srcmesh *mesh)
{
	int f, v, t, k, vi;
	long surfofs, eofofs;
	float *vertu, *vertv;
	float qx, qy, qz, qnx, qny, qnz, r2, maxr2;
	FILE *fp;
	md3header hdr;
	md3surface surf;
	md3frame mf;
	md3triangle mt;
	md3texcoord mst;
	md3vertex mv;
	srcvert *fv;

	fp = fopen(path, "wb");
	if (!fp) return(0);

	vertu = (float *)calloc((size_t)mesh->numverts, sizeof(float));
	vertv = (float *)calloc((size_t)mesh->numverts, sizeof(float));
	for (t = 0; t < mesh->numtris; t++)
	{
		for (k = 0; k < 3; k++)
		{
			vi = mesh->tris[t].v[k];
			if ((vi >= 0) && (vi < mesh->numverts))
			{
				vertu[vi] = mesh->tris[t].u[k];
				vertv[vi] = mesh->tris[t].vt[k];
			}
		}
	}

	memset(&hdr, 0, sizeof(hdr));
	hdr.ident       = MD3IDENT;
	hdr.version     = MD3VERSION;
	strcpy(hdr.name, "d3m_export");
	hdr.numframes   = mesh->numframes;
	hdr.numtags     = 0;
	hdr.numsurfaces = 1;
	hdr.numskins    = 0;
	hdr.ofsframes   = (long)sizeof(md3header);
	hdr.ofstags     = hdr.ofsframes + (long)mesh->numframes * (long)sizeof(md3frame);
	hdr.ofssurfaces = hdr.ofstags;

	fwrite(&hdr, sizeof(hdr), 1, fp);

	for (f = 0; f < mesh->numframes; f++)
	{
		fv = &mesh->frames[f * mesh->numverts];
		maxr2 = 0.0f;

		memset(&mf, 0, sizeof(mf));
		mf.bounds[0][0] = mf.bounds[0][1] = mf.bounds[0][2] =  1e30f;
		mf.bounds[1][0] = mf.bounds[1][1] = mf.bounds[1][2] = -1e30f;
		sprintf(mf.name, "frame_%d", f);

		for (v = 0; v < mesh->numverts; v++)
		{
			qx =  fv[v].y;
			qy = -fv[v].x;
			qz = -fv[v].z;
			r2 = qx * qx + qy * qy + qz * qz;

			if (qx < mf.bounds[0][0]) mf.bounds[0][0] = qx;
			if (qy < mf.bounds[0][1]) mf.bounds[0][1] = qy;
			if (qz < mf.bounds[0][2]) mf.bounds[0][2] = qz;
			if (qx > mf.bounds[1][0]) mf.bounds[1][0] = qx;
			if (qy > mf.bounds[1][1]) mf.bounds[1][1] = qy;
			if (qz > mf.bounds[1][2]) mf.bounds[1][2] = qz;
			if (r2 > maxr2) maxr2 = r2;
		}
		mf.radius = (float)sqrt(maxr2);
		fwrite(&mf, sizeof(mf), 1, fp);
	}

	surfofs = ftell(fp);
	memset(&surf, 0, sizeof(surf));
	surf.ident        = MD3IDENT;
	strcpy(surf.name, "d3m_mesh");
	surf.numframes    = mesh->numframes;
	surf.numshaders   = 0;
	surf.numverts     = mesh->numverts;
	surf.numtriangles = mesh->numtris;
	surf.ofstriangles = (long)sizeof(md3surface);
	surf.ofsshaders   = surf.ofstriangles + (long)mesh->numtris * (long)sizeof(md3triangle);
	surf.ofsst        = surf.ofsshaders;
	surf.ofsxyznormal = surf.ofsst + (long)mesh->numverts * (long)sizeof(md3texcoord);
	surf.ofsend       = surf.ofsxyznormal + (long)mesh->numverts * (long)mesh->numframes * (long)sizeof(md3vertex);

	fwrite(&surf, sizeof(surf), 1, fp);

	for (t = 0; t < mesh->numtris; t++)
	{
		mt.indexes[0] = mesh->tris[t].v[0];
		mt.indexes[1] = mesh->tris[t].v[1];
		mt.indexes[2] = mesh->tris[t].v[2];
		fwrite(&mt, sizeof(mt), 1, fp);
	}

	for (v = 0; v < mesh->numverts; v++)
	{
		mst.st[0] = vertu[v];
		mst.st[1] = vertv[v];
		fwrite(&mst, sizeof(mst), 1, fp);
	}

	for (f = 0; f < mesh->numframes; f++)
	{
		fv = &mesh->frames[f * mesh->numverts];
		for (v = 0; v < mesh->numverts; v++)
		{
			qx  =  fv[v].y * 64.0f;
			qy  = -fv[v].x * 64.0f;
			qz  = -fv[v].z * 64.0f;
			qnx =  fv[v].ny;
			qny = -fv[v].nx;
			qnz = -fv[v].nz;

			if (qx < -32767.0f) qx = -32767.0f;
			if (qx >  32767.0f) qx =  32767.0f;
			if (qy < -32767.0f) qy = -32767.0f;
			if (qy >  32767.0f) qy =  32767.0f;
			if (qz < -32767.0f) qz = -32767.0f;
			if (qz >  32767.0f) qz =  32767.0f;

			mv.coord[0] = (short)qx;
			mv.coord[1] = (short)qy;
			mv.coord[2] = (short)qz;
			encodemd3normal(qnx, qny, qnz, &mv.normal[0], &mv.normal[1]);
			fwrite(&mv, sizeof(mv), 1, fp);
		}
	}

	eofofs = ftell(fp);
	hdr.ofseof = eofofs;
	fseek(fp, 0L, SEEK_SET);
	fwrite(&hdr, sizeof(hdr), 1, fp);

	free(vertu);
	free(vertv);
	fclose(fp);
	return(1);
}

static void buildclusteredlod(srcmesh *base, int griddim, srcmesh *dst)
{
	int *vtocluster, *clusterremap, *counts;
	int numclusters, i, f, t, cx, cy, cz, cellid, found, c, cid, c0, c1, c2;
	float minx, miny, minz, maxx, maxy, maxz;
	float spanx, spany, spanz, inv, nlen;
	srcvert *v, *srcf, *dstf;

	memset(dst, 0, sizeof(*dst));
	if (griddim <= 0)
	{
		dst->numverts  = base->numverts;
		dst->numtris   = base->numtris;
		dst->numframes = base->numframes;
		dst->frames    = (srcvert *)malloc((size_t)base->numverts * (size_t)base->numframes * sizeof(srcvert));
		dst->tris      = (srctri *)malloc((size_t)base->numtris * sizeof(srctri));
		memcpy(dst->frames, base->frames, (size_t)base->numverts * (size_t)base->numframes * sizeof(srcvert));
		memcpy(dst->tris, base->tris, (size_t)base->numtris * sizeof(srctri));
		return;
	}

	minx =  1e30f; miny =  1e30f; minz =  1e30f;
	maxx = -1e30f; maxy = -1e30f; maxz = -1e30f;
	for (i = 0; i < base->numverts; i++)
	{
		v = &base->frames[i];
		if (v->x < minx) minx = v->x;
		if (v->y < miny) miny = v->y;
		if (v->z < minz) minz = v->z;
		if (v->x > maxx) maxx = v->x;
		if (v->y > maxy) maxy = v->y;
		if (v->z > maxz) maxz = v->z;
	}

	spanx = (maxx - minx) + 1e-4f;
	spany = (maxy - miny) + 1e-4f;
	spanz = (maxz - minz) + 1e-4f;

	vtocluster   = (int *)malloc((size_t)base->numverts * sizeof(int));
	clusterremap = (int *)malloc((size_t)base->numverts * sizeof(int));
	numclusters  = 0;

	for (i = 0; i < base->numverts; i++)
	{
		v = &base->frames[i];
		cx = (int)(((v->x - minx) / spanx) * (float)(griddim - 1));
		cy = (int)(((v->y - miny) / spany) * (float)(griddim - 1));
		cz = (int)(((v->z - minz) / spanz) * (float)(griddim - 1));
		cellid = (cx * griddim + cy) * griddim + cz;
		found = -1;

		for (c = 0; c < numclusters; c++)
		{
			if (clusterremap[c] == cellid)
			{
				found = c;
				break;
			}
		}
		if (found < 0)
		{
			found = numclusters;
			clusterremap[numclusters++] = cellid;
		}
		vtocluster[i] = found;
	}

	dst->numverts  = numclusters;
	dst->numframes = base->numframes;
	dst->frames    = (srcvert *)calloc((size_t)numclusters * (size_t)base->numframes, sizeof(srcvert));
	dst->tris      = (srctri *)malloc((size_t)base->numtris * sizeof(srctri));

	for (f = 0; f < base->numframes; f++)
	{
		counts = (int *)calloc((size_t)numclusters, sizeof(int));
		srcf = &base->frames[f * base->numverts];
		dstf = &dst->frames[f * numclusters];

		for (i = 0; i < base->numverts; i++)
		{
			cid = vtocluster[i];
			dstf[cid].x  += srcf[i].x;
			dstf[cid].y  += srcf[i].y;
			dstf[cid].z  += srcf[i].z;
			dstf[cid].nx += srcf[i].nx;
			dstf[cid].ny += srcf[i].ny;
			dstf[cid].nz += srcf[i].nz;
			counts[cid]++;
		}
		for (i = 0; i < numclusters; i++)
		{
			if (counts[i] > 0)
			{
				inv = 1.0f / (float)counts[i];
				dstf[i].x  *= inv;
				dstf[i].y  *= inv;
				dstf[i].z  *= inv;
				dstf[i].nx *= inv;
				dstf[i].ny *= inv;
				dstf[i].nz *= inv;
				nlen = (float)sqrt(dstf[i].nx * dstf[i].nx +
				                   dstf[i].ny * dstf[i].ny +
				                   dstf[i].nz * dstf[i].nz);
				if (nlen > 1e-6f)
				{
					dstf[i].nx /= nlen;
					dstf[i].ny /= nlen;
					dstf[i].nz /= nlen;
				}
			}
		}
		free(counts);
	}

	dst->numtris = 0;
	for (t = 0; t < base->numtris; t++)
	{
		c0 = vtocluster[base->tris[t].v[0]];
		c1 = vtocluster[base->tris[t].v[1]];
		c2 = vtocluster[base->tris[t].v[2]];
		if ((c0 != c1) && (c1 != c2) && (c0 != c2))
		{
			dst->tris[dst->numtris]      = base->tris[t];
			dst->tris[dst->numtris].v[0] = c0;
			dst->tris[dst->numtris].v[1] = c1;
			dst->tris[dst->numtris].v[2] = c2;
			dst->numtris++;
		}
	}

	free(vtocluster);
	free(clusterremap);
}

// Subdivide a 3D triangle in 64x64x64 voxel-grid space [0..63] until edges < 0.75 voxel
static void frost_stamp_tri(unsigned long *vgrid,
                            float x0, float y0, float z0,
                            float x1, float y1, float z1,
                            float x2, float y2, float z2, int depth)
{
	float d01, d12, d20, mx, my, mz;
	int ix, iy, iz, dx, dy, dz, nx, ny, nz, col_idx;

	d01 = (x1 - x0)*(x1 - x0) + (y1 - y0)*(y1 - y0) + (z1 - z0)*(z1 - z0);
	d12 = (x2 - x1)*(x2 - x1) + (y2 - y1)*(y2 - y1) + (z2 - z1)*(z2 - z1);
	d20 = (x0 - x2)*(x0 - x2) + (y0 - y2)*(y0 - y2) + (z0 - z2)*(z0 - z2);

	if ((depth < 11) && ((d01 > 0.5625f) || (d12 > 0.5625f) || (d20 > 0.5625f)))
	{
		if ((d01 >= d12) && (d01 >= d20))
		{
			mx = (x0 + x1) * 0.5f; my = (y0 + y1) * 0.5f; mz = (z0 + z1) * 0.5f;
			frost_stamp_tri(vgrid, x0, y0, z0, mx, my, mz, x2, y2, z2, depth + 1);
			frost_stamp_tri(vgrid, mx, my, mz, x1, y1, z1, x2, y2, z2, depth + 1);
		}
		else if ((d12 >= d01) && (d12 >= d20))
		{
			mx = (x1 + x2) * 0.5f; my = (y1 + y2) * 0.5f; mz = (z1 + z2) * 0.5f;
			frost_stamp_tri(vgrid, x0, y0, z0, x1, y1, z1, mx, my, mz, depth + 1);
			frost_stamp_tri(vgrid, x0, y0, z0, mx, my, mz, x2, y2, z2, depth + 1);
		}
		else
		{
			mx = (x2 + x0) * 0.5f; my = (y2 + y0) * 0.5f; mz = (z2 + z0) * 0.5f;
			frost_stamp_tri(vgrid, x0, y0, z0, x1, y1, z1, mx, my, mz, depth + 1);
			frost_stamp_tri(vgrid, mx, my, mz, x1, y1, z1, x2, y2, z2, depth + 1);
		}
		return;
	}

	ix = (int)((x0 + x1 + x2) * (1.0f / 3.0f) + 0.5f);
	iy = (int)((y0 + y1 + y2) * (1.0f / 3.0f) + 0.5f);
	iz = (int)((z0 + z1 + z2) * (1.0f / 3.0f) + 0.5f);

	for (dz = -2; dz <= 1; dz++)
	{
		nz = iz + dz;
		if ((nz < 0) || (nz >= D3M_VGRID_Z)) continue;
		for (dy = 0; dy <= 1; dy++)
		{
			ny = iy + dy;
			if ((ny < 0) || (ny >= D3M_VGRID_XY)) continue;
			for (dx = 0; dx <= 1; dx++)
			{
				nx = ix + dx;
				if ((nx < 0) || (nx >= D3M_VGRID_XY)) continue;
				col_idx = ((ny << 6) + nx) << 1;
				if ((col_idx >= 0) && (col_idx + 1 < D3M_VGRID_WORDS))
				{
					if (nz < 32)
						vgrid[col_idx]     |= (1UL << nz);
					else
						vgrid[col_idx + 1] |= (1UL << (nz - 32));
				}
			}
		}
	}
}

static void bake_d3m_voxel_frost(srcmesh *mesh, unsigned long *out_vgrid)
{
	int i, t, i0, i1, i2;
	float minx, maxx, miny, maxy, minz, maxz;
	float spanx, spany, spanz, sx, sy, sz;
	float x0, y0, z0, x1, y1, z1, x2, y2, z2;
	// seal cracks - disabled for now
	// int x, y, idx, idx_l, idx_r, idx_u, idx_d;
	// unsigned long lo_h, hi_h, lo_v, hi_v;

	memset(out_vgrid, 0, D3M_VGRID_WORDS * sizeof(unsigned long));
	if ((mesh->numverts <= 0) || (mesh->numtris <= 0)) return;

	minx = miny = minz =  1e30f;
	maxx = maxy = maxz = -1e30f;
	for (i = 0; i < mesh->numverts; i++)
	{
		if (mesh->frames[i].x < minx) minx = mesh->frames[i].x;
		if (mesh->frames[i].x > maxx) maxx = mesh->frames[i].x;
		if (mesh->frames[i].y < miny) miny = mesh->frames[i].y;
		if (mesh->frames[i].y > maxy) maxy = mesh->frames[i].y;
		if (mesh->frames[i].z < minz) minz = mesh->frames[i].z;
		if (mesh->frames[i].z > maxz) maxz = mesh->frames[i].z;
	}

	spanx = maxx - minx; if (spanx < 1e-4f) spanx = 1.0f;
	spany = maxy - miny; if (spany < 1e-4f) spany = 1.0f;
	spanz = maxz - minz; if (spanz < 1e-4f) spanz = 1.0f;

	sx = (float)(D3M_VGRID_XY - 2) / spanx;
	sy = (float)(D3M_VGRID_XY - 2) / spany;
	sz = (float)(D3M_VGRID_Z  - 2) / spanz;

	for (t = 0; t < mesh->numtris; t++)
	{
		i0 = mesh->tris[t].v[0];
		i1 = mesh->tris[t].v[1];
		i2 = mesh->tris[t].v[2];

		x0 = (mesh->frames[i0].x - minx) * sx;
		y0 = (mesh->frames[i0].y - miny) * sy;
		z0 = (mesh->frames[i0].z - minz) * sz;

		x1 = (mesh->frames[i1].x - minx) * sx;
		y1 = (mesh->frames[i1].y - miny) * sy;
		z1 = (mesh->frames[i1].z - minz) * sz;

		x2 = (mesh->frames[i2].x - minx) * sx;
		y2 = (mesh->frames[i2].y - miny) * sy;
		z2 = (mesh->frames[i2].z - minz) * sz;

		frost_stamp_tri(out_vgrid, x0, y0, z0, x1, y1, z1, x2, y2, z2, 0);
	}

	//	// Seal 1-voxel cracks/holes in doors & body panels while keeping wide windows/arches open
	//{
	//	for (y = 1; y < D3M_VGRID_XY - 1; y++)
	//	{
	//		for (x = 1; x < D3M_VGRID_XY - 1; x++)
	//		{
	//			idx   = ((y << 6) + x) << 1;
	//			idx_l = ((y << 6) + (x - 1)) << 1;
	//			idx_r = ((y << 6) + (x + 1)) << 1;
	//			idx_u = (((y - 1) << 6) + x) << 1;
	//			idx_d = (((y + 1) << 6) + x) << 1;
	//
	//			lo_h = out_vgrid[idx_l]     & out_vgrid[idx_r];
	//			hi_h = out_vgrid[idx_l + 1] & out_vgrid[idx_r + 1];
	//			lo_v = out_vgrid[idx_u]     & out_vgrid[idx_d];
	//			hi_v = out_vgrid[idx_u + 1] & out_vgrid[idx_d + 1];
	//
	//			out_vgrid[idx]     |= (lo_h | lo_v);
	//			out_vgrid[idx + 1] |= (hi_h | hi_v);
	//		}
	//	}
	//}

}

// Bake a 64x64 1-bit top-down silhouette shadow mask (512 bytes) from the 64x64x64 voxel frost
static void bake_d3m_shadow_map(const unsigned long *vgrid, unsigned long *out_shd)
{
	int x, y, z, idx, sx, sy, sbit;
	unsigned long lo, hi, bit;

	memset(out_shd, 0, D3M_SHD_WORDS * sizeof(unsigned long));

	for (y = 0; y < D3M_VGRID_XY; y++)
	{
		for (x = 0; x < D3M_VGRID_XY; x++)
		{
			idx = ((y << 6) + x) << 1;
			lo = vgrid[idx];
			hi = vgrid[idx + 1];
			if ((lo | hi) == 0) continue;

			for (z = 0; z < D3M_VGRID_Z; z++)
			{
				bit = (z < 32) ? (lo & (1UL << z)) : (hi & (1UL << (z - 32)));
				if (bit)
				{
					// Map voxel (x, y) into 64x64 shadow texture [4..59] with subtle sun slant
					sx = 4 + ((x * 54) >> 6) + ((D3M_VGRID_Z - 1 - z) >> 4);
					sy = 4 + ((y * 54) >> 6) + ((D3M_VGRID_Z - 1 - z) >> 5);
					if (sx < 0) sx = 0; if (sx >= D3M_SHD_XY) sx = D3M_SHD_XY - 1;
					if (sy < 0) sy = 0; if (sy >= D3M_SHD_XY) sy = D3M_SHD_XY - 1;

					sbit = (sy << 6) + sx;
					out_shd[sbit >> 5] |= (1UL << (sbit & 31));
				}
			}
		}
	}
}

// Convert .MD3 or .OBJ into a RAM buffer first, then try writing to dstpath on disk.
// Returns heap buffer pointer (caller must free) even if disk write fails (e.g. CD-ROM)!
void *convertmodeltod3mmem(char *srcname, char *dstpath, int skinw, int skinh, float unitscale, long *outsize)
{
	int l, t, v, k, inx, iny;
	long curofs, totsize, ix, iy, iz, iu, iv;
	char *membuf, *wptr;
	float uarr[3], varr[3], minu, minv, baseu, basev, fu, fv;
	srcmesh lods[D3M_MAX_LODS];
	d3m_header_t hdr;
	d3m_lod_header_t lhdr[D3M_MAX_LODS];
	d3m_tri_t dt;
	d3m_vert_t dv;
	srcvert *sv;
	FILE *fout;

	if (outsize) *outsize = 0;
	if (skinw <= 0) skinw = 128;
	if (skinh <= 0) skinh = 128;
	if (unitscale <= 0.0f) unitscale = 16.0f;

	memset(lods, 0, sizeof(lods));
	if (hasextci(srcname, ".md3"))
	{
		if (!loadmd3build(srcname, &lods[0])) return(NULL);
	}
	else if (hasextci(srcname, ".obj"))
	{
		if (!loadobjbuild(srcname, &lods[0])) return(NULL);
	}
	else
	{
		return(NULL);
	}

	buildclusteredlod(&lods[0], 12, &lods[1]);
	buildclusteredlod(&lods[0], 7,  &lods[2]);

	memset(&hdr, 0, sizeof(hdr));
	hdr.magic        = D3M_MAGIC;
	hdr.version      = D3M_VERSION;
	hdr.num_lods     = D3M_MAX_LODS;
	hdr.num_frames   = (short)lods[0].numframes;
	hdr.skin_tilenum = -1;
	hdr.skin_width   = (short)skinw;
	hdr.skin_height  = (short)skinh;
	hdr.scale_xz     = 256;
	hdr.scale_y      = 256;
	hdr.lod_dist[0]  = 12288L;
	hdr.lod_dist[1]  = 24576L;
	hdr.lod_dist[2]  = 49152L;

	curofs = (long)sizeof(d3m_header_t);
	for (l = 0; l < D3M_MAX_LODS; l++)
	{
		hdr.lod_offset[l]     = curofs;
		lhdr[l].num_verts     = (short)lods[l].numverts;
		lhdr[l].num_tris      = (short)lods[l].numtris;
		curofs               += (long)sizeof(d3m_lod_header_t);
		lhdr[l].tris_offset   = curofs;
		curofs               += (long)lods[l].numtris * (long)sizeof(d3m_tri_t);
		lhdr[l].frames_offset = curofs;
		curofs               += (long)lods[l].numverts * (long)lods[l].numframes * (long)sizeof(d3m_vert_t);
	}
	hdr.vgrid_offset = curofs;
	hdr.shd_offset = hdr.vgrid_offset + (long)(D3M_VGRID_WORDS * sizeof(unsigned long));
	totsize = hdr.shd_offset + (long)(D3M_SHD_WORDS * sizeof(unsigned long));


	membuf = (char *)malloc((size_t)totsize);
	if (!membuf)
	{
		for (l = 0; l < D3M_MAX_LODS; l++) freesrcmesh(&lods[l]);
		return(NULL);
	}

	wptr = membuf;
	memcpy(wptr, &hdr, sizeof(d3m_header_t));
	wptr += sizeof(d3m_header_t);

	for (l = 0; l < D3M_MAX_LODS; l++)
	{
		memcpy(wptr, &lhdr[l], sizeof(d3m_lod_header_t));
		wptr += sizeof(d3m_lod_header_t);

		for (t = 0; t < lods[l].numtris; t++)
		{
			for (k = 0; k < 3; k++)
			{
				uarr[k] = lods[l].tris[t].u[k];
				varr[k] = lods[l].tris[t].vt[k];
			}
			minu = uarr[0]; if (uarr[1] < minu) minu = uarr[1]; if (uarr[2] < minu) minu = uarr[2];
			minv = varr[0]; if (varr[1] < minv) minv = varr[1]; if (varr[2] < minv) minv = varr[2];
			baseu = (float)floor((float)minu);
			basev = (float)floor((float)minv);

			memset(&dt, 0, sizeof(dt));
			for (k = 0; k < 3; k++)
			{
				fu = uarr[k] - baseu;
				fv = varr[k] - basev;
				iu = (long)(fu * 16384.0f + 0.5f);
				iv = (long)(fv * 16384.0f + 0.5f);
				if (iu < -32767) iu = -32767; if (iu > 32767) iu = 32767;
				if (iv < -32767) iv = -32767; if (iv > 32767) iv = 32767;
				dt.v[k]     = (unsigned short)lods[l].tris[t].v[k];
				dt.u[k]     = (unsigned short)(short)iu;
				dt.v_tex[k] = (unsigned short)(short)iv;
			}
			memcpy(wptr, &dt, sizeof(d3m_tri_t));
			wptr += sizeof(d3m_tri_t);
		}

		for (v = 0; v < lods[l].numverts * lods[l].numframes; v++)
		{
			sv  = &lods[l].frames[v];
			ix  = (long)(sv->x * unitscale);
			iy  = (long)(sv->y * unitscale);
			iz  = (long)(sv->z * unitscale * 16.0f);
			inx = (int)(sv->nx * 127.0f);
			iny = (int)(sv->ny * 127.0f);

			if (ix < -32767) ix = -32767; if (ix > 32767) ix = 32767;
			if (iy < -32767) iy = -32767; if (iy > 32767) iy = 32767;
			if (iz < -32767) iz = -32767; if (iz > 32767) iz = 32767;
			if (inx < -127)  inx = -127;  if (inx > 127)  inx = 127;
			if (iny < -127)  iny = -127;  if (iny > 127)  iny = 127;

			dv.x  = (short)ix;
			dv.y  = (short)iy;
			dv.z  = (short)iz;
			dv.nx = (signed char)inx;
			dv.ny = (signed char)iny;
			memcpy(wptr, &dv, sizeof(d3m_vert_t));
			wptr += sizeof(d3m_vert_t);
		}
	}

	bake_d3m_voxel_frost(&lods[0], (unsigned long *)wptr);
	bake_d3m_shadow_map((unsigned long *)wptr, (unsigned long *)(wptr + D3M_VGRID_WORDS * sizeof(unsigned long)));

	for (l = 0; l < D3M_MAX_LODS; l++) freesrcmesh(&lods[l]);

	// Try overwriting / saving .D3M to disk; if media is read-only, silently keep RAM buffer
	if (dstpath && dstpath[0])
	{
		fout = fopen(dstpath, "wb");
		if (fout)
		{
			fwrite(membuf, 1, (size_t)totsize, fout);
			fclose(fout);
		}
	}

	if (outsize) *outsize = totsize;
	return((void *)membuf);
}

int convertmodeltod3m(char *srcname, char *dstpath, int skinw, int skinh, float unitscale)
{
	long sz;
	void *buf = convertmodeltod3mmem(srcname, dstpath, skinw, skinh, unitscale, &sz);
	if (!buf) return(0);
	free(buf);
	return(1);
}

// Convert single .D3M (from disk or .GRP) into .MD3 or .OBJ on disk
int convertd3mtomodel(char *srcname, char *dstpath, int lodidx, int frameidx, float invscale)
{
	int ok;
	srcmesh mesh;

	if (invscale <= 0.0f) invscale = 16.0f;
	if (!loadd3mbuild(srcname, lodidx, invscale, &mesh)) return(0);

	if (hasextci(dstpath, ".obj"))
		ok = saveobjdisk(dstpath, &mesh, frameidx);
	else if (hasextci(dstpath, ".md3"))
		ok = savemd3disk(dstpath, &mesh);
	else
		ok = 0;

	freesrcmesh(&mesh);
	return(ok);
}

// Raw stream copy via kopen4load -> disk file (used when source already matches target format)
static int copybuildfiletodisk(char *srcname, char *dstpath)
{
	long fil, flen, rem, got;
	char iobuf[4096];
	FILE *fout;

	fil = kopen4load(srcname, 0);
	if (fil < 0) return(0);

	flen = kfilelength(fil);
	if (flen <= 0)
	{
		kclose(fil);
		return(0);
	}

	fout = fopen(dstpath, "wb");
	if (!fout)
	{
		kclose(fil);
		return(0);
	}

	rem = flen;
	while (rem > 0)
	{
		got = (rem > 4096L) ? 4096L : rem;
		got = kread(fil, iobuf, got);
		if (got <= 0) break;
		fwrite(iobuf, 1, (size_t)got, fout);
		rem -= got;
	}

	fclose(fout);
	kclose(fil);
	return((rem == 0) ? 1 : 0);
}

// Batch convert all .MD3/.OBJ/.D3M from loaded .GRP archives + root folder override
// outmode: 0 = D3M (copies existing .D3M), 1 = MD3, 2 = OBJ (copy existing D3M/MD3/OBJ)
void batchconvertmodels3d(int outmode)
{
	typedef struct
	{
		char fname[32];
		char base[16];
		int fromroot;
	} m3dbatchentry;

	int listcnt, m, k, i, idx, found, rc, okcnt, failcnt, ovrdcnt;
	char entryname[16], base[16], dstpath[64];
	char *masks[3];
	static m3dbatchentry list[MAXBATCHFILES];
	struct find_t ff;
	FILE *rep;

	mkdir("M3DCNV");
	listcnt = 0;
	ovrdcnt = 0;

	// 1. Collect all 3D model files from loaded .GRP archives
	for (k = 0; k < numgroupfiles; k++)
	{
		if (groupfil[k] == -1) continue;
		for (i = 0; i < gnumfiles[k]; i++)
		{
			memcpy(entryname, &gfilelist[k][i << 4], 12);
			entryname[12] = 0;

			if (!hasextci(entryname, ".md3") &&
			    !hasextci(entryname, ".obj") &&
			    !hasextci(entryname, ".d3m"))
			{
				continue;
			}

			getbasenamenoext(entryname, base, sizeof(base));
			found = -1;
			for (idx = 0; idx < listcnt; idx++)
			{
				if (strcmp(list[idx].base, base) == 0)
				{
					found = idx;
					break;
				}
			}

			if (found >= 0)
			{
				strncpy(list[found].fname, entryname, sizeof(list[found].fname) - 1);
				list[found].fname[sizeof(list[found].fname) - 1] = 0;
			}
			else if (listcnt < MAXBATCHFILES)
			{
				strncpy(list[listcnt].fname, entryname, sizeof(list[listcnt].fname) - 1);
				list[listcnt].fname[sizeof(list[listcnt].fname) - 1] = 0;
				strcpy(list[listcnt].base, base);
				list[listcnt].fromroot = 0;
				listcnt++;
			}
		}
	}

	// 2. Scan loose files in game root folder and override matching GRP base names
	masks[0] = "*.MD3";
	masks[1] = "*.OBJ";
	masks[2] = "*.D3M";

	for (m = 0; m < 3; m++)
	{
		if (_dos_findfirst(masks[m], _A_NORMAL, &ff) == 0)
		{
			do
			{
				getbasenamenoext(ff.name, base, sizeof(base));
				found = -1;
				for (idx = 0; idx < listcnt; idx++)
				{
					if (strcmp(list[idx].base, base) == 0)
					{
						found = idx;
						break;
					}
				}

				if (found >= 0)
				{
					strncpy(list[found].fname, ff.name, sizeof(list[found].fname) - 1);
					list[found].fname[sizeof(list[found].fname) - 1] = 0;
					if (!list[found].fromroot) ovrdcnt++;
					list[found].fromroot = 1;
				}
				else if (listcnt < MAXBATCHFILES)
				{
					strncpy(list[listcnt].fname, ff.name, sizeof(list[listcnt].fname) - 1);
					list[listcnt].fname[sizeof(list[listcnt].fname) - 1] = 0;
					strcpy(list[listcnt].base, base);
					list[listcnt].fromroot = 1;
					listcnt++;
				}
			} while (_dos_findnext(&ff) == 0);
		}
	}

	rep = fopen("M3DCNV\\M3DCNVRP.TXT", "wt");
	if (rep)
	{
		fprintf(rep, "Duke3D Batch 3D Model Conversion Report (mode=%s)\n",
		        (outmode == 2) ? "OBJ" : ((outmode == 1) ? "MD3" : "D3M"));
		fprintf(rep, "Total unique models: %d (root overrides: %d)\n\n", listcnt, ovrdcnt);
	}

	printf("Batch converting %d 3D models to M3DCNV\\ (%s mode, %d root overrides)...\n",
	       listcnt, (outmode == 2) ? "OBJ" : ((outmode == 1) ? "MD3" : "D3M"), ovrdcnt);

	okcnt = 0; failcnt = 0;
	for (i = 0; i < listcnt; i++)
	{
		if (outmode == 2)
		{
			// Target: .OBJ
			sprintf(dstpath, "M3DCNV\\%s.OBJ", list[i].base);
			if (hasextci(list[i].fname, ".obj"))
			{
				rc = copybuildfiletodisk(list[i].fname, dstpath);
			}
			else if (hasextci(list[i].fname, ".d3m"))
			{
				rc = convertd3mtomodel(list[i].fname, dstpath, 0, 0, 16.0f);
			}
			else if (hasextci(list[i].fname, ".md3"))
			{
				if (convertmodeltod3m(list[i].fname, "M3DCNV\\_TMPMD3.D3M", 128, 128, 16.0f))
				{
					rc = convertd3mtomodel("M3DCNV\\_TMPMD3.D3M", dstpath, 0, 0, 16.0f);
					remove("M3DCNV\\_TMPMD3.D3M");
				}
				else
				{
					rc = 0;
				}
			}
			else
			{
				rc = 0;
			}
		}
		else if (outmode == 1)
		{
			// Target: .MD3
			sprintf(dstpath, "M3DCNV\\%s.MD3", list[i].base);
			if (hasextci(list[i].fname, ".md3"))
			{
				rc = copybuildfiletodisk(list[i].fname, dstpath);
			}
			else if (hasextci(list[i].fname, ".d3m"))
			{
				rc = convertd3mtomodel(list[i].fname, dstpath, 0, 0, 16.0f);
			}
			else if (hasextci(list[i].fname, ".obj"))
			{
				if (convertmodeltod3m(list[i].fname, "M3DCNV\\_TMPOBJ.D3M", 128, 128, 16.0f))
				{
					rc = convertd3mtomodel("M3DCNV\\_TMPOBJ.D3M", dstpath, 0, 0, 16.0f);
					remove("M3DCNV\\_TMPOBJ.D3M");
				}
				else
				{
					rc = 0;
				}
			}
			else
			{
				rc = 0;
			}
		}
		else
		{
			// Target: .D3M
			sprintf(dstpath, "M3DCNV\\%s.D3M", list[i].base);
			if (hasextci(list[i].fname, ".d3m"))
			{
				rc = copybuildfiletodisk(list[i].fname, dstpath);
			}
			else
			{
				rc = convertmodeltod3m(list[i].fname, dstpath, 128, 128, 16.0f);
			}
		}

		if (rc)
		{
			okcnt++;
			if (rep)
			{
				fprintf(rep, "[OK]   %-14s -> %-20s %s\n",
				        list[i].fname, dstpath, list[i].fromroot ? "[OVRD]" : "");
			}
		}
		else
		{
			failcnt++;
			if (rep)
			{
				fprintf(rep, "[FAIL] %-14s\n", list[i].fname);
			}
		}
	}

	if (rep)
	{
		fprintf(rep, "\nDone: %d succeeded, %d failed.\n", okcnt, failcnt);
		fclose(rep);
	}
	printf("3D Model batch complete: %d OK, %d failed. See M3DCNV\\M3DCNVRP.TXT.\n", okcnt, failcnt);
}


