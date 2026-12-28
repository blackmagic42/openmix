// Shaders of the native app (owner: app). Compiled at build by the SDK's fxc
// into quad_vs.h, quad_ps.h and wave_ps.h.
//
// Everything on screen is one instanced quad; the pixel shader computes the
// coverage of the shape, so there are no meshes and no textures except the
// glyphs, the pictures and the waveforms. Shader model 4.0: any GPU since 2007.

cbuffer Frame : register(b0) {
  float2 g_size;        // target, pixels
  float2 g_imageSize;   // image atlas, texels
};

// Keep in step with enum Shape in gfx.h.
#define SHAPE_BOX 0
#define SHAPE_SOFT 1
#define SHAPE_SHADOW 2
#define SHAPE_GLYPH 3
#define SHAPE_IMAGE 4
#define SHAPE_SEGMENT 5
#define SHAPE_RING 6
#define SHAPE_TRIANGLE 7
#define SHAPE_PREVIEW 8

Texture2D<float> g_glyphs : register(t0);
Texture2D g_images : register(t1);
Texture2D g_previews : register(t2);
SamplerState g_linear : register(s0);

struct Vertex {
  float4 rect : RECT;    // x0 y0 x1 y1, pixels
  float4 clip : CLIP;
  float4 p : PARAM;
  uint4 c : COLORS;      // fill, second fill, border, shape | flags << 8
  uint id : SV_VertexID;
};

struct Pixel {
  float4 pos : SV_Position;
  nointerpolation float4 rect : RECT;
  nointerpolation float4 p : PARAM;
  nointerpolation uint4 c : COLORS;
};

Pixel quadVs(Vertex v) {
  float2 at = float2(v.id & 1 ? v.rect.z : v.rect.x, v.id & 2 ? v.rect.w : v.rect.y);
  at = clamp(at, v.clip.xy, v.clip.zw);
  Pixel o;
  o.pos = float4(at.x / g_size.x * 2 - 1, 1 - at.y / g_size.y * 2, 0, 1);
  o.rect = v.rect;
  o.p = v.p;
  o.c = v.c;
  return o;
}

float4 unpack(uint c) { return float4((c >> 16) & 255, (c >> 8) & 255, c & 255, c >> 24) / 255.0; }
float4 premul(float4 c) { return float4(c.rgb * c.a, c.a); }

float boxDistance(float2 p, float2 b, float r) {
  float2 q = abs(p) - b + r;
  return min(max(q.x, q.y), 0) + length(max(q, 0)) - r;
}

float4 erf4(float4 x) {
  float4 s = sign(x), a = abs(x);
  x = 1 + (0.278393 + (0.230389 + 0.078108 * (a * a)) * a) * a;
  x *= x;
  return s - s / (x * x);
}

// Share of a blurred box at p (gaussian blur of a box of half size b).
float blurredBox(float2 p, float2 b, float r, float sigma) {
  if (r > sigma * 0.8) {
    float d = boxDistance(p, b, r);
    return 0.5 - 0.5 * erf4(float4(d / (sigma * 1.41421), 0, 0, 0)).x;
  }
  float4 e = erf4(float4(p + b, p - b) / (sigma * 1.41421));
  return 0.25 * (e.x - e.z) * (e.y - e.w);
}

float triangleDistance(float2 p, float2 a, float2 b, float2 c) {
  float2 e0 = b - a, e1 = c - b, e2 = a - c;
  float2 v0 = p - a, v1 = p - b, v2 = p - c;
  float2 q0 = v0 - e0 * saturate(dot(v0, e0) / dot(e0, e0));
  float2 q1 = v1 - e1 * saturate(dot(v1, e1) / dot(e1, e1));
  float2 q2 = v2 - e2 * saturate(dot(v2, e2) / dot(e2, e2));
  float s = sign(e0.x * e2.y - e0.y * e2.x);
  float2 d = min(min(float2(dot(q0, q0), s * (v0.x * e0.y - v0.y * e0.x)), float2(dot(q1, q1), s * (v1.x * e1.y - v1.y * e1.x))),
                 float2(dot(q2, q2), s * (v2.x * e2.y - v2.y * e2.x)));
  return -sqrt(d.x) * sign(d.y);
}

