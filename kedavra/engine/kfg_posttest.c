// SPDX-License-Identifier: GPL-3.0-or-later
//
// KEDAVRA post-generation filters: configuration parser, pass plan and the shaders
// themselves on a real Vulkan device (lavapipe in CI, the Deck's GPU for timing).
//   * colour looks that work per pixel are compared with a CPU port of the same formulas;
//   * neighbourhood effects (sharpening, antialiasing, deband, clarity, cartoon) must leave a
//     flat image unchanged and act on edges the way they are meant to;
//   * --bench N times the presets the plugin offers at the given size.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "kfg_post.h"
#include "kfg_smaa_tex.h"
#include "kfg_vk.h"

static int g_fail = 0;

#define CHECK(cond, ...)                                  \
	do {                                              \
		if (!(cond)) {                            \
			printf("FAIL: " __VA_ARGS__);     \
			printf("\n");                     \
			g_fail++;                         \
		}                                         \
	} while (0)

// ---- parser and plan ----------------------------------------------------------------------

static void test_parse(void)
{
	kfg_post_cfg c;
	char err[128];
	CHECK(kfg_post_parse("", &c, err, sizeof(err)) == 0 && !kfg_post_active(&c), "empty string is off");
	CHECK(kfg_post_parse(NULL, &c, err, sizeof(err)) == 0 && !kfg_post_active(&c), "NULL is off");
	CHECK(kfg_post_parse("vibrance,vignette,cas=0.5,smaa", &c, err, sizeof(err)) == 0, "vivid parses: %s", err);
	CHECK(c.grade == KFG_GRADE_VIBRANCE && c.finish == KFG_FINISH_VIGNETTE && c.sharpen == KFG_SHARPEN_CAS &&
	      fabsf(c.sharpness - 0.5f) < 1e-6f && c.aa == KFG_AA_SMAA, "vivid fields");
	CHECK(kfg_post_parse(" dls=0.5:0.2 , fxaa", &c, err, sizeof(err)) == 0 && c.sharpen == KFG_SHARPEN_DLS &&
	      fabsf(c.denoise - 0.2f) < 1e-6f && c.aa == KFG_AA_FXAA, "dls with denoise and spaces");
	CHECK(kfg_post_parse("dls=0.5", &c, err, sizeof(err)) == 0 && fabsf(c.denoise - 0.17f) < 1e-6f, "dls default denoise");
	CHECK(kfg_post_parse("vibrance,bloom", &c, err, sizeof(err)) == -1 && !kfg_post_active(&c), "unknown effect rejected");
	CHECK(kfg_post_parse("cas=1.5", &c, err, sizeof(err)) == -1, "sharpness above 1 rejected");
	CHECK(kfg_post_parse("cas=", &c, err, sizeof(err)) == -1, "empty sharpness rejected");
	CHECK(kfg_post_parse("cas=nan", &c, err, sizeof(err)) == -1, "nan sharpness rejected");
	CHECK(kfg_post_parse("detail=0.6", &c, err, sizeof(err)) == 0 && c.sharpen == KFG_SHARPEN_DETAIL &&
	      fabsf(c.sharpness - 0.6f) < 1e-6f, "detail intensity");
	CHECK(kfg_post_after_generation(&c), "detail runs after generation");
	kfg_post_cfg hdr = kfg_post_for_transfer(c, KFG_TRANSFER_PQ);
	CHECK(!kfg_post_active(&hdr), "detail bypasses PQ until validated");
	hdr = kfg_post_for_transfer(c, KFG_TRANSFER_SCRGB);
	CHECK(!kfg_post_active(&hdr), "scRGB bypass retains signed HDR values");
	CHECK(kfg_post_parse("detail=0", &c, err, sizeof(err)) == 0 && !kfg_post_active(&c), "detail zero is off");
	const char *invalid[] = { "detail=nan", "detail=inf", "detail=-0.1", "detail=1.1", "detail=", "detail=0.5junk", "detail=0.5:0.2" };
	for (size_t i = 0; i < sizeof(invalid)/sizeof(invalid[0]); i++)
		CHECK(kfg_post_parse(invalid[i], &c, err, sizeof(err)) == -1 && !kfg_post_active(&c), "reject %s", invalid[i]);
	kfg_post_parse("vibrance,cas=0.5,fxaa,vignette", &c, err, sizeof(err));
	hdr = kfg_post_for_transfer(c, KFG_TRANSFER_PQ);
	CHECK(hdr.grade == 0 && hdr.sharpen == KFG_SHARPEN_CAS && hdr.aa == c.aa && hdr.finish == c.finish,
	      "legacy PQ effects preserved");
	char longs[600];
	memset(longs, 'a', sizeof(longs) - 1);
	longs[sizeof(longs) - 1] = 0;
	CHECK(kfg_post_parse(longs, &c, err, sizeof(err)) == -1, "overlong string rejected");
	// Every effect name parses alone.
	for (size_t i = 0; i < KFG_POST_EFFECT_COUNT; i++)
		CHECK(kfg_post_parse(KFG_POST_EFFECTS[i].name, &c, err, sizeof(err)) == 0 && kfg_post_active(&c), "effect %s", KFG_POST_EFFECTS[i].name);
}

static void test_plan(void)
{
	kfg_plan p;
	kfg_post_cfg c;
	char err[64];
	kfg_post_parse("", &c, err, sizeof(err));
	CHECK(kfg_plan_post(&p, 64, 64, &c, 0.0f) == -1 && p.n == 0, "off: no passes");

	kfg_post_parse("vibrance,technicolor2,cas=0.4,smaa,vignette,film_grain", &c, err, sizeof(err));
	int ring = kfg_plan_post(&p, 64, 48, &c, 0.25f);
	// grade, sharpen, smaa edge/weight/blend, finish
	CHECK(p.n == 6, "full chain has 6 passes, got %u", p.n);
	CHECK(p.pass[0].slots[0].role == KFG_ROLE_POST_IN, "first pass reads POST_IN");
	CHECK(p.pass[0].dst.role == KFG_ROLE_POST && p.pass[0].dst.ring == 0, "grade -> POST[0]");
	CHECK(p.pass[1].slots[0].ring == 0 && p.pass[1].dst.ring == 1, "sharpen POST[0] -> POST[1]");
	CHECK(p.pass[2].shader == KFG_SHADER_SMAA_EDGE && p.pass[2].slots[0].ring == 1, "smaa edge reads POST[1]");
	CHECK(p.pass[3].nearest_mask == (1u << 2), "search texture sampled nearest");
	CHECK(p.pass[4].slots[0].ring == 1 && p.pass[4].dst.ring == 0, "smaa blend POST[1] -> POST[0]");
	CHECK(p.pass[5].dst.ring == 1 && ring == 1, "finish -> POST[1], result ring 1");
	CHECK(fabsf(p.pass[5].params.t - 0.25f) < 1e-6f, "grain phase passed");
	for (uint32_t i = 0; i < p.n; i++) {
		// No pass may read the image it writes.
		for (uint32_t s = 0; s < p.pass[i].nslots; s++)
			CHECK(!(p.pass[i].slots[s].role == p.pass[i].dst.role && p.pass[i].slots[s].ring == p.pass[i].dst.ring),
			      "pass %u reads its own target", i);
		CHECK(p.pass[i].groups[0] == 8 && p.pass[i].groups[1] == 6, "pass %u covers 64x48", i);
	}
	kfg_post_parse("fxaa", &c, err, sizeof(err));
	CHECK(kfg_plan_post(&p, 64, 64, &c, 0.0f) == 0 && p.n == 1, "fxaa alone: one pass into POST[0]");
	kfg_post_parse("detail=0", &c, err, sizeof(err));
	CHECK(kfg_plan_post(&p, 67, 49, &c, 0.0f) == -1 && p.n == 0, "detail zero dispatches nothing");
	kfg_post_parse("cas=0.4,detail=0.6", &c, err, sizeof(err));
	CHECK(kfg_plan_post(&p, 67, 49, &c, 0.0f) == 0 && p.n == 1 && p.pass[0].params.flags == KFG_SHARPEN_DETAIL,
	      "detail replaces CAS, never stacks");
	CHECK(p.pass[0].groups[0] == 9 && p.pass[0].groups[1] == 7, "odd dimensions covered");
}

// ---- GPU resources ------------------------------------------------------------------------

typedef struct post_env {
	kfg_vk *vk;
	uint32_t w, h;
	kfg_vk_image in, post[2], edges, weights, area, search;
} post_env;

static const kfg_vk_image *resolve(void *user, kfg_image_ref r)
{
	post_env *e = user;
	switch (r.role) {
	case KFG_ROLE_POST_IN: return &e->in;
	case KFG_ROLE_POST: return &e->post[r.ring & 1];
	case KFG_ROLE_SMAA_EDGES: return &e->edges;
	case KFG_ROLE_SMAA_WEIGHTS: return &e->weights;
	case KFG_ROLE_SMAA_AREA: return &e->area;
	case KFG_ROLE_SMAA_SEARCH: return &e->search;
	default: return NULL;
	}
}

static int env_init(post_env *e, kfg_vk *vk, uint32_t w, uint32_t h)
{
	memset(e, 0, sizeof(*e));
	e->vk = vk;
	e->w = w;
	e->h = h;
	VkFormat rgba = kfg_vk_format(KFG_FORMAT_RGBA8);
	if (kfg_vk_image_create(vk, &e->in, rgba, w, h) || kfg_vk_image_create(vk, &e->post[0], rgba, w, h) ||
	    kfg_vk_image_create(vk, &e->post[1], rgba, w, h) || kfg_vk_image_create(vk, &e->edges, rgba, w, h) ||
	    kfg_vk_image_create(vk, &e->weights, rgba, w, h) ||
	    kfg_vk_image_create(vk, &e->area, rgba, KFG_SMAA_AREA_W, KFG_SMAA_AREA_H) ||
	    kfg_vk_image_create(vk, &e->search, kfg_vk_format(KFG_FORMAT_R8), KFG_SMAA_SEARCH_W, KFG_SMAA_SEARCH_H))
		return -1;
	uint8_t *area = malloc((size_t)KFG_SMAA_AREA_W * KFG_SMAA_AREA_H * 4);
	kfg_smaa_area_rgba8(area);
	int r = kfg_vk_upload_raw(vk, &e->area, area, (size_t)KFG_SMAA_AREA_W * KFG_SMAA_AREA_H * 4);
	free(area);
	return r || kfg_vk_upload_raw(vk, &e->search, kfg_smaa_search_r8(), (size_t)KFG_SMAA_SEARCH_W * KFG_SMAA_SEARCH_H);
}

