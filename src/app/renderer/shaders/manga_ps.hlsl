cbuffer MangaConstants : register(b0) {
    float4 rect_ndc;          // xy = top-left in NDC (-1..1), zw = size in NDC (w > 0, h > 0 downward)
    float4 uv_rect;           // xy = uv min, zw = uv size
    float4 adjust_params;     // x = black_point, y = white_point, z = gamma, w = deyellow
    float4 extra_params;      // x = grayscale, y = sharpness, z = compare_split_ndc_x (<-1.5 disabled), w = has_upscaled (0 or 1)
    float4 texel_info;        // xy = 1.0 / tex_size, zw = viewport_size
};

Texture2D<float4> g_origTex : register(t0);
Texture2D<float4> g_upTex   : register(t1);
SamplerState      g_sampler : register(s0);

struct VSOut {
    float4 pos : SV_POSITION;
    float2 uv  : TEXCOORD0;
    float  ndc_x : TEXCOORD1;
};

VSOut VSMain(uint vid : SV_VertexID) {
    // Fullscreen/rect triangle strip: 0:TL, 1:TR, 2:BL, 3:BR
    float2 corner = float2((vid & 1) ? 1.0 : 0.0, (vid & 2) ? 1.0 : 0.0);
    VSOut o;
    float x = rect_ndc.x + corner.x * rect_ndc.z;
    float y = rect_ndc.y - corner.y * rect_ndc.w;
    o.pos = float4(x, y, 0.0, 1.0);
    o.uv = uv_rect.xy + corner * uv_rect.zw;
    o.ndc_x = x;
    return o;
}

float3 SampleFiltered(Texture2D<float4> tex, float2 uv, float sharpness) {
    float3 c = tex.Sample(g_sampler, uv).rgb;
    if (sharpness > 0.001) {
        float2 d = texel_info.xy;
        float3 n = tex.Sample(g_sampler, uv + float2(0.0, -d.y)).rgb;
        float3 s = tex.Sample(g_sampler, uv + float2(0.0,  d.y)).rgb;
        float3 w = tex.Sample(g_sampler, uv + float2(-d.x, 0.0)).rgb;
        float3 e = tex.Sample(g_sampler, uv + float2( d.x, 0.0)).rgb;
        float3 blur = (n + s + w + e) * 0.25;
        c = saturate(c + (c - blur) * (sharpness * 1.2));
    }
    return c;
}

float4 PSMain(VSOut i) : SV_TARGET {
    bool use_up = (extra_params.w > 0.5);
    bool split_active = (extra_params.z > -1.5);
    if (split_active && i.ndc_x < extra_params.z) {
        use_up = false; // Left of split line = Original, Right = AI Upscaled
    }

    float3 col = use_up
        ? SampleFiltered(g_upTex, i.uv, extra_params.y)
        : SampleFiltered(g_origTex, i.uv, extra_params.y);

    // 1. Paper de-yellowing (neutralize warm yellow tint of aged manga paper)
    float deyellow = adjust_params.w;
    if (deyellow > 0.001) {
        float lum = dot(col, float3(0.299, 0.587, 0.114));
        // Yellow paper has high R/G and suppressed B; lift B towards neutral paper white in highlights
        float highlight_mask = smoothstep(0.45, 0.92, lum);
        float target_b = max(col.b, min(col.r, col.g));
        float3 neutral = float3(col.r, col.g, lerp(col.b, target_b, highlight_mask));
        // Gently push aged cream paper closer to crisp white
        float3 paper_whiten = lerp(neutral, float3(lum, lum, lum) * 1.04, highlight_mask * 0.65);
        col = saturate(lerp(col, paper_whiten, deyellow));
    }

    // 2. Monochrome / color noise suppression
    float gray = extra_params.x;
    if (gray > 0.001) {
        float lum = dot(col, float3(0.299, 0.587, 0.114));
        col = lerp(col, float3(lum, lum, lum), gray);
    }

    // 3. Black / White level stretch (crisp ink & clean paper background)
    float bp = adjust_params.x;
    float wp = max(bp + 0.05, adjust_params.y);
    col = saturate((col - bp) / (wp - bp));

    // 4. Gamma
    float gamma = max(0.1, adjust_params.z);
    col = pow(col, 1.0 / gamma);

    // Draw thin split comparison divider line
    if (split_active) {
        float dist_px = abs(i.ndc_x - extra_params.z) * (texel_info.z * 0.5);
        if (dist_px < 1.5) {
            col = float3(0.15, 0.85, 1.0);
        }
    }

    return float4(col, 1.0);
}
