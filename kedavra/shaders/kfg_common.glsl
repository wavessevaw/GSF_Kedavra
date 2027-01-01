// SPDX-License-Identifier: GPL-3.0-or-later
//
// KEDAVRA frame generation: shared declarations.
//
// The descriptor interface is a subset of Gamescope's compute layout
// (src/shaders/descriptor_set.h): binding 0 = uniform constants (scalar),
// binding 1 = storage target, binding 3 = sampled textures. The same SPIR-V
// therefore runs inside Gamescope and in the standalone Vulkan test harness.

#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_scalar_block_layout : require

#define KFG_SAMPLER_SLOTS 16

layout(binding = 1) writeonly uniform image2D dst;
layout(binding = 3) uniform sampler2D s_samplers[KFG_SAMPLER_SLOTS];

// One constant block for every pass; unused fields are ignored.
layout(binding = 0, scalar) uniform kfg_params_t {
	ivec2 u_dstSize;   // dispatch domain (texels of dst)
	ivec2 u_srcSize;   // size of slot-0 input in texels
	ivec2 u_fullSize;  // full-resolution source size in pixels
	float u_t;         // generated phase in (0, 1)
	int u_level;       // pyramid level of this pass (texel = 2^level pixels)
	int u_radius;      // search radius in texels at this level
	int u_flags;
	float u_lambda;    // motion smoothness weight
	float u_cutThreshold;
	vec2 u_scale;      // warp: source pixels per analysis pixel
};

#define KFG_FLAG_COARSEST 1
#define KFG_FLAG_DEBUG_MARKER 2
#define KFG_FLAG_TEMPORAL 16
#define KFG_FLAG_GLOBAL 32
#define KFG_FLAG_REPAIR 64
#define KFG_FLAG_PQ 128
#define KFG_FLAG_SCRGB 256
#define KFG_FLAG_VARIABLE_INTERVAL 2048
#define KFG_FLAG_PAIR 512
#define KFG_FLAG_RESAMPLE 1024

#define KFG_FLAG_ORACLE (1 << 24)
#define KFG_TILE_OFFSET 6
// Pair statistics header followed by 16x16 Oracle cells, row-major: texel 0 = cut and match statistics; texels 1 to 3 = camera
// motion as affine fields over normalised image coordinates: texel 1 = motion at the image
// centre (xy forward, zw backward, pixels), texels 2 and 3 = forward and backward gradients
// (x: xy, y: zw, pixels per half image).
#define KFG_LENS_TEXEL ivec2(5, 0)  // xy pinhole coefficient in pixels, z acceleration or -4-speedRatio on abrupt stop, w off-axis stretch
#define KFG_CURVE_TEXEL ivec2(4, 0)
#define KFG_GLOBAL_TEXEL ivec2(1, 0)

// Evaluate both rays directly. k = tan(theta)^2. The cubic expansion
// is sufficient only for narrow turns. For fast yaw use the measured
// perspective angle. Both endpoint samples then share the same rotation,
// even outside [0,1] and away from the principal point.
// The fitted map is H = I + D in homogeneous coordinates. For a
// tilted orbit include the similarity part of D and integrate both
// endpoints with the same second order fractional power of H.
// In particular t=0 is identity and t=1 is the measured transform.
vec2 affine(vec2 a,vec2 x){return a.x*x+a.y*vec2(-x.y,x.x);}
vec2 ray(vec2 at, vec2 c, vec2 lens, vec2 m, float t, float ih) {
    if(length(m)>=2.){
        vec2 axis=lens*inversesqrt(max(.01,dot(lens,lens)));
        float b=.5*ih*dot(c,lens);
        vec2 v=c+affine(m,at)+b*(at-axis*dot(at,axis));
        float w=-dot(at,lens);
        vec2 v2=affine(m,v)+w*c+b*(v-axis*dot(v,axis));
        float h=.5*t*(t-1.)*ih;
        float z=t*w-h*dot(v,lens);
        return (t*v+h*v2-at*z)/max(.6,1.+z*ih);
    }
    float k=ih*ih*dot(c,lens);
    float r=t*(1.+(t*t-1.)*(k/3.));
    if(k>.007){
        float a=sqrt(k);
        r=tan(t*atan(a))/a;
    }
    float v=dot(at,lens)*r;
    vec2 transverse=at-lens*dot(at,lens)/max(.01,dot(lens,lens));
    return (c*r+at*v+transverse*((sqrt(max(.01,1.+k*r*r))-1.)/ih))/max(.6,1.-v*ih);
}

float kfg_luma(vec3 c)
{
	return dot(c, vec3(0.2126, 0.7152, 0.0722));
}

// SMPTE ST 2084 (PQ) encoding of linear light in units of 10000 nits.
float kfg_pq_encode(float y)
{
	const float m1 = 0.1593017578125, m2 = 78.84375;
	const float c1 = 0.8359375, c2 = 18.8515625, c3 = 18.6875;
	float p = pow(clamp(y, 0.0, 1.0), m1);
	return pow((c1 + c2 * p) / (1.0 + c3 * p), m2);
}

// Luma of an HDR colour for motion analysis, 0..1 like SDR luma: PQ code value of the
// luminance, normalised so 1000 nits is 1.0 (brighter highlights clip; they carry little
// motion detail and would compress everything else). PQ input is already encoded and is
// weighted with BT.2020 coefficients; scRGB is linear BT.709 with 1.0 = 80 nits.
#define KFG_PQ_1000_NITS 0.7518
float kfg_hdr_luma(vec3 c, int flags)
{
	float pq;
	if ((flags & KFG_FLAG_SCRGB) != 0)
		pq = kfg_pq_encode(max(dot(c, vec3(0.2126, 0.7152, 0.0722)), 0.0) * (80.0 / 10000.0));
	else
		pq = dot(c, vec3(0.2627, 0.6780, 0.0593));
	return clamp(pq * (1.0 / KFG_PQ_1000_NITS), 0.0, 1.0);
}

// Sample a texture at a texel-space position with the sampler's (linear) filter.
vec4 kfg_tap(int slot, vec2 texel_pos, ivec2 size)
{
	vec2 uv = (texel_pos + 0.5) / vec2(size);
	return textureLod(s_samplers[slot], uv, 0.0);
}

// Camera motion at a full-resolution pixel position: xy forward, zw backward, pixels.
vec4 kfg_global_at(int slot, vec2 pix)
{
	vec2 h = 0.5 * vec2(u_fullSize);
	vec2 u = (pix - h) / h;
	vec4 c = texelFetch(s_samplers[slot], KFG_GLOBAL_TEXEL, 0);
	vec4 mf = texelFetch(s_samplers[slot], KFG_GLOBAL_TEXEL + ivec2(1, 0), 0);
	vec4 mb = texelFetch(s_samplers[slot], KFG_GLOBAL_TEXEL + ivec2(2, 0), 0);
	return c + vec4(dot(mf.xy, u), dot(mf.zw, u), dot(mb.xy, u), dot(mb.zw, u));
}

#define KFG_FLAG_BRIDGE 4096
#define KFG_FLAG_WITNESS 8192
#define KFG_FLAG_LONG_PAIR 16384