static void env_destroy(post_env *e)
{
	kfg_vk_image *imgs[] = { &e->in, &e->post[0], &e->post[1], &e->edges, &e->weights, &e->area, &e->search };
	for (size_t i = 0; i < sizeof(imgs) / sizeof(imgs[0]); i++)
		kfg_vk_image_destroy(e->vk, imgs[i]);
}

// Runs spec on img (RGBA8, w*h) in place. Returns -1 on error; *times gets per-pass ns.
static int run_post(post_env *e, const char *spec, float phase, uint8_t *img, double *total_ns)
{
	kfg_post_cfg c;
	char err[128];
	if (kfg_post_parse(spec, &c, err, sizeof(err))) {
		printf("bad spec %s: %s\n", spec, err);
		return -1;
	}
	kfg_plan p;
	int ring = kfg_plan_post(&p, e->w, e->h, &c, phase);
	if (ring < 0) {
		if (total_ns) *total_ns = 0;
		return 0;
	}
	if (kfg_vk_upload_rgba8(e->vk, &e->in, img))
		return -1;
	kfg_vk_begin(e->vk);
	if (kfg_vk_record(e->vk, &p, resolve, e) || kfg_vk_submit_wait(e->vk))
		return -1;
	if (total_ns) {
		double t[KFG_MAX_PASSES];
		uint32_t n = kfg_vk_pass_times(e->vk, t, KFG_MAX_PASSES);
		*total_ns = 0;
		for (uint32_t i = 0; i < n; i++)
			*total_ns += t[i];
	}
	return kfg_vk_download_rgba8(e->vk, &e->post[ring], img);
}

// ---- CPU references (same formulas as kfg_post.comp) --------------------------------------

typedef struct { float r, g, b; } v3;

static v3 mk(float r, float g, float b) { v3 v = { r, g, b }; return v; }
static float sat(float x) { return x < 0 ? 0 : x > 1 ? 1 : x; }
static v3 sat3(v3 c) { return mk(sat(c.r), sat(c.g), sat(c.b)); }
static float dot3(v3 a, v3 b) { return a.r * b.r + a.g * b.g + a.b * b.b; }
static v3 add(v3 a, v3 b) { return mk(a.r + b.r, a.g + b.g, a.b + b.b); }
static v3 sub(v3 a, v3 b) { return mk(a.r - b.r, a.g - b.g, a.b - b.b); }
static v3 mul(v3 a, v3 b) { return mk(a.r * b.r, a.g * b.g, a.b * b.b); }
static v3 scl(v3 a, float s) { return mk(a.r * s, a.g * s, a.b * s); }
static v3 spl(float s) { return mk(s, s, s); }
static v3 mixv(v3 a, v3 b, float t) { return add(a, scl(sub(b, a), t)); }
static float maxc(v3 c) { return fmaxf(c.r, fmaxf(c.g, c.b)); }
static float minc(v3 c) { return fminf(c.r, fminf(c.g, c.b)); }
static const v3 LUMA709 = { 0.2126f, 0.7152f, 0.0722f };

static v3 ref_levels_plus(v3 c)
{
	return sat3(scl(sub(c, spl(0.02f)), 1.0f / 0.96f));
}

static v3 ref_curves(v3 c)
{
	float l = dot3(LUMA709, c);
	v3 chroma = sub(c, spl(l));
	float x = l * (l * (1.5f - l) + 0.5f);
	x = l + (x - l) * 1.3f;
	return add(spl(x), chroma);
}

static v3 ref_vibrance(v3 c)
{
	float l = dot3(mk(0.212656f, 0.715158f, 0.072186f), c);
	float s = maxc(c) - minc(c);
	return mixv(spl(l), c, 1.0f + 0.15f * (1.0f - s));
}

static v3 ref_colourfulness(v3 c0)
{
	const v3 coeff = { 0.2558f, 0.6511f, 0.0931f };
	float luma = sqrtf(dot3(sat3(mul(c0, mk(fabsf(c0.r), fabsf(c0.g), fabsf(c0.b)))), coeff));
	c0 = sat3(c0);
	v3 dl = sub(c0, spl(luma));
	v3 cd = sub(scl(dl, 1.4f), dl);
	v3 t = add(scl(cd, 1.2f), c0);
	v3 rlc = sub(mk(fminf(fmaxf(t.r, -0.0001f), 1.0001f), fminf(fmaxf(t.g, -0.0001f), 1.0001f), fminf(fmaxf(t.b, -0.0001f), 1.0001f)), c0);
	float poslim = (1.0002f - luma) / (fabsf(maxc(dl)) + 0.0001f);
	float neglim = (luma + 0.0002f) / (fabsf(minc(dl)) + 0.0001f);
	v3 dmax = sub(scl(dl, fminf(fminf(poslim, neglim), 32.0f)), dl);
	float *pc = &cd.r;
	const float *pm = &dmax.r, *pr = &rlc.r;
	for (int i = 0; i < 3; i++) {
		float s = 0.7f * sqrtf(fabsf(pm[i])) + 0.3f * sqrtf(fabsf(pr[i]));
		s = fmaxf(s * s, 1e-7f);
		pc[i] = pc[i] * s / sqrtf(s * s + pc[i] * pc[i]);
	}
	return add(c0, cd);
}

static v3 ref_technicolor2(v3 color)
{
	color = sat3(color);
	v3 temp = sub(spl(1), color);
	v3 target = mk(temp.g, temp.r, temp.g), target2 = mk(temp.b, temp.b, temp.r);
	v3 temp2 = mul(mul(color, target), target2);
	temp = scl(temp2, 0.2f);
	target = mk(temp.g, temp.r, temp.g);
	target2 = mk(temp.b, temp.b, temp.r);
	temp = add(sub(color, target), temp2);
	return sub(temp, target2);  // strength 1, saturation 1
}

static v3 ref_dpx(v3 in)
{
	static const float RGBm[3][3] = { { 2.6714711726599600f, -1.2672360578624100f, -0.4109956021722270f },
					  { -1.0251070293466400f, 1.9840911624108900f, 0.0439502493584124f },
					  { 0.0610009456429445f, -0.2236707508128630f, 1.1590210416706100f } };
	static const float XYZm[3][3] = { { 0.5003033835433160f, 0.3380975732227390f, 0.1645897795458570f },
					  { 0.2579688942747580f, 0.6761952591447060f, 0.0658358459823868f },
					  { 0.0234517888692628f, 0.1126992737203000f, 0.8668396731242010f } };
	const float cc[3] = { 0.36f, 0.36f, 0.34f };
	float b[3] = { in.r * 0.9f + 0.05f, in.g * 0.9f + 0.05f, in.b * 0.9f + 0.05f };
	float bt = 1.0f / (1.0f + expf(4.0f));
	for (int i = 0; i < 3; i++)
		b[i] = (1.0f / (1.0f + expf(-8.0f * (b[i] - cc[i])))) / (-2.0f * bt + 1.0f) + (-bt / (-2.0f * bt + 1.0f));
	float value = fmaxf(b[0], fmaxf(b[1], b[2]));
	float col[3], c0[3], c1[3];
	for (int i = 0; i < 3; i++)
		col[i] = powf(fabsf(b[i] / value), 1.0f / 2.5f) * value;
	for (int i = 0; i < 3; i++)
		c0[i] = XYZm[i][0] * col[0] + XYZm[i][1] * col[1] + XYZm[i][2] * col[2];
	float luma = c0[0] * 0.30f + c0[1] * 0.59f + c0[2] * 0.11f;
	for (int i = 0; i < 3; i++)
		c0[i] = -2.0f * luma + 3.0f * c0[i];
	for (int i = 0; i < 3; i++)
		c1[i] = RGBm[i][0] * c0[0] + RGBm[i][1] * c0[1] + RGBm[i][2] * c0[2];
	return mixv(in, mk(c1[0], c1[1], c1[2]), 0.2f);
}

static v3 ref_technicolor(v3 c)
{
	float k = 1.0f / (0.88f * 4.0f);
	float r = 1.05f * c.r * k + 0.62f * c.g * k;
	float g = 0.30f * c.r * k + 1.0f * c.g * k;
	float b = 1.0f * c.r * k + 1.05f * c.b * k;
	v3 R = add(spl(r), mk(0, 1.3f, 1)), G = add(spl(g), mk(1, 0, 1.05f)), B = add(spl(b), mk(1.6f, 1.6f, 0.05f));
	return mixv(c, mul(mul(R, G), B), 0.4f);
}

static v3 ref_bleach_bypass(v3 c)
{
	float l = dot3(c, LUMA709);
	v3 m = mixv(spl(l), c, 0.38f);
	v3 ct = mul(mul(m, m), sub(spl(3), scl(m, 2)));
	return mixv(c, sat3(mixv(m, ct, 0.68f)), 0.72f);
}

static v3 ref_sepia(v3 c) { return mixv(c, scl(mul(c, mk(0.55f, 0.43f, 0.42f)), 2.55f), 0.58f); }

static v3 ref_monochrome(v3 c) { return spl(dot3(mk(0.21f, 0.72f, 0.07f), c)); }

