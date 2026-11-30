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
static const int16_t pg2q[1876]={223,239,-1240,2497,-824,828,783,-1002,2715,-4147,1593,107,1887,-1704,5947,-280,3134,-988,-735,3866,-8575,2530,-2594,1852,-297,-2725,6270,-2064,1289,-1092,780,268,-53,549,22,580,-103,480,-1419,283,330,544,-403,919,3725,-1992,2565,-1289,1753,-2304,-2713,853,-2030,2770,-1038,2994,999,1339,1521,-1254,1264,-2337,1523,-3169,544,743,310,451,-98,689,519,-250,465,-1558,1311,-1341,-1394,123,-2124,2604,-6199,3990,307,-1708,1202,-3785,8614,-10346,1527,-222,-851,316,-7303,8296,-3058,-133,-702,282,1785,-5073,400,-322,63,-1432,-862,453,-283,-613,-650,-751,-564,-945,-1007,-769,-1211,-1798,266,-311,1518,-437,-411,-395,-2022,500,-6087,7,533,-4919,4663,-5291,7300,-2738,-1731,1289,-1426,-1464,-2876,-727,-11,-2284,109,-620,232,-634,257,461,1264,-603,-233,245,660,-1917,-141,872,-255,-456,-824,317,4653,-6959,5227,-1131,1138,-3666,3866,-2043,-707,1336,-153,2390,-3946,3945,-1050,-321,-113,684,536,-589,-449,426,372,-245,1728,-1207,488,100,352,-772,-912,859,-171,982,-687,1386,1598,1612,-3275,1417,-886,3046,-5434,290,4288,-1980,763,-1781,4370,-250,-1257,634,241,439,-1759,100,753,45,84,-1474,-145,-90,285,498,-878,1763,1058,-2612,-1369,-499,406,-1991,-7111,9628,-1733,-33,-1044,2190,5300,-8142,-57,255,234,-3879,-132,1859,1171,-662,-1009,1477,-743,-160,-1974,238,358,1,-1728,659,-638,-233,432,-3048,4302,-3486,3390,-1188,-3575,7384,-4539,1027,-3683,844,1924,-6299,166,3703,-746,-432,-436,1376,2892,-5287,1209,-650,227,-727,-2499,2404,-767,179,-568,424,1043,-2828,1160,-679,153,826,-4413,6179,-1811,229,278,-662,2255,-2984,-190,1512,-566,470,-799,-4,2707,-2159,-187,-1535,1959,1206,-1895,1192,97,1468,-1186,-737,1080,-607,155,-1717,1567,-1337,-1556,279,-820,702,-6006,862,1121,-2182,-654,-532,5083,2285,-4617,959,1251,-1655,-4658,-5542,3904,-1540,-1510,357,1458,2925,-2342,-269,8,-536,-917,-1822,216,43,-90,-448,314,-1049,908,-203,974,-517,635,764,-1024,465,-1695,4196,-7191,4166,-1746,110,2236,-5898,9502,-6351,2531,-78,-1649,5412,-8127,5694,-1814,-186,278,-2123,3512,-1946,633,136,-206,-79,-420,-181,885,-194,824,-1407,-814,-319,-3949,-253,-2383,1192,1390,-1906,6276,-1911,523,536,-3872,3964,-8818,2015,-1386,1382,-3266,2661,1567,-346,-143,-402,1275,-1522,-790,-312,342,-181,-835,358,-211,293,-762,1279,-743,567,-772,887,139,1296,-3535,5083,-2533,-861,333,623,-5085,4455,-1340,92,-1587,-440,4508,-4783,956,-474,803,-1031,283,401,121,-309,744,629,1079,-593,670,-366,-1329,1184,1954,1920,120,134,-366,850,-6714,1156,-2010,32,1265,-40,6667,2121,772,736,1437,1699,-2940,-733,927,1158,-9,-152,736,87,155,617,-172,654,-1195,2213,-868,109,-286,1003,450,-2854,542,-730,2091,-5457,2145,2997,-738,998,-1849,3653,2895,-8884,3966,-828,524,-2075,-989,4316,-1592,185,304,1307,-522,131,-495,124,-248,-118,-1534,425,288,-226,908,-711,3577,-624,-1268,352,579,-2115,-393,-5639,6137,-1351,-1084,3278,-256,6198,-4972,337,211,-920,-1918,-1596,-689,1132,-344,-128,714,895,276,-514,325,-27,473,-165,88,-282,307,-696,-55,-305,-250,-344,-77,279,-294,177,425,513,-778,-190,-113,-392,146,287,-392,-339,41,-198,-83,112,128,342,-228,-118,-454,355,622,30,183,-213,-394,-639,94,241,534,185,-93,112,-127,-28,707,77,62,-193,-269,-227,492,178,-101,-171,-23,92,-267,-243,159,155,-159,397,55,-108,352,339,-31,-179,138,-469,-187,69,-78,91,-681,-496,-320,275,288,-270,-303,739,-56,298,1189,15,-129,-387,-457,-171,923,-262,1647,-114,550,22,-1296,162,301,15,-672,690,-639,-1063,-488,170,305,-20,-426,308,141,454,649,-464,-78,646,-309,-100,163,-713,1180,-471,-579,478,-1916,455,-848,197,1230,75,-457,35,1083,32,-176,327,-22,-461,556,-176,529,-1097,600,-889,156,-558,-417,-38,-361,1239,-665,-455,-107,1119,843,-146,-16,-607,-385,151,76,-708,-216,198,-794,106,81,974,-257,112,-54,167,738,205,774,-299,-324,-796,222,229,-294,73,-524,653,352,264,34,79,-835,352,-15,-420,-784,-254,12,71,-74,-38,175,694,-358,3,906,371,330,-434,-784,216,136,726,-380,-323,-543,-8,1084,224,-511,-145,249,-461,-169,-132,371,-455,-279,505,-21,-202,136,-148,-439,597,297,-432,305,474,3,-490,-513,-60,268,-350,188,251,-189,327,220,-677,311,102,-1786,546,-1354,1226,136,-238,965,-135,149,-137,1452,-378,-711,-124,543,112,-615,108,486,37,421,-537,-433,617,-220,-307,440,-68,-123,479,-484,656,260,130,1244,-288,-126,85,-645,180,-108,-24,-980,929,46,-231,-1384,669,-708,160,-196,1546,-511,-68,373,203,-202,1116,214,-1249,-290,-279,140,-424,-206,-20,-185,167,128,-88,-100,135,88,6,300,-105,-193,559,-63,-268,874,517,259,504,-549,553,-667,224,-460,161,-1171,206,768,-618,-483,-299,327,-522,133,91,37,248,431,138,399,388,-482,-411,233,-65,591,-152,-783,-612,-423,-61,830,-376,106,-571,-525,-241,1179,418,-546,173,447,486,311,-329,548,-597,77,-158,-98,406,-124,-597,-627,434,33,0,262,-217,184,241,315,-157,103,-208,321,22930,-6024,2206,-1076,105,391,-6137,1079,-497,-69,0,-88,2104,-346,-16,-31,49,-44,-923,-11,49,-137,-29,-62,9,-34,-92,-17,-129,-12,288,338,15,175,-173,-1262,4236,21797,-7908,2371,-792,811,-1895,-4828,964,-481,161,-321,369,2175,-721,128,-199,-41,-173,-943,297,-271,82,-73,-37,271,-294,-72,-110,-186,219,236,152,189,-188,762,-4465,13335,13293,-4248,686,50,562,-3259,-3544,503,35,-110,-434,1351,1651,-300,9,43,-41,-335,-647,189,-78,-102,-139,195,100,72,-72,-103,44,59,297,523,-102,-661,2555,-8052,21968,4067,-1176,234,-296,1155,-5311,-1613,663,-131,6,-491,2285,303,-177,37,-154,77,-694,-294,138,-136,3,-111,390,-174,-103,-84,-39,-74,379,227,172,180,-883,2242,-6173,23083,195,39,-98,-217,997,-5860,276,-67,50,-138,-213,2023,15,102,-23,-58,181,-944,77,-105,-22,51,1,182,-173,-144,-1371,645,-171,152,-117,373,4207,-1894,386,-521,-110,270,21742,-5030,2341,-600,261,-53,-7659,798,-541,-23,-121,206,2123,-17,-221,-103,34,-113,-789,58,-155,23,-240,54,-528,-628,276,265,-147,-345,1429,3979,-1870,220,-155,-1031,3909,19767,-6254,2106,-452,617,-2088,-6040,1052,-441,64,-68,602,2152,-383,143,-44,-76,-139,-520,59,-79,6,-93,362,-828,-507,194,-126,-59,-851,2744,2508,-821,8,984,-3940,12260,12651,-3932,1070,-459,998,-4350,-4106,833,-376,253,-313,1393,1388,-422,122,-63,-117,-139,-515,239,-227,49,39,516,-778,-489,86,-80,495,-2078,3824,1505,-643,-602,2632,-6146,20222,4064,-746,226,-872,1299,-6630,-2181,337,-129,335,-737,2552,347,123,74,-127,29,-505,-131,-69,-38,62,-165,735,-1197,-112,-103,-261,311,-1633,4537,409,361,-598,1708,-4647,20977,425,-71,-227,-195,637,-7039,-167,-65,-8,242,-596,2279,264,34,-76,-231,228,-662,-151,-144,836,60,-114,-68,-120,223,-4419,717,-317,214,108,370,13386,-3309,1286,-775,148,246,13082,-2839,1343,-314,385,154,-4202,396,-362,-6,-142,-119,822,41,22,40,-10,-54,-164,1291,-517,180,-96,181,-857,-4083,980,-395,318,-424,2738,12602,-4096,1295,-496,-693,2810,12083,-4323,1673,-132,298,-977,-3745,990,-471,67,-67,151,927,-260,44,-40,23,-317,496,839,-462,23,-347,737,-2715,-2404,828,-271,821,-2381,7750,7769,-2550,517,481,-2709,7648,7557,-2589,835,-329,641,-2477,-2558,811,-530,-39,-414,865,467,-199,-59,-201,118,-225,1004,82,-186,218,-737,1082,-4105,-925,297,-224,1537,-4368,12409,2633,-673,-384,1444,-4114,12258,2777,-433,196,-384,725,-3591,-1164,166,-256,213,-490,1195,-96,-44,-133,-3,-119,22,850,-212,-123,224,-629,554,-4574,233,283,-518,1603,-3307,13580,70,22,-563,1157,-3188,13073,450,-37,-74,-93,437,-4416,4,-123,-73,40,-16,867,-154,-208,-867,283,-195,-68,-115,-9,2520,-459,147,-20,-143,-198,-7934,1074,-719,-244,-127,326,21757,-4954,2246,-651,166,360,4434,-1953,411,-437,-169,-37,-1534,780,-355,205,-224,-149,-274,-646,238,-245,-4,9,158,2672,-1235,192,-224,193,-1937,-6663,1420,-337,112,-657,3873,19675,-6219,1788,-480,-501,1148,4446,-2436,802,-207,103,-325,-1089,525,-113,-92,-82,133,-506,-76,-64,-124,21,-242,1295,1590,-662,80,-273,784,-4187,-4105,1052,-525,1058,-3939,12273,12101,-3909,1051,20,-1283,3059,2650,-879,-94,-36,272,-505,-834,322,-115,-74,-81,117,-710,-65,-83,-32,209,-694,2394,487,-125,88,-1077,1283,-6420,-2477,557,-597,2712,-6438,19963,4386,-1114,-97,385,-2187,4381,991,-237,-48,184,359,-843,-474,144,-118,128,-237,390,-782,-161,111,-194,79,-488,2409,141,-133,-9,-387,730,-7524,-92,163,-452,1768,-4572,21226,295,-35,-337,359,-1710,4315,539,-119,210,-162,617,-1234,-99,-165,34,-14,-57,-161,-73,30,-1111,-13,-158,-41,-48,-56,2120,62,-262,9,-22,327,-6022,616,-322,-85,-165,296,22936,-5749,2094,-941,19,241,253,260,-42,8,-108,-118,-34,474,-336,-6,-133,238,-398,-784,400,-392,75,-393,494,1884,-612,88,-100,865,-2070,-4181,737,-289,329,-1233,4437,21384,-7503,2603,-749,-254,655,235,15,84,36,-150,-142,75,137,-135,-178,-58,-61,-606,-558,19,-80,-5,-411,1316,1237,-298,-159,-19,372,-3462,-3170,262,26,806,-4141,13126,13347,-4468,765,-118,-145,444,120,217,-251,-58,-92,-289,381,-163,-22,-79,-86,151,-1002,24,27,-79,-77,-406,2509,24,-229,111,-212,401,-4676,-1698,646,-710,2261,-7539,21511,4299,-1289,-251,189,-106,274,386,-7,-167,-105,-77,-86,31,-240,-89,-123,-265,-4,-966,11,-47,-143,-194,-168,1935,-103,7,-159,-123,631,-5891,253,164,-935,2116,-6077,22979,139,-176,-12,-114,326,235,233};
static int pg2reflect(int p,int n){p=abs(p);return p<n?p:2*(n-1)-p;}
static int pg2reference(const uint8_t *raw,int w,int bx,int by,int phase) {
    float x[36],h[16],a,m=0;
    for(int k=0;k<36;k++)x[k]=raw[4*(pg2reflect(by+k/6-1,w)*w+pg2reflect(bx+k%6-1,w))]/255.0f;
    a=x[0];for(int k=0;k<36;k++)m+=x[k]-a;
    m=a+m/36;
    for(int k=0;k<36;k++)x[k]-=m;
    for(int i=0;i<16;i++){float v=0;for(int k=0;k<36;k++)v+=pg2q[i*36+k]*x[k]/16384.0f;h[i]=v>=0?v:.15f*v;}
    float y=m;
    for(int k=0;k<36;k++)y+=pg2q[976+phase*36+k]*x[k]/16384.0f;
    for(int k=0;k<16;k++)y+=pg2q[576+phase*16+k]*h[k]/16384.0f;
    return (int)lroundf(fminf(1,fmaxf(0,y))*255);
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
                int i=4*(y*N+x);int expected=pg2reference(raw,W,x/5*4,y/5*4,(y%5)*5+x%5);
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