float4 quadPs(Pixel i) : SV_Target {
  const float2 at = i.pos.xy;
  const uint shape = i.c.w & 255;
  const uint flags = i.c.w >> 8;
  const float2 size = i.rect.zw - i.rect.xy;
  const float2 q = at - i.rect.xy - size * 0.5;
  float4 col = unpack(i.c.x);
  float cover = 0;

  [branch] if (shape == SHAPE_BOX) {
    if (flags & 3) {
      float t = (flags & 1) ? (at.y - i.rect.y) / size.y : (at.x - i.rect.x) / size.x;
      col = lerp(col, unpack(i.c.y), saturate(t));
    }
    float d = boxDistance(q, size * 0.5, i.p.x);
    col = premul(col);
    if (i.p.y > 0) {
      float4 edge = premul(unpack(i.c.z));
      edge += col * (1 - edge.a);  // a border lies over the fill
      col = lerp(edge, col, saturate(0.5 - d - i.p.y));
    }
    return col * saturate(0.5 - d);
  }
  [branch] if (shape == SHAPE_GLYPH) {
    float a = g_glyphs.Load(int3(i.p.xy + at - i.rect.xy, 0));
    // Blending happens in sRGB, where the thin edges of light text look too dark:
    // the lighter the text, the more its coverage is raised.
    float k = 0.55 * dot(col.rgb, float3(0.30, 0.59, 0.11));
    a = a * (1 + k) / (a * k + 1);
    return premul(col) * a;
  }
  [branch] if (shape == SHAPE_SOFT) {
    float2 s = saturate(min(at + 0.5, i.p.zw) - max(at - 0.5, i.p.xy));
    cover = s.x * s.y;
  } else if (shape == SHAPE_SHADOW) {
    float2 b = size * 0.5 + i.p.z;
    if (flags & 1) cover = 1 - blurredBox(q - float2(asfloat(i.c.y), asfloat(i.c.z)), max(b, 0), i.p.x, i.p.y);
    else cover = blurredBox(q, max(b, 0), i.p.x, i.p.y);
  } else if (shape == SHAPE_SEGMENT) {
    float2 ab = i.p.zw - i.p.xy;
    float2 v = at - i.p.xy;
    float t = saturate(dot(v, ab) / max(dot(ab, ab), 1e-6));
    cover = saturate(asfloat(i.c.y) + 0.5 - length(v - ab * t));
  } else if (shape == SHAPE_RING) {
    float2 v = at - i.p.xy;
    float r = length(v);
    cover = saturate(i.p.w + 0.5 - abs(r - i.p.z));
    float span = asfloat(i.c.z);
    if (span < 3.1415) {
      float turn = atan2(v.x, -v.y) - asfloat(i.c.y);
      turn = abs(turn - 6.2831853 * floor(turn / 6.2831853 + 0.5));
      cover *= saturate((span - turn) * max(r, 1) + 0.5);
    }
  } else if (shape == SHAPE_TRIANGLE) {
    cover = saturate(0.5 - triangleDistance(at, i.p.xy, i.p.zw, float2(asfloat(i.c.y), asfloat(i.c.z))));
  } else if (shape == SHAPE_IMAGE) {
    float2 uv = lerp(i.p.xy, i.p.zw, (at - i.rect.xy) / size);
    float4 texel = g_images.SampleLevel(g_linear, uv / g_imageSize, 0);
    cover = saturate(0.5 - boxDistance(q, size * 0.5, asfloat(i.c.y)));
    return float4(texel.rgb * col.a, col.a) * cover;
  } else if (shape == SHAPE_PREVIEW) {
    // A little waveform: one texel per column, colours on one row, peaks on the next.
    int row = (int)i.p.x * 2;
    float perPixel = i.p.y / size.x;
    float pos = (at.x - i.rect.x) * perPixel;
    int last = (int)i.p.y - 1;
    int c0 = clamp((int)(pos - perPixel * 0.5), 0, last);
    int c1 = clamp((int)ceil(pos + perPixel * 0.5) - 1, c0, min(last, c0 + 2));
    float3 rgb = 0;
    float2 peaks = 0;
    for (int k = c0; k <= c1; k++) {
      peaks = max(peaks, g_previews.Load(int3(k, row + 1, 0)).xy);
      rgb += g_previews.Load(int3(k, row, 0)).rgb;
    }
    rgb /= c1 - c0 + 1;
    float mid = size.y * 0.5, y = at.y - i.rect.y;
    float y0 = mid - max(peaks.x * mid, 0.5), y1 = mid + max(peaks.y * mid, 0.5);
    float a = at.x < i.p.z ? col.a : unpack(i.c.y).a;
    return float4(rgb, 1) * (a * saturate(min(y + 0.5, y1) - max(y - 0.5, y0)));
  }
  return premul(col) * cover;
}