static v3 ref_noir(v3 c, float u, float v)
{
	float l = dot3(c, LUMA709);
	float m = sat((l - 0.5f) * 1.32f + 0.5f);
	float x = u * 2 - 1, y = v * 2 - 1;
	float vig = sat(1.0f - (x * x + y * y) * 0.18f);
	return sat3(scl(mk(1.02f, 1.0f, 0.96f), m * vig));
}

static float s2l(float c) { return c > 0.04045f ? powf((c + 0.055f) / 1.055f, 2.4f) : c / 12.92f; }
static float l2s(float c) { c = fmaxf(c, 0); return c > 0.0031308f ? 1.055f * powf(c, 1 / 2.4f) - 0.055f : c * 12.92f; }

static v3 ref_nostalgia(v3 c, float v, uint32_t h)
{
	static const float pal[16][3] = { { 0, 0, 0 }, { 255, 255, 255 }, { 136, 0, 0 }, { 170, 255, 238 }, { 204, 68, 204 },
					  { 0, 204, 85 }, { 0, 0, 170 }, { 238, 238, 119 }, { 221, 136, 85 }, { 102, 68, 0 },
					  { 255, 119, 119 }, { 51, 51, 51 }, { 119, 119, 119 }, { 170, 255, 102 }, { 0, 136, 255 },
					  { 187, 187, 187 } };
	v3 lin = mk(s2l(sat(c.r)), s2l(sat(c.g)), s2l(sat(c.b)));
	int best = 0;
	float bd = 1e9f;
	for (int i = 0; i < 16; i++) {
		v3 d = sub(lin, mk(pal[i][0] / 255, pal[i][1] / 255, pal[i][2] / 255));
		float dd = dot3(d, d);
		if (dd < bd) {
			bd = dd;
			best = i;
		}
	}
	float scan = v * (float)h * 0.5f;
	scan = scan - floorf(scan) + 0.5f;
	return mk(l2s(pal[best][0] / 255 * scan), l2s(pal[best][1] / 255 * scan), l2s(pal[best][2] / 255 * scan));
}

static v3 ref_hdr_flat(v3 c)
{
	// Flat image: all ring samples equal c.
	v3 bloom = scl(c, 0.005f * 8.0f);
	v3 hdr = scl(add(c, bloom), 0.87f - 0.793f);
	v3 bl = add(hdr, c);
	return add(mk(powf(fabsf(bl.r), 1.3f), powf(fabsf(bl.g), 1.3f), powf(fabsf(bl.b), 1.3f)), hdr);
}

// ---- GPU tests ----------------------------------------------------------------------------

static uint8_t q8(float x) { return (uint8_t)lrintf(sat(x) * 255.0f); }

// A smooth image covering many colours (no hard edges, so neighbourhood terms stay small).
static void fill_ramp(uint8_t *img, uint32_t w, uint32_t h)
{
	for (uint32_t y = 0; y < h; y++)
		for (uint32_t x = 0; x < w; x++) {
			float u = (x + 0.5f) / w, v = (y + 0.5f) / h;
			uint8_t *p = img + 4 * ((size_t)y * w + x);
			p[0] = q8(u);
			p[1] = q8(v);
			p[2] = q8(0.5f + 0.5f * sinf(6.2831853f * (u + v)));
			p[3] = 255;
		}
}

static void fill_flat(uint8_t *img, uint32_t w, uint32_t h, uint8_t r, uint8_t g, uint8_t b)
{
	for (size_t i = 0; i < (size_t)w * h; i++) {
		img[4 * i + 0] = r;
		img[4 * i + 1] = g;
		img[4 * i + 2] = b;
		img[4 * i + 3] = 255;
	}
}

typedef v3 (*ref_fn)(v3 c, float u, float v, uint32_t h);

static v3 r_levels(v3 c, float u, float v, uint32_t h) { (void)u; (void)v; (void)h; return ref_levels_plus(c); }
static v3 r_curves(v3 c, float u, float v, uint32_t h) { (void)u; (void)v; (void)h; return ref_curves(c); }
static v3 r_vibrance(v3 c, float u, float v, uint32_t h) { (void)u; (void)v; (void)h; return ref_vibrance(c); }
static v3 r_colourful(v3 c, float u, float v, uint32_t h) { (void)u; (void)v; (void)h; return ref_colourfulness(c); }
static v3 r_tech2(v3 c, float u, float v, uint32_t h) { (void)u; (void)v; (void)h; return ref_technicolor2(c); }
static v3 r_dpx(v3 c, float u, float v, uint32_t h) { (void)u; (void)v; (void)h; return ref_dpx(c); }
static v3 r_tech(v3 c, float u, float v, uint32_t h) { (void)u; (void)v; (void)h; return ref_technicolor(c); }
static v3 r_bleach(v3 c, float u, float v, uint32_t h) { (void)u; (void)v; (void)h; return ref_bleach_bypass(c); }
static v3 r_sepia(v3 c, float u, float v, uint32_t h) { (void)u; (void)v; (void)h; return ref_sepia(c); }
static v3 r_mono(v3 c, float u, float v, uint32_t h) { (void)u; (void)v; (void)h; return ref_monochrome(c); }
static v3 r_noir(v3 c, float u, float v, uint32_t h) { (void)h; return ref_noir(c, u, v); }
static v3 r_nostalgia(v3 c, float u, float v, uint32_t h) { (void)u; return ref_nostalgia(c, v, h); }

static void test_pointwise(post_env *e, const char *name, ref_fn ref, float tol)
{
	size_t n = (size_t)e->w * e->h;
	uint8_t *src = malloc(n * 4), *img = malloc(n * 4);
	fill_ramp(src, e->w, e->h);
	memcpy(img, src, n * 4);
	if (run_post(e, name, 0, img, NULL)) {
		CHECK(0, "%s: run failed", name);
		free(src);
		free(img);
		return;
	}
	float worst = 0;
	size_t bad = 0;
	for (uint32_t y = 0; y < e->h; y++)
		for (uint32_t x = 0; x < e->w; x++) {
			const uint8_t *s = src + 4 * ((size_t)y * e->w + x), *g = img + 4 * ((size_t)y * e->w + x);
			v3 c = mk(s[0] / 255.0f, s[1] / 255.0f, s[2] / 255.0f);
			v3 r = sat3(ref(c, (x + 0.5f) / e->w, (y + 0.5f) / e->h, e->h));
			float d = fmaxf(fabsf(r.r * 255 - g[0]), fmaxf(fabsf(r.g * 255 - g[1]), fabsf(r.b * 255 - g[2])));
			worst = fmaxf(worst, d);
			bad += d > tol;
			if (g[3] != s[3])
				bad++;
		}
	// Nostalgia snaps to a palette: a colour almost equidistant from two entries may round
	// either way on the GPU; allow a handful of such pixels.
	size_t allowed = !strcmp(name, "nostalgia") ? n / 500 : 0;
	printf("  %-14s max |gpu - cpu| = %.2f/255, %zu px over %.1f\n", name, worst, bad, tol);
	CHECK(bad <= allowed, "%s: %zu pixels differ from the CPU reference by more than %.1f/255", name, bad, tol);
	free(src);
	free(img);
}

// Flat image in, flat image out (within tol), for effects that only react to detail.
static void test_flat_identity(post_env *e, const char *spec, float tol)
{
	size_t n = (size_t)e->w * e->h;
	uint8_t *img = malloc(n * 4);
	fill_flat(img, e->w, e->h, 90, 140, 200);
	if (run_post(e, spec, 0.3f, img, NULL)) {
		CHECK(0, "%s: run failed", spec);
		free(img);
		return;
	}
	int worst = 0;
	for (size_t i = 0; i < n; i++) {
		worst = abs(img[4 * i] - 90) > worst ? abs(img[4 * i] - 90) : worst;
		worst = abs(img[4 * i + 1] - 140) > worst ? abs(img[4 * i + 1] - 140) : worst;
		worst = abs(img[4 * i + 2] - 200) > worst ? abs(img[4 * i + 2] - 200) : worst;
	}
	printf("  %-22s flat image: max change %d/255\n", spec, worst);
	CHECK(worst <= tol, "%s changes a flat image by %d/255", spec, worst);
	free(img);
}

static void test_hdr_flat(post_env *e)
{
	size_t n = (size_t)e->w * e->h;
	uint8_t *img = malloc(n * 4);
	fill_flat(img, e->w, e->h, 90, 140, 200);
	run_post(e, "hdr_look", 0, img, NULL);
	v3 r = sat3(ref_hdr_flat(mk(90 / 255.0f, 140 / 255.0f, 200 / 255.0f)));
	float d = fmaxf(fabsf(r.r * 255 - img[0]), fmaxf(fabsf(r.g * 255 - img[1]), fabsf(r.b * 255 - img[2])));
	printf("  %-14s flat: gpu (%d,%d,%d) cpu (%.1f,%.1f,%.1f)\n", "hdr_look", img[0], img[1], img[2], r.r * 255, r.g * 255, r.b * 255);
	CHECK(d <= 1.0f, "hdr_look flat differs by %.2f", d);
	free(img);
}

// Hard diagonal edge (1 px stairs): antialiasing must create intermediate values along it
// and leave pixels far from the edge alone.
static void test_aa(post_env *e, const char *spec)
{
	uint32_t w = e->w, h = e->h;
	size_t n = (size_t)w * h;
	uint8_t *img = malloc(n * 4), *src = calloc(n, 4);
	size_t mid_src = 0, mid_out = 0, far_changed = 0;
	for (uint32_t y = 0; y < h; y++)
		for (uint32_t x = 0; x < w; x++) {
			// Shallow slope (1 in 5): long stairs, the case SMAA and FXAA are built for.
			uint8_t v = (float)y > 0.2f * (float)x + 0.3f * (float)h ? 230 : 20;
			uint8_t *p = src + 4 * ((size_t)y * w + x);
			p[0] = p[1] = p[2] = v;
			p[3] = 255;
		}
	memcpy(img, src, n * 4);
	if (run_post(e, spec, 0, img, NULL)) {
		CHECK(0, "%s: run failed", spec);
		goto out;
	}
	for (uint32_t y = 2; y + 2 < h; y++)
		for (uint32_t x = 2; x + 2 < w; x++) {
			const uint8_t *s = src + 4 * ((size_t)y * w + x), *o = img + 4 * ((size_t)y * w + x);
			mid_src += s[1] > 30 && s[1] < 220;
			mid_out += o[1] > 30 && o[1] < 220;
			float edge_y = 0.2f * (float)x + 0.3f * (float)h;
			if (fabsf((float)y - edge_y) > 4 && o[1] != s[1])
				far_changed++;
		}
	printf("  %-6s stairs: %zu intermediate pixels (source %zu), %zu changed away from the edge\n", spec, mid_out, mid_src, far_changed);
	// 1-in-5 stairs: w / 5 steps; FXAA blends a couple of pixels at the good end of each.
	CHECK(mid_out > (size_t)w / 4, "%s does not smooth a stair edge (%zu intermediate pixels)", spec, mid_out);
	CHECK(far_changed == 0, "%s changes %zu pixels away from the edge", spec, far_changed);
out:
	free(img);
	free(src);
}

// Vertical step edge: sharpening must increase local contrast next to it.
static void test_sharpen(post_env *e, const char *spec)
{
	uint32_t w = e->w, h = e->h;
	size_t n = (size_t)w * h;
	uint8_t *img = malloc(n * 4);
	// Soft step (a few pixels wide) at the centre column.
	for (uint32_t y = 0; y < h; y++)
		for (uint32_t x = 0; x < w; x++) {
			float t = sat(((float)x - w / 2.0f) / 4.0f + 0.5f);
			uint8_t *p = img + 4 * ((size_t)y * w + x);
			p[0] = p[1] = p[2] = q8(0.3f + 0.4f * t);
			p[3] = 255;
		}
	uint8_t before_lo = img[4 * ((size_t)(h / 2) * w + w / 2 - 2) + 1], before_hi = img[4 * ((size_t)(h / 2) * w + w / 2 + 2) + 1];
	if (run_post(e, spec, 0, img, NULL)) {
		CHECK(0, "%s: run failed", spec);
		free(img);
		return;
	}
	uint8_t lo = img[4 * ((size_t)(h / 2) * w + w / 2 - 2) + 1], hi = img[4 * ((size_t)(h / 2) * w + w / 2 + 2) + 1];
	printf("  %-12s step: %d..%d -> %d..%d\n", spec, before_lo, before_hi, lo, hi);
	CHECK(hi - lo > before_hi - before_lo, "%s does not sharpen a soft edge", spec);
	free(img);
}

static void test_detail(post_env *e)
{
	size_t n = (size_t)e->w * e->h;
	uint8_t *src = malloc(n*4), *out = malloc(n*4);
	const uint8_t profile[] = {65, 65, 80, 110, 145, 175, 190, 190};
	for (uint32_t y = 0; y < e->h; y++)
		for (uint32_t x = 0; x < e->w; x++) {
			int j = (int)x - (int)e->w/2 + 4;
			uint8_t v = profile[j < 0 ? 0 : j > 7 ? 7 : j];
			size_t i = (size_t)y*e->w+x;
			src[4*i] = src[4*i+1] = src[4*i+2] = v; src[4*i+3] = (uint8_t)(i%256);
		}
	memcpy(out, src, n*4);
	CHECK(!run_post(e, "detail=0", 0, out, NULL) && !memcmp(src, out, n*4), "detail=0 byte-exact RGBA bypass");
	CHECK(!run_post(e, "detail=1", 0, out, NULL), "detail dispatch");
	size_t m = (size_t)(e->h/2)*e->w + e->w/2;
	CHECK(out[4*m]-out[4*(m-1)] > src[4*m]-src[4*(m-1)], "detail steepens soft edge interior");
	for (size_t i=0; i<n; i++) {
		// Revised contract: bounded excursion (0.025 encoded units), not zero ringing.
		CHECK(out[4*i] >= 58 && out[4*i] <= 197, "detail exceeds bounded excursion at %zu", i);
		CHECK(out[4*i+3] == src[4*i+3], "detail changes alpha at %zu", i);
	}
	// Regression: a constant blue channel used to cancel sharpening in red/green.
	for (size_t i=0; i<n; i++) src[4*i+2] = 0;
	memcpy(out, src, n*4);
	CHECK(!run_post(e, "detail=1", 0, out, NULL), "constant-channel detail dispatch");
	CHECK(out[4*m]-out[4*(m-1)] > src[4*m]-src[4*(m-1)], "constant blue must not suppress red contour");
	for (size_t i=0; i<n; i++) CHECK(out[4*i+2] == 0, "constant channel changed");
	// Already hard boundaries must not acquire ringing. Flat black/white must stay finite.
	for (size_t i=0; i<n; i++)
		src[4*i] = src[4*i+1] = src[4*i+2] = i % e->w < e->w/2 ? 0 : 255;
	memcpy(out, src, n*4);
	CHECK(!run_post(e, "detail=1", 0, out, NULL) && !memcmp(src, out, n*4), "hard black/white edge unchanged");
    // A hard 2:1 diagonal must acquire bounded fractional coverage, while
    // the constant blue channel and alpha remain untouched.
    for(uint32_t y=0;y<e->h;y++)for(uint32_t x=0;x<e->w;x++){
        size_t j=(size_t)y*e->w+x;
        uint8_t v=(2*(int)x+(int)y >= (int)e->w+(int)e->h/2)?255:0;
        src[4*j]=src[4*j+1]=v;src[4*j+2]=73;src[4*j+3]=255;
    }
    memcpy(out,src,n*4);
    CHECK(!run_post(e,"detail=1",0,out,NULL),"detail diagonal dispatch");
    size_t coverage=0;
    for(size_t j=0;j<n;j++){
        coverage+=out[4*j]>0 && out[4*j]<255;
        CHECK(out[4*j+2]==73 && out[4*j+3]==255,"detail diagonal constant channel/alpha");
    }
    printf("  Focus diagonal fractional coverage pixels %zu\n",coverage);
    CHECK(coverage>0,"Focus diagonal operator must create fractional coverage");
	free(src); free(out);
}

static void test_finish(post_env *e)
{
	uint32_t w = e->w, h = e->h;
	size_t n = (size_t)w * h;
	uint8_t *img = malloc(n * 4), *img2 = malloc(n * 4);
	fill_flat(img, w, h, 160, 160, 160);
	run_post(e, "vignette", 0, img, NULL);
	int centre = img[4 * ((size_t)(h / 2) * w + w / 2)], corner = img[0];
	printf("  vignette: centre %d, corner %d (input 160)\n", centre, corner);
	CHECK(abs(centre - 160) <= 1 && corner < centre - 20, "vignette: centre kept, corners darker");

	// Dark grey: with signal-to-noise 6 the grain is strongest in the shadows.
	fill_flat(img, w, h, 40, 40, 40);
	fill_flat(img2, w, h, 40, 40, 40);
	run_post(e, "film_grain", 0.1f, img, NULL);
	run_post(e, "film_grain", 0.6f, img2, NULL);
	double mean = 0;
	size_t diff = 0;
	for (size_t i = 0; i < n; i++) {
		mean += img[4 * i];
		diff += img[4 * i] != img2[4 * i];
	}
	mean /= (double)n;
	printf("  film_grain: mean %.1f (input 40), %.0f%% of pixels differ between two phases\n", mean, 100.0 * diff / n);
	CHECK(fabs(mean - 40) < 3, "film grain shifts the mean brightness to %.1f", mean);
	CHECK(diff > n / 2, "film grain does not move between frames");
	free(img);
	free(img2);
}

// Presets the plugin offers (GFG Extreme filter presets).
static const struct { const char *name, *spec; } PRESETS[] = {
	{ "sharp", "cas=0.5" },
	{ "vivid", "vibrance,cas=0.35" },
	{ "hdr", "hdr_look,cas=0.3" },
	{ "cinema", "technicolor2,vignette" },
	{ "noir", "noir,film_grain" },
	{ "retro", "nostalgia,vignette" },
	{ "smooth", "cas=0.3,smaa" },
	{ "everything", "deband,hdr_look,clarity,cartoon,levels_plus,curves,vibrance,colourfulness,technicolor2,dpx,technicolor,"
			"bleach_bypass,sepia,noir,monochrome,nostalgia,dls=0.5:0.17,smaa,chromatic_aberration,vignette,film_grain" },
};


static void test_sr_inverse(kfg_vk *vk)
{
    post_env e={0};
    e.vk=vk; e.w=e.h=16;
    VkFormat fmt=kfg_vk_format(KFG_FORMAT_RGBA8);
    if (kfg_vk_image_create(vk,&e.in,fmt,16,16) ||
        kfg_vk_image_create(vk,&e.post[0],fmt,16,16) ||
        kfg_vk_image_create(vk,&e.post[1],fmt,20,20)) {
        CHECK(0,"SR inverse image allocation");
        goto cleanup;
    }
    uint8_t raw[16*16*4], prior[16*16*4], out[20*20*4];
    kfg_plan plan={0};
    kfg_pass *p=kfg_plan_add(&plan,KFG_SHADER_SR_INVERSE,kfg_ref(KFG_ROLE_POST,1,0),"SR inverse");
    p->nslots=2;
    p->slots[0]=kfg_ref(KFG_ROLE_POST_IN,0,0);
    p->slots[1]=kfg_ref(KFG_ROLE_POST,0,0);
    p->nearest_mask=3;
    p->params.level=KFG_POST_SR_INVERSE;
    p->params.dst_size[0]=p->params.dst_size[1]=20;
    p->params.src_size[0]=p->params.src_size[1]=16;
    p->groups[0]=p->groups[1]=4;
    for(int mode=0;mode<3;mode++) {
        fill_flat(raw,16,16,mode?128:96,mode?128:96,mode?128:96);
        fill_flat(prior,16,16,96,96,96);
        if(mode==2) raw[3]=0;
        if(kfg_vk_upload_rgba8(vk,&e.in,raw)||kfg_vk_upload_rgba8(vk,&e.post[0],prior)) {
            CHECK(0,"SR inverse upload"); break;
        }
        kfg_vk_begin(vk);
        if(kfg_vk_record(vk,&plan,resolve,&e)||kfg_vk_submit_wait(vk)||kfg_vk_download_rgba8(vk,&e.post[1],out)) {
            CHECK(0,"SR inverse GPU dispatch"); break;
        }
        int lo=255,hi=0;
        for(int i=0;i<20*20;i++) {
            int c=out[4*i];
            if(c<lo)lo=c;
            if(c>hi)hi=c;
            CHECK(out[4*i+3]==255,"SR inverse preserves alpha");
            if(mode==0) CHECK(abs(c-96)<=1,"SR inverse flat identity");
            if(mode==2 && i%20<5 && i/20<5) CHECK(abs(c-96)<=1,"SR inverse rejects nonopaque tile");
        }
        if(mode==1) CHECK(lo>96 && hi<=135,"SR inverse measured correction (%d..%d)",lo,hi);
        printf("  SR inverse mode %d: range %d..%d\n",mode,lo,hi);
    }
cleanup:
    kfg_vk_image_destroy(vk,&e.in);
    kfg_vk_image_destroy(vk,&e.post[0]);
    kfg_vk_image_destroy(vk,&e.post[1]);
}