// ---------------------------------------------------------------------------
// Waveforms: the envelope and the colour bands come from buffers holding every
// level of zoom; the app chose the level so that a pixel covers 2 to 4 values.
// ---------------------------------------------------------------------------
cbuffer Wave : register(b1) {
  int g_envFirst;       // first value of the level in g_env
  int g_envCount;
  int g_envBase;        // value under the left edge (whole part)
  float g_envFrac;      //   and its fraction
  int g_bandFirst;
  int g_bandCount;
  int g_bandBase;
  float g_bandFrac;
  float g_envStep;      // values per pixel
  float g_bandStep;
  float g_amplitude;    // pixels for a full-scale peak
  float g_split;        // pixel x: played part before, coming part after
  float g_alphaPlayed;
  float g_alphaAhead;
  uint g_palette;       // 0 rgb, 1 squared weights, 2 weights, 3 one colour
  float g_waveUnused;
  float4 g_low;
  float4 g_mid;
  float4 g_high;
};
Buffer<float2> g_env : register(t3);
Buffer<float4> g_bands : register(t4);

float2 envelope(int i) { return i >= 0 && i < g_envCount ? g_env.Load(g_envFirst + i) : float2(0, 0); }
float3 band(int i) { return i >= 0 && i < g_bandCount ? g_bands.Load(g_bandFirst + i).rgb : float3(0, 0, 0); }

float3 waveColor(float3 b) {
  if (g_palette == 3) return g_low.rgb;
  float3 w = b / max(max(b.x, b.y), max(b.z, 1e-6));
  if (g_palette == 0) return w;
  if (g_palette == 1) w *= w;
  w /= max(w.x + w.y + w.z, 1e-6);
  return g_low.rgb * w.x + g_mid.rgb * w.y + g_high.rgb * w.z;
}

float4 wavePs(Pixel i) : SV_Target {
  const float x = i.pos.x - 0.5 - i.rect.x;
  const float y = i.pos.y;
  const float mid = (i.rect.y + i.rect.w) * 0.5;

  // Outside the track nothing is drawn.
  int middle = g_envBase + (int)floor(g_envFrac + (x + 0.5) * g_envStep);
  if (middle < 0 || middle >= g_envCount) return 0;

  // Four columns per pixel: the waveform glides instead of jumping from pixel to pixel.
  const int kColumns = 4;
  float cover = 0;
  for (int k = 0; k < kColumns; k++) {
    float from = g_envFrac + (x + (float)k / kColumns) * g_envStep;
    float to = from + g_envStep / kColumns;
    int a = (int)floor(from);
    int b = max(a, (int)ceil(to) - 1);
    float2 peak = envelope(g_envBase + a);
    if (b > a) {
      float2 second = envelope(g_envBase + b);
      peak = float2(max(peak.x, second.x), min(peak.y, second.y));
    }
    float y0 = mid - peak.x * g_amplitude;
    float y1 = mid - peak.y * g_amplitude;
    float thin = max(0, 1 - (y1 - y0)) * 0.5;  // a silence is still a line
    cover += saturate(min(y + 0.5, y1 + thin) - max(y - 0.5, y0 - thin));
  }
  cover /= kColumns;

  float3 rgb = g_low.rgb;
  if (g_bandCount > 0) {
    float pos = g_bandFrac + (x + 0.5) * g_bandStep - 0.5;
    int b0 = (int)floor(pos);
    rgb = waveColor(lerp(band(g_bandBase + b0), band(g_bandBase + b0 + 1), pos - b0));
  }
  float a = cover * unpack(i.c.x).a * (i.pos.x < g_split ? g_alphaPlayed : g_alphaAhead);
  return float4(rgb * a, a);
}