typedef struct sr4_test_env { kfg_vk_image src[12],out,cache; } sr4_test_env;
static const kfg_vk_image *sr4_resolve(void *user,kfg_image_ref r)
{
    sr4_test_env *e=user;
    return r.role==KFG_ROLE_COLOR&&r.ring<12?&e->src[r.ring]:
           r.role==KFG_ROLE_OUTPUT?&e->out:r.role==KFG_ROLE_POST?&e->cache:NULL;
}
static float sr4_test_box(float a,float b,float pix)
{
    return fmaxf(0.0f,fminf(b,pix+1.0f)-fmaxf(a,pix));
}
static void test_sr_inverse4(kfg_vk *vk)
{
    sr4_test_env e={0};
    VkFormat rgba=kfg_vk_format(KFG_FORMAT_RGBA8), half=kfg_vk_format(KFG_FORMAT_RGBA16F);
    enum { W=32,H=32,OW=40,OH=40 };
    int ok=1;
    for(int i=0;i<12;i++)
        if(kfg_vk_image_create(vk,&e.src[i],i<6?rgba:half,i<6?W:i<9?W/4:1,i<6?H:i<9?H/4:1)) { ok=0;break; }
    if(!ok||kfg_vk_image_create(vk,&e.out,rgba,OW,OH)||kfg_vk_image_create(vk,&e.cache,kfg_vk_format(KFG_FORMAT_R8),OW,OH)) { CHECK(0,"SR4 image allocation");goto cleanup; }
    float gt[OW*OH];
    uint8_t raw[4][W*H*4], out[OW*OH*4],fallback[OW*OH*4],direct[OW*OH*4];
    const int sx[4]={0,1,0,1},sy[4]={0,0,1,1};
    for(int y=0;y<OH;y++) for(int x=0;x<OW;x++)
        gt[y*OW+x]=0.5f+0.19f*sinf(1.65f*x+0.23f*y)+0.16f*cosf(1.4f*y-0.3f*x);
    for(int f=0;f<4;f++) for(int y=0;y<H;y++) for(int x=0;x<W;x++) {
        float a=x*1.25f-sx[f],b=y*1.25f-sy[f],v=0;
        for(int yy=(int)floorf(b);yy<=(int)floorf(b+1.25f);yy++)
            for(int xx=(int)floorf(a);xx<=(int)floorf(a+1.25f);xx++) {
                int px=xx<0?0:xx>=OW?OW-1:xx,py=yy<0?0:yy>=OH?OH-1:yy;
                v+=gt[py*OW+px]*sr4_test_box(a,a+1.25f,xx)*sr4_test_box(b,b+1.25f,yy)*0.64f;
            }
        int j=4*(y*W+x);
        raw[f][j]=raw[f][j+1]=raw[f][j+2]=(uint8_t)lroundf(v*255.0f);raw[f][j+3]=255;
    }
    for(int i=0;i<6;i++) if(kfg_vk_upload_rgba8(vk,&e.src[i],raw[i<2?0:i-2])) ok=0;
    // Half-float +/-0.8 source pixels = one HR pixel; each pair stores
    // older->newer in xy and newer->older in zw.
    for(int f=0;f<3;f++) {
        int dx=sx[f+1]-sx[f],dy=sy[f+1]-sy[f];
        uint16_t flow[(W/4)*(H/4)*4];
        for(int i=0;i<(W/4)*(H/4);i++) {
            flow[4*i]=dx>0?0xba66:dx<0?0x3a66:0;
            flow[4*i+1]=dy>0?0xba66:dy<0?0x3a66:0;
            flow[4*i+2]=dx>0?0x3a66:dx<0?0xba66:0;
            flow[4*i+3]=dy>0?0x3a66:dy<0?0xba66:0;
        }
        if(kfg_vk_upload_raw(vk,&e.src[6+f],flow,sizeof(flow)))ok=0;
    }
    if(!ok) { CHECK(0,"SR4 upload");goto cleanup; }
    kfg_plan plan={0};
    kfg_pass *p=kfg_plan_add(&plan,KFG_SHADER_SR_INVERSE,kfg_ref(KFG_ROLE_OUTPUT,0,0),"SR4 inverse");
    p->nslots=12;
    for(int i=0;i<12;i++)p->slots[i]=kfg_ref(KFG_ROLE_COLOR,i,0);
    p->nearest_mask=(7u<<9);
    p->params.level=KFG_POST_SR_INVERSE4;
    p->params.dst_size[0]=OW;p->params.dst_size[1]=OH;
    p->params.src_size[0]=W;p->params.src_size[1]=H;
    p->params.t=1.0f;p->params.flags=0;p->params.radius=1; // exact registration test only
    p->groups[0]=OW/5;p->groups[1]=OH/5;
    for(int mode=0;mode<3;mode++) {
        // mode 0: a scene cut forces spatial reference; mode 1: four exact
        // positions; mode 2: runtime registration/rejection path.
        uint16_t stats[4]={mode==0?0x3c00:0,0,0,0};
        for(int i=9;i<12;i++) if(kfg_vk_upload_raw(vk,&e.src[i],stats,sizeof(stats)))ok=0;
        p->params.radius=mode==2?0:1;
        kfg_vk_begin(vk);
        if(!ok||kfg_vk_record(vk,&plan,sr4_resolve,&e)||kfg_vk_submit_wait(vk)||
           kfg_vk_download_rgba8(vk,&e.out,out)) { CHECK(0,"SR4 dispatch");break; }
        if(mode==0) memcpy(fallback,out,sizeof(out));
        double err=0,base=0;
        for(int y=5;y<OH-5;y++)for(int x=5;x<OW-5;x++) {
            int i=y*OW+x;float d=out[4*i]/255.0f-gt[i],b=fallback[4*i]/255.0f-gt[i];
            err+=d*d;base+=b*b;
            CHECK(out[4*i+3]==255,"SR4 alpha");
        }
        printf("  SR4 mode %d: SSE %.6f spatial %.6f\n",mode,err,base);
        if(mode==1) { CHECK(err<base*0.9,"four measured lattices must improve over cut fallback");memcpy(direct,out,sizeof(out)); }
        if(mode==2) CHECK(err<base*1.25,"SR4 registration must not substantially worsen reference");
    }
    // Real-anchor cache plus inexpensive output merge must reproduce the
    // direct four-frame inverse to within the 8-bit cache quantization.
    if(ok) {
        p->dst=kfg_ref(KFG_ROLE_POST,0,0);
        p->params.level=KFG_POST_SR_CACHE;p->params.radius=1;
        kfg_pass *m=kfg_plan_add(&plan,KFG_SHADER_SR_MERGE,kfg_ref(KFG_ROLE_OUTPUT,0,0),"SR cached merge");
        m->nslots=2;m->slots[0]=kfg_ref(KFG_ROLE_COLOR,1,0);m->slots[1]=kfg_ref(KFG_ROLE_POST,0,0);
        m->params.dst_size[0]=OW;m->params.dst_size[1]=OH;
        m->params.src_size[0]=W;m->params.src_size[1]=H;
        m->params.flags=1;m->params.t=1.0f;m->groups[0]=(OW+7)/8;m->groups[1]=(OH+7)/8;
        kfg_vk_begin(vk);
        if(kfg_vk_record(vk,&plan,sr4_resolve,&e)||kfg_vk_submit_wait(vk)||
           kfg_vk_download_rgba8(vk,&e.out,out)) CHECK(0,"SR cache/merge dispatch");
        else {
            int maxdiff=0;
            for(int i=0;i<OW*OH*4;i++) {int d=abs((int)out[i]-(int)direct[i]);if(d>maxdiff)maxdiff=d;}
            printf("  SR cache/merge max code difference %d\n",maxdiff);
            CHECK(maxdiff<=2,"cached real output differs from direct inverse");
        }
    }
cleanup:
    for(int i=0;i<12;i++)kfg_vk_image_destroy(vk,&e.src[i]);
    kfg_vk_image_destroy(vk,&e.out);
    kfg_vk_image_destroy(vk,&e.cache);
}



static void test_sr_cascade(kfg_vk *vk)
{
    sr4_test_env e={0};
    enum { W=64,N=80 };
    uint8_t raw[W*W*4],out[N*N*4],saved[N*N*4],full[N*N*4];
    VkFormat fmt=kfg_vk_format(KFG_FORMAT_RGBA8);
    if(kfg_vk_image_create(vk,&e.src[0],fmt,W,W)||kfg_vk_image_create(vk,&e.out,fmt,N,N)) {
        CHECK(0,"SR8 allocation");goto cleanup;
    }
    // 16-periodic input: inner aligned workgroups must agree to one code value,
    // regardless of their tile coordinates. Full opaque and alpha tests below.
    for(int y=0;y<W;y++)for(int x=0;x<W;x++){
        int j=4*(y*W+x);
        int l=(int)lroundf(128+44*sinf(.3926990817f*(x%16)+.7853981634f*(y%16))+22*cosf(1.1780972451f*(y%16)));
        raw[j]=raw[j+1]=raw[j+2]=(uint8_t)l;raw[j+3]=255;
    }
    if(kfg_vk_upload_rgba8(vk,&e.src[0],raw)) {CHECK(0,"SR8 upload");goto cleanup;}
    kfg_plan plan={0};
    kfg_pass *p=kfg_plan_add(&plan,KFG_SHADER_SR_MERGE,kfg_ref(KFG_ROLE_OUTPUT,0,0),"stochastic spatial cascade");
    p->nslots=1;p->slots[0]=kfg_ref(KFG_ROLE_COLOR,0,0);
    p->params.level=8;p->params.dst_size[0]=p->params.dst_size[1]=N;
    p->params.src_size[0]=p->params.src_size[1]=W;
    p->groups[0]=p->groups[1]=N/20;
    for(int m=0;m<7;m++) {
        int mode=m<4?m:m==4?11:m==5?3:19;
        p->params.flags=mode;
        kfg_vk_begin(vk);
        if(kfg_vk_record(vk,&plan,sr4_resolve,&e)||kfg_vk_submit_wait(vk)||kfg_vk_download_rgba8(vk,&e.out,out)) {
            CHECK(0,"SR8 dispatch");goto cleanup;
        }
        for(int j=0;j<N*N;j++)CHECK(out[4*j+3]==255,"SR8 alpha");
        if(m>0&&m<5) {
            unsigned long delta=0;
            for(int j=0;j<N*N;j++)delta+=abs((int)out[4*j]-(int)saved[4*j]);
            printf("  SR8 stage/ablation %d mean code difference %.5f\n",m,(double)delta/(N*N));
            CHECK(delta>0,"SR8 stage or noise ablation must change actual output");
        }
        if(m==3) {
            memcpy(full,out,sizeof(out));
            int md=0;
            for(int y=20;y<40;y++)for(int x=20;x<40;x++){
                int d=abs((int)out[4*(y*N+x)]-(int)out[4*(y*N+x+20)]);
                if(d>md)md=d;
                d=abs((int)out[4*(y*N+x)]-(int)out[4*((y+20)*N+x)]);
                if(d>md)md=d;
            }
            printf("  SR8 interior periodic tile difference %d\n",md);
            CHECK(md<=1,"SR8 tile seams or coordinate-dependent noise");
        }
        if(m==5)CHECK(!memcmp(out,full,sizeof(out)),"SR8 deterministic replay");
        if(m==6)CHECK(memcmp(out,full,sizeof(out))!=0,"SR8 edge AA ablation must change actual output");
        memcpy(saved,out,sizeof(out));
    }
    for(int alpha=0;alpha<2;alpha++){
        for(int j=0;j<W*W;j++){raw[4*j]=73;raw[4*j+1]=111;raw[4*j+2]=193;raw[4*j+3]=alpha?128:255;}
        if(kfg_vk_upload_rgba8(vk,&e.src[0],raw)){CHECK(0,"SR8 constant upload");goto cleanup;}
        kfg_vk_begin(vk);
        if(kfg_vk_record(vk,&plan,sr4_resolve,&e)||kfg_vk_submit_wait(vk)||kfg_vk_download_rgba8(vk,&e.out,out))CHECK(0,"SR8 constant dispatch");
        else for(int j=0;j<N*N;j++)for(int c=0;c<4;c++)CHECK(out[4*j+c]==raw[c],"SR8 flat/alpha preservation");
    }
cleanup:
    kfg_vk_image_destroy(vk,&e.src[0]);kfg_vk_image_destroy(vk,&e.out);
}


// Direct generator must write all 25 phases, preserve flat RGB and alpha,
// agree on translated periodic content and match the trained luma model.
static const float detail_weights[9][68]={
{
    0.01497427f,-0.02510229f,0.03102858f,-0.00122058f,0.01326430f,-0.00476142f,-0.01572671f,-0.01046418f,
    -0.10583730f,-0.00082164f,-0.03291428f,-0.00300904f,0.03099229f,-0.12128675f,-0.16150179f,0.05192425f,
    0.01390769f,0.00740415f,0.02247490f,-0.01894429f,0.08771801f,-0.01221779f,0.02013191f,0.00342988f,
    -0.01108416f,-0.02224124f,-0.01061934f,0.01333921f,-0.01657974f,-0.00530401f,0.01383544f,-0.01614858f,
    0.00480520f,0.01945014f,-0.00017252f,-0.00107371f,-0.02940465f,-0.00656701f,-0.03037514f,0.00556925f,
    0.09530319f,0.00000000f,-0.03963307f,0.02082682f,-0.04011065f,0.10371346f,-0.04710956f,-0.00655935f,
    -0.00021828f,-0.01887008f,0.03126525f,-0.00861865f,0.05617431f,-0.01520999f,-0.00213542f,-0.00351353f,
    -0.02550244f,0.00000000f,0.07148381f,-0.00319798f,0.00219375f,0.06386610f,-0.10543220f,-0.00338750f,
    -0.02725975f,0.02726641f,0.00713009f,-0.01380138f
},
{
    0.01015986f,-0.02937429f,0.03119982f,0.01934254f,-0.00842329f,-0.00149922f,-0.00351506f,-0.02882472f,
    -0.07353931f,-0.03063078f,-0.04020079f,0.00422499f,0.02846136f,-0.13857790f,-0.09180258f,0.29943891f,
    -0.04144581f,0.00404611f,0.02718344f,-0.02783381f,0.07275491f,0.03373164f,0.00230771f,0.02402737f,
    -0.01200076f,-0.03129467f,0.00067789f,0.01649117f,-0.02440167f,-0.01255799f,0.02190739f,-0.03542481f,
    0.01780587f,0.02952952f,-0.02322887f,0.01259799f,-0.03820428f,0.00023671f,-0.02647696f,-0.01792123f,
    0.11502302f,0.00000000f,-0.09633246f,0.09559575f,0.00146688f,0.05590983f,-0.01662106f,-0.00550661f,
    -0.03516275f,0.01845852f,0.03995992f,-0.02882694f,0.07301791f,-0.08325674f,0.06043618f,-0.04129030f,
    -0.00635433f,0.00000000f,0.08898600f,-0.01644165f,-0.04350281f,0.17505585f,-0.17815554f,0.03293499f,
    -0.03259580f,0.04412533f,-0.02685180f,-0.00422080f
},
{
    0.00842870f,-0.02352611f,0.02486442f,0.03045386f,-0.01902263f,0.00123208f,-0.00148523f,-0.03784413f,
    -0.05384167f,-0.04854686f,-0.04158578f,0.00618326f,0.01695912f,-0.10741437f,-0.06021801f,0.60798254f,
    -0.09861870f,0.01799175f,0.02981800f,-0.01117282f,0.04394649f,0.05406246f,-0.01267716f,0.02786603f,
    -0.01585689f,-0.03307360f,0.01483570f,0.01990076f,-0.03548743f,-0.00776259f,0.02066861f,-0.03608630f,
    0.03251812f,0.01829293f,-0.03298360f,0.01660253f,-0.03436679f,-0.01215145f,-0.00276051f,-0.03403971f,
    0.12321873f,0.00000000f,-0.10013996f,0.12291133f,0.01152173f,0.01982512f,0.01823234f,-0.00007826f,
    -0.04232280f,0.02876213f,0.05558245f,-0.05428505f,0.07690464f,-0.09066147f,0.08540715f,-0.05973915f,
    0.00004894f,0.00000000f,0.08036966f,-0.00915428f,-0.04473717f,0.21134203f,-0.21271550f,0.05208415f,
    -0.01612281f,0.04016822f,-0.05076168f,0.01600371f
},
{
    0.02540329f,-0.01992241f,0.03436905f,0.00437527f,0.02112228f,-0.00371317f,-0.04148221f,-0.02964792f,
    -0.12472762f,-0.02609878f,-0.04530306f,-0.01642673f,0.05375725f,-0.09750241f,-0.15310098f,0.05342640f,
    0.01128724f,0.01264781f,0.03051483f,-0.03151224f,0.34753349f,0.00964763f,0.02683465f,0.00468427f,
    -0.03462648f,-0.03152552f,-0.05662138f,0.00518518f,-0.04420194f,-0.01372290f,0.01974096f,-0.01072201f,
    0.01869360f,0.01438574f,0.01203048f,0.00241891f,-0.04976454f,0.00599140f,-0.06345405f,0.02847928f,
    0.09452239f,0.00000000f,-0.01865568f,0.02055051f,-0.02088231f,0.09081635f,-0.03318495f,-0.01864960f,
    -0.00577934f,-0.03726356f,0.01385185f,0.02072619f,0.08510175f,-0.00331267f,-0.06628000f,-0.01004514f,
    -0.10924446f,0.00000000f,0.19785610f,0.00257549f,0.10175786f,0.08676312f,-0.20087939f,-0.01877387f,
    -0.07520825f,0.01913975f,0.05224618f,0.00373884f
},
{
    0.01541121f,-0.02329948f,0.03694346f,0.01986556f,0.00689795f,-0.00109138f,-0.01907103f,-0.05186517f,
    -0.09627745f,-0.03136525f,-0.06357493f,-0.01130438f,0.04099146f,-0.11003868f,-0.08813487f,0.25632925f,
    -0.03435142f,0.01371355f,0.02963858f,-0.04758899f,0.29717831f,0.09726383f,0.00311320f,0.02804698f,
    -0.02417572f,-0.05125860f,-0.03037696f,-0.00453001f,-0.05143254f,-0.02087690f,0.02673947f,-0.03343790f,
    0.02973992f,0.02929083f,-0.00821126f,0.01167582f,-0.04714894f,0.00567141f,-0.03116063f,-0.01215026f,
    0.10913586f,0.00000000f,-0.06196123f,0.09285551f,0.02387311f,0.03985458f,-0.02345591f,-0.00208095f,
    -0.02265682f,-0.00103664f,0.00598345f,-0.00448817f,0.08107725f,-0.03249315f,-0.02341080f,-0.04157246f,
    -0.02964881f,0.00000000f,0.24871279f,0.00251579f,0.01858397f,0.24266071f,-0.28507039f,0.01554651f,
    -0.07606964f,0.02460932f,0.01404318f,0.01559825f
},
{
    0.01149317f,-0.01307283f,0.02876535f,0.02956422f,-0.01010317f,0.00742772f,-0.01268598f,-0.06690156f,
    -0.06048009f,-0.06085638f,-0.06859248f,-0.01273920f,0.02920845f,-0.06887183f,-0.05852343f,0.52668915f,
    -0.07651032f,0.02309072f,0.02743355f,-0.02272523f,0.19642565f,0.18336940f,-0.01020410f,0.02765587f,
    -0.02447035f,-0.05234778f,-0.01841128f,-0.01169484f,-0.05485883f,-0.02066710f,0.02462466f,-0.02950539f,
    0.03205390f,0.03584105f,-0.03263334f,0.02467526f,-0.03788556f,-0.00199697f,-0.01073054f,-0.04817968f,
    0.11439169f,0.00000000f,-0.07149332f,0.13340628f,0.00694354f,0.03173186f,-0.00896401f,0.01022868f,
    -0.02686042f,0.01187503f,0.02193494f,-0.03059838f,0.06860086f,-0.02449601f,0.01516472f,-0.07295172f,
    0.00057514f,0.00000000f,0.25903142f,0.00072393f,-0.01166693f,0.31344028f,-0.30647202f,0.02643716f,
    -0.06137535f,0.03050544f,-0.03140170f,0.04764345f
},
{
    0.02877441f,-0.01537772f,0.02373282f,0.01159250f,0.02289530f,0.00014177f,-0.05916827f,-0.01703438f,
    -0.11712537f,0.00106193f,-0.06149297f,-0.01576871f,0.05070637f,-0.07084254f,-0.11281628f,0.02542140f,
    0.03089666f,0.01121475f,0.05794671f,-0.07184641f,0.67130139f,0.01126480f,0.03865391f,-0.00239424f,
    -0.06569220f,-0.01845057f,-0.11664032f,0.00240057f,-0.06771894f,-0.00605518f,0.03314566f,-0.01717914f,
    0.02288036f,0.01149811f,0.02415868f,-0.00448296f,-0.00483546f,-0.05429801f,0.00099788f,0.01406184f,
    0.02838466f,0.00000000f,-0.04477140f,0.00366226f,0.00762441f,0.07818855f,-0.04557589f,0.01324449f,
    -0.00073675f,-0.05951263f,-0.00428469f,0.01454216f,0.10378941f,-0.00947714f,-0.07729140f,-0.00390621f,
    -0.14794832f,0.00000000f,0.23575208f,0.01303944f,0.15370649f,0.08571195f,-0.24752440f,-0.01062912f,
    -0.11352492f,0.02023064f,0.07624179f,0.00810685f
},
{
    0.02680844f,-0.02571540f,0.03492136f,0.02347663f,0.00235827f,0.00868704f,-0.03642834f,-0.05070279f,
    -0.08742772f,-0.01955353f,-0.07509152f,-0.01562853f,0.04793516f,-0.08204717f,-0.06666835f,0.16848233f,
    -0.00364277f,0.01788524f,0.03274496f,-0.07451480f,0.54938514f,0.18850079f,-0.00205080f,0.01974402f,
    -0.02968004f,-0.05138424f,-0.07583742f,-0.01143734f,-0.07400685f,-0.02191911f,0.02305225f,-0.02538003f,
    0.03590219f,0.01995650f,0.00684320f,0.01002585f,-0.01782663f,-0.02575886f,-0.01862315f,-0.00853463f,
    0.04980824f,0.00000000f,-0.05442432f,0.04575039f,0.06400245f,-0.00114161f,-0.02889510f,0.03591142f,
    -0.02499309f,-0.01445811f,-0.00204634f,-0.00565917f,0.08681906f,-0.01757771f,-0.03567278f,-0.03406976f,
    -0.02746274f,0.00000000f,0.32685339f,-0.01741425f,0.04291914f,0.25427760f,-0.33102648f,0.00150443f,
    -0.08663702f,0.01219936f,0.03706214f,0.03582099f
},
{
    -0.02460076f,-0.01052226f,0.04644253f,0.02373771f,-0.04166668f,0.06200564f,0.03394802f,-0.05430028f,
    0.00615876f,-0.07792084f,-0.02783013f,-0.08835136f,-0.04997540f,-0.06026838f,-0.03367190f,0.41060791f,
    -0.05754202f,0.10786003f,0.10443036f,-0.05255461f,0.40617230f,0.31290089f,-0.06528410f,-0.03157508f,
    -0.08306160f,-0.03424364f,-0.07324615f,0.00311466f,-0.05440118f,0.01494353f,0.05715987f,-0.03522059f,
    0.01600056f,0.04894157f,-0.01729237f,-0.01414399f,0.07627957f,-0.10129563f,0.07820000f,-0.06869549f,
    -0.03456496f,0.00000000f,-0.23141398f,0.11987432f,0.11405414f,-0.23164711f,0.18743152f,-0.03826749f,
    -0.07188210f,0.08923430f,-0.10939778f,0.06392345f,0.05332681f,0.02414133f,0.08146740f,-0.09781180f,
    -0.05285726f,0.00000000f,0.26731439f,0.01728696f,-0.00075218f,0.26696725f,-0.28252949f,-0.06894760f,
    -0.09895619f,0.07886958f,0.02227380f,0.06411646f
}
};

static int phase_reference(const uint8_t *raw,int w,int x,int y)
{
    int tx=8*x+9, ty=8*y+9;
    int bx=tx/10-1, by=ty/10-1;
    int fx=tx%10, fy=ty%10;
    float v[36];
    for(int j=0;j<6;j++) for(int i=0;i<6;i++) {
        int sx=bx+(fx>5 ? 3-i : i-2);
        int sy=by+(fy>5 ? 3-j : j-2);
        sx=sx<0?0:sx>=w?w-1:sx;
        sy=sy<0?0:sy>=w?w-1:sy;
        v[j*6+i]=raw[4*(sy*w+sx)]/255.f;
    }
    int phase=((fy>5?10-fy:fy)/2)*3+(fx>5?10-fx:fx)/2;
    const float *weights=detail_weights[phase];
    float xx=0,yy=0,xy=0,base=v[14],value=base;
    for(int j=2;j<=3;j++) for(int i=2;i<=3;i++) {
        int k=j*6+i;
        float dx=v[k+1]-v[k-1],dy=v[k+6]-v[k-6];
        xx+=dx*dx; yy+=dy*dy; xy+=dx*dy;
    }
    for(int k=0;k<36;k++) value+=weights[k]*(v[k]-base);
    for(int j=0;j<4;j++) for(int i=0;i<4;i++) {
        int k=j*4+i;
        float slope=((xx-yy)*weights[36+k]+2*xy*weights[52+k])/(xx+yy+.0025f);
        value+=slope*(v[(j+1)*6+i+1]-base);
    }
    return (int)lroundf(255*fminf(1,fmaxf(0,value)));
}
static void test_pg2(kfg_vk *vk) {
    sr4_test_env e={0};
    enum { W=64,N=80 };
    uint8_t raw[W*W*4],out[N*N*4],base[N*N*4];
    VkFormat fmt=kfg_vk_format(KFG_FORMAT_RGBA8);
    if(kfg_vk_image_create(vk,&e.src[0],fmt,W,W)||kfg_vk_image_create(vk,&e.out,fmt,N,N)){CHECK(0,"PG2 allocation");goto cleanup;}
    kfg_plan plan={0};
    kfg_pass *p=kfg_plan_add(&plan,KFG_SHADER_SR_MERGE,kfg_ref(KFG_ROLE_OUTPUT,0,0),"PG2");
    p->nslots=1;p->slots[0]=kfg_ref(KFG_ROLE_COLOR,0,0);
    p->params.dst_size[0]=p->params.dst_size[1]=N;
    p->params.src_size[0]=p->params.src_size[1]=W;
    p->groups[0]=p->groups[1]=N/20;p->params.flags=3;
    for(int mode=0;mode<3;mode++){
        for(int y=0;y<W;y++)for(int x=0;x<W;x++){
            int i=4*(y*W+x);
            int l=(int)lroundf(128+44*sinf(.3926990817f*(x%16)+.7853981634f*(y%16))+22*cosf(1.1780972451f*(y%16)));
            raw[i]=mode?73:l;raw[i+1]=mode?111:l;raw[i+2]=mode?193:l;raw[i+3]=mode==2?128:255;
        }
        if(kfg_vk_upload_rgba8(vk,&e.src[0],raw)){CHECK(0,"PG2 upload");goto cleanup;}
        if(!mode){
            p->params.level=8;kfg_vk_begin(vk);
            if(kfg_vk_record(vk,&plan,sr4_resolve,&e)||kfg_vk_submit_wait(vk)||kfg_vk_download_rgba8(vk,&e.out,base)){CHECK(0,"PG2 SR8 baseline");goto cleanup;}
        }
        p->params.level=9;kfg_vk_begin(vk);
        if(kfg_vk_record(vk,&plan,sr4_resolve,&e)||kfg_vk_submit_wait(vk)||kfg_vk_download_rgba8(vk,&e.out,out)){CHECK(0,"PG2 dispatch");goto cleanup;}
        if(!mode){
            int md=0,period=0;unsigned long difference=0;
            for(int y=0;y<N;y++)for(int x=0;x<N;x++){
                int i=4*(y*N+x);int expected=phase_reference(raw,W,x,y);
                int d=abs(out[i]-expected);if(d>md)md=d;
                difference+=abs(out[i]-base[i]);
                CHECK(out[i+3]==255,"PG2 alpha");
                if(y>=20&&y<40&&x>=20&&x<40){int k=abs(out[i]-out[4*(y*N+x+20)]);if(k>period)period=k;}
            }
            printf("  PG2 CPU max code difference %d; periodic difference %d; SR8 mean delta %.5f\n",md,period,(double)difference/(N*N));
            CHECK(md<=2,"PG2 GPU/CPU parity");CHECK(period<=1,"PG2 periodic tile invariance");CHECK(difference>0,"PG2 must differ from SR8");
        }else for(int i=0;i<N*N;i++)for(int c=0;c<4;c++)CHECK(out[4*i+c]==raw[c],"PG2 flat/alpha");
    }
cleanup:
    kfg_vk_image_destroy(vk,&e.src[0]);kfg_vk_image_destroy(vk,&e.out);
}


static void test_pg21(kfg_vk *vk) {
    sr4_test_env e={0};
    enum { W=64,N=80 };
    uint8_t raw[W*W*4],out[N*N*4],base[N*N*4];
    VkFormat fmt=kfg_vk_format(KFG_FORMAT_RGBA8);
    if(kfg_vk_image_create(vk,&e.src[0],fmt,W,W)||kfg_vk_image_create(vk,&e.out,fmt,N,N)){CHECK(0,"PG21 allocation");goto cleanup;}
    kfg_plan plan={0};
    kfg_pass *p=kfg_plan_add(&plan,KFG_SHADER_SR_MERGE,kfg_ref(KFG_ROLE_OUTPUT,0,0),"PG21");
    p->nslots=1;p->slots[0]=kfg_ref(KFG_ROLE_COLOR,0,0);
    p->params.dst_size[0]=p->params.dst_size[1]=N;
    p->params.src_size[0]=p->params.src_size[1]=W;
    p->groups[0]=p->groups[1]=N/20;p->params.level=9;
    for(int mode=0;mode<5;mode++){
        for(int y=0;y<W;y++)for(int x=0;x<W;x++){
            int i=4*(y*W+x);
            int l=mode==0?(int)lroundf(128+30*sinf(.7853981634f*(x%16))+24*cosf(.7853981634f*(y%16))):
                  mode==3?(x<W/2?12:243):mode==4?(int)lroundf(12+3*x):110;
            raw[i]=mode==1?73:l;raw[i+1]=mode==1?111:l;raw[i+2]=mode==1?193:l;
            raw[i+3]=mode==2?128:255;
        }
        if(kfg_vk_upload_rgba8(vk,&e.src[0],raw)){CHECK(0,"PG21 upload");goto cleanup;}
        for(int strength=0;strength<=3;strength++){
            p->params.flags=3|(strength<<8);kfg_vk_begin(vk);
            if(kfg_vk_record(vk,&plan,sr4_resolve,&e)||kfg_vk_submit_wait(vk)||kfg_vk_download_rgba8(vk,&e.out,out)){CHECK(0,"PG21 dispatch");goto cleanup;}
            if(strength==0){memcpy(base,out,sizeof(out));continue;}
            unsigned long delta=0;int md=0,period=0;
            for(int y=0;y<N;y++)for(int x=0;x<N;x++){
                int i=4*(y*N+x);
                for(int c=0;c<3;c++){int d=abs(out[i+c]-base[i+c]);if(d>md)md=d;delta+=d;}
                CHECK(out[i+3]==base[i+3],"PG21 alpha");
                if(mode==0&&x>=20&&x<40&&y>=20&&y<40){
                    int d=abs(out[i]-out[4*(y*N+x+20)]);if(d>period)period=d;
                    d=abs(out[i]-out[4*((y+20)*N+x)]);if(d>period)period=d;
                }
            }
            printf("  PG21 mode %d strength %d max delta %d periodic %d mean delta %.5f\n",mode,strength,md,period,(double)delta/(3*N*N));
            CHECK(md<=(strength==1?8:strength==2?10:13),"PG21 bounded correction");
            if(mode==0){CHECK(delta>0,"PG21 changes texture");CHECK(period<=1,"PG21 periodic invariance");}
            if(mode==1||mode==2)CHECK(delta==0,"PG21 flat or nonopaque preservation");
            if(mode==3)CHECK(md<=1,"PG21 hard edge preservation");
            if(mode==4)CHECK(md<=1,"PG21 smooth ramp preservation");
        }
    }
cleanup:
    kfg_vk_image_destroy(vk,&e.src[0]);kfg_vk_image_destroy(vk,&e.out);
}

#include "kfg_post_batch.h"

int main(int argc, char **argv)
{
	const char *spv = "build";
	const char *batch = NULL;
	int w = 320, h = 200, bench = 0, bw = 1280, bh = 800;
	for (int i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "--spv") && i + 1 < argc) spv = argv[++i];
		else if (!strcmp(argv[i], "--batch") && i + 1 < argc) batch = argv[++i];
		else if (!strcmp(argv[i], "--bench") && i + 1 < argc) bench = atoi(argv[++i]);
		else if (!strcmp(argv[i], "--bench-size") && i + 1 < argc) sscanf(argv[++i], "%dx%d", &bw, &bh);
		else {
			fprintf(stderr, "usage: kfg_posttest [--spv DIR] [--bench N] [--bench-size WxH] [--batch FILE]\n");
			return 2;
		}
	}
	printf("parser and plan\n");
	test_parse();
	test_plan();

	kfg_vk vk;
	if (kfg_vk_init(&vk, spv, getenv("KFG_VALIDATION") != NULL)) {
		fprintf(stderr, "Vulkan init failed\n");
		return 1;
	}
	printf("device: %s (%s)\n", vk.device_name, vk.driver_info);
	if (batch) {
		int status = post_batch(&vk, batch);
		kfg_vk_destroy(&vk);
		return status || g_fail;
	}
	post_env e;
	if (env_init(&e, &vk, (uint32_t)w, (uint32_t)h)) {
		fprintf(stderr, "post images failed\n");
		return 1;
	}
	test_sr_inverse(&vk);
    test_sr_inverse4(&vk);
    test_sr_cascade(&vk);
    test_pg2(&vk);
    test_pg21(&vk);
	printf("colour looks against the CPU reference\n");
	const struct { const char *name; ref_fn fn; float tol; } PW[] = {
		{ "levels_plus", r_levels, 1.0f }, { "curves", r_curves, 1.0f }, { "vibrance", r_vibrance, 1.0f },
		{ "colourfulness", r_colourful, 1.0f }, { "technicolor2", r_tech2, 1.0f }, { "dpx", r_dpx, 1.0f },
		{ "technicolor", r_tech, 1.0f }, { "bleach_bypass", r_bleach, 1.0f }, { "sepia", r_sepia, 1.0f },
		{ "monochrome", r_mono, 1.0f }, { "noir", r_noir, 1.0f }, { "nostalgia", r_nostalgia, 1.0f },
	};
	for (size_t i = 0; i < sizeof(PW) / sizeof(PW[0]); i++)
		test_pointwise(&e, PW[i].name, PW[i].fn, PW[i].tol);
	test_hdr_flat(&e);

	printf("detail effects on a flat image\n");
	const char *flat[] = { "clarity", "cartoon", "deband", "cas=1", "dls=1:0.17", "detail=1", "detail=0", "fxaa", "smaa", "chromatic_aberration" };
	for (size_t i = 0; i < sizeof(flat) / sizeof(flat[0]); i++)
		test_flat_identity(&e, flat[i], !strcmp(flat[i], "deband") ? 1 : 0);

	printf("sharpening and antialiasing\n");
	test_sharpen(&e, "cas=0.5");
	test_sharpen(&e, "dls=0.5:0.17");
	test_detail(&e);
	test_aa(&e, "fxaa");
	test_aa(&e, "smaa");
	printf("finish\n");
	test_finish(&e);

	printf("chains\n");
	for (size_t i = 0; i < sizeof(PRESETS) / sizeof(PRESETS[0]); i++) {
		size_t n = (size_t)w * h;
		uint8_t *img = malloc(n * 4);
		fill_ramp(img, (uint32_t)w, (uint32_t)h);
		CHECK(run_post(&e, PRESETS[i].spec, 0.5f, img, NULL) == 0, "preset %s fails", PRESETS[i].name);
		free(img);
	}
	env_destroy(&e);

	if (bench > 0) {
		printf("timing at %dx%d, %d runs (median, all passes of the chain)\n", bw, bh, bench);
		if (env_init(&e, &vk, (uint32_t)bw, (uint32_t)bh)) {
			fprintf(stderr, "bench images failed\n");
			return 1;
		}
		size_t n = (size_t)bw * bh;
		uint8_t *img = malloc(n * 4);
		double *t = malloc(sizeof(double) * (size_t)bench);
		for (size_t i = 0; i < sizeof(PRESETS) / sizeof(PRESETS[0]); i++) {
			for (int k = 0; k < bench; k++) {
				fill_ramp(img, (uint32_t)bw, (uint32_t)bh);
				run_post(&e, PRESETS[i].spec, (float)k / bench, img, &t[k]);
			}
			for (int a = 1; a < bench; a++)
				for (int b = a; b > 0 && t[b - 1] > t[b]; b--) {
					double x = t[b];
					t[b] = t[b - 1];
					t[b - 1] = x;
				}
			printf("  %-10s %8.1f us  (%s)\n", PRESETS[i].name, t[bench / 2] / 1000.0, PRESETS[i].spec);
		}
		free(img);
		free(t);
		env_destroy(&e);
	}
	kfg_vk_destroy(&vk);
	printf(g_fail ? "FAIL: %d failure(s)\n" : "PASS: %d failure(s)\n", g_fail);
	return g_fail ? 1 : 0;
}
