#include "EditorCore/GpuColor.h"

#ifdef _WIN32

#include "EditorCore/GpuInternal.h"

extern "C" {
#include <libavutil/frame.h>
#include <libavutil/hwcontext.h>
#include <libavutil/hwcontext_d3d11va.h>
#include <libavutil/pixdesc.h>
#include <libavutil/pixfmt.h>
}

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>

using Microsoft::WRL::ComPtr;

namespace editor::core {

namespace {

// Gli shader dei livelli. Stessa uscita del vertex shader di GpuColor.cpp (SV_Position + TEXCOORD0).
const char* const kLayerShaders = R"hlsl(
cbuffer Layer : register(b1)
{
    float4 rowU;    // u = x*rowU.x + y*rowU.y + rowU.z (posizione nel file, in pixel); rowU.w = lunghezza sullo schermo di un pixel in x
    float4 rowV;    // idem per v
    float4 bounds;  // sinistra, destra, alto, basso della parte visibile (pixel del file)
    float4 limits;  // dove stanno i centri dei pixel leggibili: minX, maxX, minY, maxY
    float4 misc;    // opacità, livello di mip, larghezza e altezza del file
};
// Correzione colore del livello (stessi numeri di colorGains(), ColorCorrection.h): gains.rgb = guadagni della luce lineare per
// canale (esposizione e bilanciamento del bianco), gains.w = contrasto, grade.x = saturazione, grade.y = ombre, grade.z = luci,
// grade.w = 1 se c'è una correzione; lift, gainV e gammaE (rgb) = i valori per canale delle tre ruote.
cbuffer Color : register(b2)
{
    float4 gains;
    float4 grade;
    float4 lift;
    float4 gainV;
    float4 gammaE;
    float4 lutA;    // x = intensità della LUT .cube (0 = niente), y = lati del cubo, z = 1 se ci sono le curve RGB
    float4 lutMin;  // rgb = DOMAIN_MIN
    float4 lutInv;  // rgb = 1 / (DOMAIN_MAX - DOMAIN_MIN)
};
Texture3D<float4> lutTex : register(t4);  // il cubo della LUT: x = rosso, y = verde, z = blu
Texture2D<float4> curveTex : register(t5);  // le curve RGB: 256 punti, rgb = la correzione di rosso, verde e blu (master compresa)
Texture2D<float4> layerTex : register(t3);
Texture2D<float4> fromTex : register(t2);  // transizioni: il fotogramma che finisce (layerTex è quello che inizia)
SamplerState linearSampler : register(s0);
SamplerState borderSampler : register(s1);

struct VSOut { float4 pos : SV_Position; float2 uv : TEXCOORD0; };

float3 srgbToLinear(float3 c) { return c <= 0.04045 ? c / 12.92 : pow((c + 0.055) / 1.055, 2.4); }
float3 linearToSrgb(float3 c) { return c <= 0.0031308 ? c * 12.92 : 1.055 * pow(c, 1.0 / 2.4) - 0.055; }

// Come ColorLut sulla CPU: esposizione e bilanciamento del bianco sulla luce lineare, contrasto attorno al grigio medio,
// luci e ombre, lift, gain e gamma, saturazione sulla luminanza BT.709, poi la LUT .cube e le curve RGB.
// La LUT .cube (trilineare, come CubeLut::sample sulla CPU), mescolata con l'originale per l'intensità.
float3 applyLut(float3 c)
{
    float n = lutA.y;
    float3 u = saturate((c - lutMin.rgb) * lutInv.rgb);
    float3 mapped = lutTex.SampleLevel(linearSampler, (u * (n - 1.0) + 0.5) / n, 0).rgb;
    return saturate(lerp(c, saturate(mapped), lutA.x));
}

// Le curve RGB: la tabella da 256 valori (stessi numeri di curveTables() sulla CPU), interpolata fra un punto e l'altro.
float3 applyCurves(float3 c)
{
    float3 u = (saturate(c) * 255.0 + 0.5) / 256.0;
    return saturate(float3(curveTex.SampleLevel(linearSampler, float2(u.r, 0.5), 0).r,
                           curveTex.SampleLevel(linearSampler, float2(u.g, 0.5), 0).g,
                           curveTex.SampleLevel(linearSampler, float2(u.b, 0.5), 0).b));
}

float3 correctColor(float3 c)
{
    c = srgbToLinear(saturate(c)) * gains.rgb;
    c = linearToSrgb(saturate(c));
    c = saturate(0.5 + (c - 0.5) * gains.w);
    c = saturate(c + 0.14 * (grade.y * (6.75 * c * (1.0 - c) * (1.0 - c)) + grade.z * (6.75 * c * c * (1.0 - c))));
    c = saturate(c + lift.rgb * (1.0 - c));
    c = saturate(c * gainV.rgb);
    c = pow(c, gammaE.rgb);
    float luma = dot(c, float3(0.2126, 0.7152, 0.0722));
    c = saturate(luma + (c - luma) * grade.x);
    if (lutA.x > 0.0)
        c = applyLut(c);
    if (lutA.z > 0.5)
        c = applyCurves(c);
    return c;
}

float4 psLayer(VSOut i) : SV_Target
{
    float u = rowU.x * i.pos.x + rowU.y * i.pos.y + rowU.z;
    float v = rowV.x * i.pos.x + rowV.y * i.pos.y + rowV.z;
    float coverage = saturate((u - bounds.x) * rowU.w + 0.5) * saturate((bounds.y - u) * rowU.w + 0.5)
                   * saturate((v - bounds.z) * rowV.w + 0.5) * saturate((bounds.w - v) * rowV.w + 0.5);
    if (coverage <= 0.0)
        discard;
    float2 uv = float2(clamp(u, limits.x, limits.y) / misc.z, clamp(v, limits.z, limits.w) / misc.w);
    float3 color = layerTex.SampleLevel(linearSampler, uv, misc.y).rgb;
    if (grade.w > 0.5)
        color = correctColor(color);
    return float4(color, coverage * misc.x);
}

// Una scritta (colori premoltiplicati): rowU/rowV portano la posizione del pixel nella scritta (in pixel), misc.x l'opacità.
float4 psText(VSOut i) : SV_Target
{
    float u = rowU.x * i.pos.x + rowU.y * i.pos.y + rowU.z;
    float v = rowV.x * i.pos.x + rowV.y * i.pos.y + rowV.z;
    return layerTex.SampleLevel(borderSampler, float2(u / misc.z, v / misc.w), 0) * misc.x;
}

// Transizioni. bounds = (peso di «da», peso di «a», spostamento in pixel o posizione del bordo, direzione 0 sinistra 1 destra 2 su 3 giù),
// misc.x = effetto (0 dissolvenza incrociata, 1 dissolvenza al nero/bianco: solo i pesi, misc.y = peso del bianco; 2 scorrimento;
// 3 tendina, misc.y = sfumatura in pixel; 4 copertura; 5 scopertura; 6 iris, bounds.z = raggio del bordo, misc.y = sfumatura in pixel;
// 7 orologio, bounds.z = angolo del bordo, misc.y = sfumatura in radianti; 8 zoom, bounds.z = ingrandimento; 9 persiana, bounds.z = pixel scoperti,
// misc.y = larghezza della striscia; 10 mosaico, bounds.z = lato dei blocchi, bounds.x > 0.5 = si vede «da»; 11 granuli, bounds.x = avanzamento;
// 12 battenti, bounds.z = posizione del bordo, misc.y = sfumatura in pixel; 13 tendina diagonale, bounds.z = posizione del bordo, misc.y = sfumatura;
// 14 cuore, bounds.z = scala in pixel; 15 scacchiera, bounds.y = lato dei quadrati, bounds.z / misc.y = estensione dei pari / dei dispari;
// 16 spirale, bounds.y = giri, bounds.z = posizione del bordo, misc.y = sfumatura), misc.zw = misura.
float4 psTransition(VSOut i) : SV_Target
{
    int2 xy = int2(i.pos.xy);
    if (misc.x < 1.5) {
        float3 a = fromTex.Load(int3(xy, 0)).rgb;
        float3 b = layerTex.Load(int3(xy, 0)).rgb;
        return float4(min(a * bounds.x + b * bounds.y + misc.y, 1.0), 1.0);
    }
    if (misc.x > 5.5 && misc.x < 7.5) {
        float2 d = float2(xy) + 0.5 - float2(misc.z, misc.w) * 0.5;
        float dist = length(d);
        float t;
        if (misc.x < 6.5) {
            t = dist;
        } else {
            t = dist < 1e-4 ? 0.0 : atan2(d.x, -d.y);
            if (t < 0.0)
                t += 6.283185307179586;
        }
        float w = saturate((bounds.z - t) / misc.y + 0.5);
        return float4(lerp(fromTex.Load(int3(xy, 0)).rgb, layerTex.Load(int3(xy, 0)).rgb, w), 1.0);
    }
    int dir = (int)(bounds.w + 0.5);
    bool horizontal = dir < 2;
    bool forward = dir == 0 || dir == 2;
    int size = (int)(horizontal ? misc.z : misc.w);
    int c = horizontal ? xy.x : xy.y;
    if (misc.x > 2.5 && misc.x < 3.5) {
        float d = (forward ? size - 1 - c : c) + 0.5;
        float w = saturate((bounds.z - d) / misc.y + 0.5);
        return float4(lerp(fromTex.Load(int3(xy, 0)).rgb, layerTex.Load(int3(xy, 0)).rgb, w), 1.0);
    }
    if (misc.x > 7.5 && misc.x < 8.5) {
        float2 size2 = float2(misc.z, misc.w);
        float2 src = (float2(xy) + 0.5 - size2 * 0.5) / bounds.z + size2 * 0.5 - 0.5;
        float2 f0 = floor(src);
        float2 fr = src - f0;
        int2 hi = int2(misc.z, misc.w) - 1;
        int2 p0 = clamp(int2(f0), int2(0, 0), hi);
        int2 p1 = clamp(int2(f0) + 1, int2(0, 0), hi);
        float3 top = lerp(fromTex.Load(int3(p0.x, p0.y, 0)).rgb, fromTex.Load(int3(p1.x, p0.y, 0)).rgb, fr.x);
        float3 bottom = lerp(fromTex.Load(int3(p0.x, p1.y, 0)).rgb, fromTex.Load(int3(p1.x, p1.y, 0)).rgb, fr.x);
        float3 b = layerTex.Load(int3(xy, 0)).rgb;
        return float4(min(lerp(top, bottom, fr.y) * bounds.x + b * bounds.y, 1.0), 1.0);
    }
    if (misc.x > 13.5 && misc.x < 14.5) {
        float r = bounds.z;
        bool inside = false;
        if (r > 0.0) {
            float X = (xy.x + 0.5 - misc.z * 0.5) / r;
            float Y = (misc.w * 0.5 - (xy.y + 0.5)) / r;
            float x2 = X * X;
            float a = x2 + Y * Y - 1.0;
            inside = a * a * a - x2 * Y * Y * Y < 0.0;
        }
        float3 color = inside ? layerTex.Load(int3(xy, 0)).rgb : fromTex.Load(int3(xy, 0)).rgb;
        return float4(color, 1.0);
    }
    if (misc.x > 14.5 && misc.x < 15.5) {
        int cell = (int)(bounds.y + 0.5);
        int2 cellIdx = xy / cell;
        int2 local = xy % cell;
        int extent = ((cellIdx.x + cellIdx.y) % 2 == 0) ? (int)(bounds.z + 0.5) : (int)(misc.y + 0.5);
        int dx = abs(2 * local.x + 1 - cell);
        int dy = abs(2 * local.y + 1 - cell);
        float3 color = max(dx, dy) < extent ? layerTex.Load(int3(xy, 0)).rgb : fromTex.Load(int3(xy, 0)).rgb;
        return float4(color, 1.0);
    }
    if (misc.x > 15.5) {
        float2 d = float2(xy) + 0.5 - float2(misc.z, misc.w) * 0.5;
        float dist = length(d);
        float radius = 0.5 * length(float2(misc.z, misc.w));
        float angle = dist < 1e-4 ? 0.0 : atan2(d.x, -d.y);
        if (angle < 0.0)
            angle += 6.283185307179586;
        float key = (bounds.y * min(dist / radius, 1.0) + angle / 6.283185307179586) / (bounds.y + 1.0);
        float w = saturate((bounds.z - key) / misc.y + 0.5);
        return float4(lerp(fromTex.Load(int3(xy, 0)).rgb, layerTex.Load(int3(xy, 0)).rgb, w), 1.0);
    }
    if (misc.x > 10.5 && misc.x < 11.5) {
        uint n = uint(xy.x) * 1973u + uint(xy.y) * 9277u + 89173u;
        n = (n << 13) ^ n;
        n = n * (n * n * 15731u + 789221u) + 1376312589u;
        float h = float(n & 0xFFFFu) / 65536.0;
        float3 color = h < bounds.x ? layerTex.Load(int3(xy, 0)).rgb : fromTex.Load(int3(xy, 0)).rgb;
        return float4(color, 1.0);
    }
    if (misc.x > 11.5 && misc.x < 12.5) {
        float halfSize = size * 0.5;
        float d = abs(c + 0.5 - halfSize);
        if (!forward)
            d = halfSize - d;
        float w = saturate((bounds.z - d) / misc.y + 0.5);
        return float4(lerp(fromTex.Load(int3(xy, 0)).rgb, layerTex.Load(int3(xy, 0)).rgb, w), 1.0);
    }
    if (misc.x > 12.5 && misc.x < 13.5) {
        float2 n = (float2(xy) + 0.5) / float2(misc.z, misc.w);
        float2 corner = float2(dir == 0 || dir == 3 ? 1.0 : 0.0, dir == 0 || dir == 2 ? 1.0 : 0.0);
        float t = (abs(n.x - corner.x) + abs(n.y - corner.y)) * 0.5;
        float w = saturate((bounds.z - t) / misc.y + 0.5);
        return float4(lerp(fromTex.Load(int3(xy, 0)).rgb, layerTex.Load(int3(xy, 0)).rgb, w), 1.0);
    }
    if (misc.x > 9.5 && misc.x < 10.5) {
        int block = (int)(bounds.z + 0.5);
        int2 q = min((xy / block) * block + block / 2, int2(misc.z, misc.w) - 1);
        float3 color = bounds.x > 0.5 ? fromTex.Load(int3(q, 0)).rgb : layerTex.Load(int3(q, 0)).rgb;
        return float4(color, 1.0);
    }
    if (misc.x > 8.5 && misc.x < 9.5) {
        int band = (int)(misc.y + 0.5);
        int reveal = (int)(bounds.z + 0.5);
        int inBand = c % band;
        int offset = forward ? band - 1 - inBand : inBand;
        float3 color = offset < reveal ? layerTex.Load(int3(xy, 0)).rgb : fromTex.Load(int3(xy, 0)).rgb;
        return float4(color, 1.0);
    }
    int shift = (int)(bounds.z + 0.5);
    int pos = forward ? c : size - 1 - c;
    bool fromSide = pos < size - shift;
    int aOff = (misc.x > 3.5 && misc.x < 4.5) ? 0 : shift;
    int bOff = misc.x > 4.5 ? 0 : size - shift;
    int sx = fromSide ? pos + aOff : pos - bOff;
    int src = forward ? sx : size - 1 - sx;
    int2 at = horizontal ? int2(src, xy.y) : int2(xy.x, src);
    float3 color = fromSide ? fromTex.Load(int3(at, 0)).rgb : layerTex.Load(int3(at, 0)).rgb;
    return float4(color, 1.0);
}

float4 psCopy(VSOut i) : SV_Target
{
    return float4(layerTex.Load(int3(int2(i.pos.xy), 0)).rgb, 1.0);
}
)hlsl";

}  // namespace

bool GpuFrameConverter::Impl::ensureLayerResources()
{
    if (layerReady)
        return true;
    const ComPtr<ID3DBlob> layerCode = compileShader(kLayerShaders, "psLayer", "ps_5_0");
    const ComPtr<ID3DBlob> copyCode = compileShader(kLayerShaders, "psCopy", "ps_5_0");
    const ComPtr<ID3DBlob> textCode = compileShader(kLayerShaders, "psText", "ps_5_0");
    const ComPtr<ID3DBlob> transitionCode = compileShader(kLayerShaders, "psTransition", "ps_5_0");
    if (!layerCode || !copyCode || !textCode || !transitionCode)
        return false;
    if (FAILED(device->CreatePixelShader(layerCode->GetBufferPointer(), layerCode->GetBufferSize(), nullptr, &psLayer))
        || FAILED(device->CreatePixelShader(copyCode->GetBufferPointer(), copyCode->GetBufferSize(), nullptr, &psCopy))
        || FAILED(device->CreatePixelShader(textCode->GetBufferPointer(), textCode->GetBufferSize(), nullptr, &psText))
        || FAILED(device->CreatePixelShader(transitionCode->GetBufferPointer(), transitionCode->GetBufferSize(), nullptr, &psTransition)))
        return false;
    scratch = makeTexture(width, height, DXGI_FORMAT_R16G16B16A16_FLOAT, D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE);
    if (!scratch || FAILED(device->CreateRenderTargetView(scratch.Get(), nullptr, &scratchTarget)))
        return false;
    D3D11_BUFFER_DESC bufferDesc{};
    bufferDesc.ByteWidth = 5 * 16;
    bufferDesc.Usage = D3D11_USAGE_DEFAULT;
    bufferDesc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    if (FAILED(device->CreateBuffer(&bufferDesc, nullptr, &layerParams)))
        return false;
    bufferDesc.ByteWidth = 8 * 16;  // la correzione colore (b2)
    if (FAILED(device->CreateBuffer(&bufferDesc, nullptr, &colorParams)))
        return false;
    // La tabella delle curve RGB (256 x 1): senza, le curve non si applicano ma il resto funziona.
    curveTexture = makeTexture(256, 1, DXGI_FORMAT_R16G16B16A16_FLOAT, D3D11_BIND_SHADER_RESOURCE);
    if (!curveTexture || FAILED(device->CreateShaderResourceView(curveTexture.Get(), nullptr, &curveView))) {
        curveTexture.Reset();
        curveView.Reset();
    }
    // Colore del livello sopra quello che c'è, con la copertura come alfa; l'alfa del fotogramma non cambia.
    D3D11_BLEND_DESC blendDesc{};
    blendDesc.RenderTarget[0].BlendEnable = TRUE;
    blendDesc.RenderTarget[0].SrcBlend = D3D11_BLEND_SRC_ALPHA;
    blendDesc.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
    blendDesc.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
    blendDesc.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ZERO;
    blendDesc.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ONE;
    blendDesc.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
    blendDesc.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    if (FAILED(device->CreateBlendState(&blendDesc, &layerBlend)))
        return false;
    // La scritta è premoltiplicata: colore + quello che c'è sotto per (1 - alfa).
    blendDesc.RenderTarget[0].SrcBlend = D3D11_BLEND_ONE;
    if (FAILED(device->CreateBlendState(&blendDesc, &textBlend)))
        return false;
    layerReady = true;
    return true;
}

GpuFrameConverter::Impl::SourceTexture* GpuFrameConverter::Impl::uploadSource(const BgraImage& source)
{
    if (source.data == nullptr || source.width <= 0 || source.height <= 0 || source.stride < source.width * 4)
        return nullptr;
    // Poche misure alla volta: se ne cambiano troppe si riparte da capo.
    if (sources.size() > 8)
        sources.clear();
    SourceTexture& entry = sources[{source.width, source.height}];
    if (!entry.texture) {
        entry.texture = makeTexture(source.width, source.height, DXGI_FORMAT_B8G8R8A8_UNORM, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET,
                                    D3D11_USAGE_DEFAULT, 0, 0, D3D11_RESOURCE_MISC_GENERATE_MIPS);
        if (!entry.texture || FAILED(device->CreateShaderResourceView(entry.texture.Get(), nullptr, &entry.view))) {
            sources.erase({source.width, source.height});
            return nullptr;
        }
    }
    context->UpdateSubresource(entry.texture.Get(), 0, nullptr, source.data, static_cast<UINT>(source.stride), 0);
    return &entry;
}

bool GpuFrameConverter::clearCanvas(float r, float g, float b)
{
    Impl& d = *impl_;
    const float color[4] = {r, g, b, 1.0f};
    d.context->ClearRenderTargetView(d.rgbTarget.Get(), color);
    return true;
}

bool GpuFrameConverter::setCanvasBgra(const BgraImage& image)
{
    Impl& d = *impl_;
    if (image.width != d.width || image.height != d.height || !d.ensureLayerResources())
        return false;
    const Impl::SourceTexture* texture = d.uploadSource(image);
    if (texture == nullptr)
        return false;
    ID3D11ShaderResourceView* views[4] = {nullptr, nullptr, nullptr, texture->view.Get()};
    d.pass(d.rgbTarget.Get(), 0, 0, d.width, d.height, d.psCopy.Get(), views, 4);
    return true;
}

bool GpuFrameConverter::drawLayer(const BgraImage& source, const Transform& transform)
{
    Impl& d = *impl_;
    if (source.data == nullptr || source.width <= 0 || source.height <= 0)
        return false;
    if (normalized(transform).opacity <= 0.0)
        return true;  // niente da disegnare
    if (!d.ensureLayerResources())
        return false;
    const Impl::SourceTexture* texture = d.uploadSource(source);
    if (texture == nullptr)
        return false;
    return d.drawLayerView(texture->view.Get(), source.width, source.height, transform);
}

bool GpuFrameConverter::drawNv12(const AVFrame* nv12, const GpuColorSpace& colors, const Transform& transform)
{
    Impl& d = *impl_;
    if (nv12 == nullptr || nv12->format != AV_PIX_FMT_NV12 || nv12->width <= 0 || nv12->height <= 0 || nv12->data[0] == nullptr
        || nv12->data[1] == nullptr || nv12->linesize[0] <= 0 || nv12->linesize[1] <= 0)
        return false;
    const Transform t = normalized(transform);
    if (t.opacity <= 0.0)
        return true;
    if (!d.ensureLayerResources())
        return false;
    const int w = nv12->width;
    const int h = nv12->height;
    Impl::Nv12Source* found = d.nv12Source(w, h);
    if (found == nullptr)
        return false;
    Impl::Nv12Source& source = *found;
    d.context->UpdateSubresource(source.y.Get(), 0, nullptr, nv12->data[0], static_cast<UINT>(nv12->linesize[0]), 0);
    d.context->UpdateSubresource(source.uv.Get(), 0, nullptr, nv12->data[1], static_cast<UINT>(nv12->linesize[1]), 0);
    d.setParams(colors);
    ID3D11ShaderResourceView* views[2] = {source.yView.Get(), source.uvView.Get()};
    d.pass(source.rgbTarget.Get(), 0, 0, w, h, d.psToRgb.Get(), views, 2);
    return d.drawLayerView(source.rgbView.Get(), w, h, t);
}

GpuFrameConverter::Impl::Nv12Source* GpuFrameConverter::Impl::nv12Source(int w, int h)
{
    const int cw = (w + 1) / 2;
    const int ch = (h + 1) / 2;
    if (nv12Sources.size() > 4)
        nv12Sources.clear();
    Nv12Source& source = nv12Sources[{w, h}];
    if (!source.y) {
        source.y = makeTexture(w, h, DXGI_FORMAT_R8_UNORM, D3D11_BIND_SHADER_RESOURCE);
        source.uv = makeTexture(cw, ch, DXGI_FORMAT_R8G8_UNORM, D3D11_BIND_SHADER_RESOURCE);
        source.rgb = makeTexture(w, h, DXGI_FORMAT_R16G16B16A16_FLOAT, D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE,
                                 D3D11_USAGE_DEFAULT, 0, 0, D3D11_RESOURCE_MISC_GENERATE_MIPS);
        if (!source.y || !source.uv || !source.rgb || FAILED(device->CreateShaderResourceView(source.y.Get(), nullptr, &source.yView))
            || FAILED(device->CreateShaderResourceView(source.uv.Get(), nullptr, &source.uvView))
            || FAILED(device->CreateShaderResourceView(source.rgb.Get(), nullptr, &source.rgbView))
            || FAILED(device->CreateRenderTargetView(source.rgb.Get(), nullptr, &source.rgbTarget))) {
            nv12Sources.erase({w, h});
            return nullptr;
        }
    }
    return &source;
}

bool GpuFrameConverter::drawD3d11Frame(const AVFrame* frame, const GpuColorSpace& colors, const Transform& transform, std::string* why)
{
    const auto no = [&](const std::string& reason) {
        if (why != nullptr)
            *why = reason;
        return false;
    };
    Impl& d = *impl_;
    if (frame == nullptr || frame->format != AV_PIX_FMT_D3D11 || frame->hw_frames_ctx == nullptr || frame->data[0] == nullptr
        || frame->width <= 0 || frame->height <= 0 || (frame->width & 1) != 0 || (frame->height & 1) != 0)
        return no("fotogramma non adatto (formato o misura dispari)");
    const auto* frames = reinterpret_cast<const AVHWFramesContext*>(frame->hw_frames_ctx->data);
    if (frames->sw_format != AV_PIX_FMT_NV12)
        return no(std::string("formato dei fotogrammi del decoder non NV12 (") + av_get_pix_fmt_name(frames->sw_format) + ")");
    auto* decoded = reinterpret_cast<ID3D11Texture2D*>(frame->data[0]);
    const UINT slice = static_cast<UINT>(reinterpret_cast<std::intptr_t>(frame->data[1]));
    ComPtr<ID3D11Device> owner;
    decoded->GetDevice(&owner);
    // Lo stesso oggetto può dare puntatori diversi per interfacce diverse: si confronta l'identità COM (IUnknown).
    ComPtr<IUnknown> ownerIdentity, ourIdentity;
    if (owner)
        owner.As(&ownerIdentity);
    d.device->QueryInterface(IID_PPV_ARGS(&ourIdentity));
    if (!ownerIdentity || !ourIdentity || ownerIdentity.Get() != ourIdentity.Get()) {
        const auto* deviceContext = frames->device_ctx;
        const auto* hardware = deviceContext != nullptr ? static_cast<const AVD3D11VADeviceContext*>(deviceContext->hwctx) : nullptr;
        char text[256];
        std::snprintf(text, sizeof text, "il decoder usa un altro dispositivo D3D11 (nostro %p, texture %p, contesto FFmpeg %p, tipo %d)",
                      static_cast<void*>(ourIdentity.Get()), static_cast<void*>(ownerIdentity.Get()),
                      hardware != nullptr ? static_cast<void*>(hardware->device) : nullptr,
                      deviceContext != nullptr ? static_cast<int>(deviceContext->type) : -1);
        return no(text);
    }
    D3D11_TEXTURE2D_DESC desc{};
    decoded->GetDesc(&desc);
    const int w = frame->width;
    const int h = frame->height;
    if (desc.Format != DXGI_FORMAT_NV12 || desc.Width < static_cast<UINT>(w) || desc.Height < static_cast<UINT>(h) || slice >= desc.ArraySize)
        return no("texture del decoder inattesa (formato " + std::to_string(desc.Format) + ", " + std::to_string(desc.Width) + "x"
                  + std::to_string(desc.Height) + ", indice " + std::to_string(slice) + "/" + std::to_string(desc.ArraySize) + ")");
    const Transform t = normalized(transform);
    if (t.opacity <= 0.0)
        return true;
    if (!d.ensureLayerResources())
        return no("risorse dei livelli non create");
    Impl::Nv12Source* found = d.nv12Source(w, h);
    if (found == nullptr)
        return no("texture di conversione non create");
    Impl::Nv12Source& source = *found;
    if (!source.packed) {
        if (source.packedFailed)
            return no("texture NV12 non creabile su questa scheda");
        source.packedFailed = true;  // si toglie solo se tutto va bene: se questa scheda non lo sa fare non si riprova a ogni fotogramma
        D3D11_TEXTURE2D_DESC packed{};
        packed.Width = static_cast<UINT>(w);
        packed.Height = static_cast<UINT>(h);
        packed.MipLevels = 1;
        packed.ArraySize = 1;
        packed.Format = DXGI_FORMAT_NV12;
        packed.SampleDesc.Count = 1;
        packed.Usage = D3D11_USAGE_DEFAULT;
        packed.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        D3D11_SHADER_RESOURCE_VIEW_DESC view{};
        view.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
        view.Texture2D.MipLevels = 1;
        ComPtr<ID3D11Texture2D> texture;
        ComPtr<ID3D11ShaderResourceView> yView, uvView;
        HRESULT result = d.device->CreateTexture2D(&packed, nullptr, &texture);
        if (FAILED(result))
            return no("texture NV12 non creabile (errore " + std::to_string(static_cast<unsigned long>(result)) + ")");
        view.Format = DXGI_FORMAT_R8_UNORM;
        result = d.device->CreateShaderResourceView(texture.Get(), &view, &yView);
        if (FAILED(result))
            return no("vista del piano Y non creabile (errore " + std::to_string(static_cast<unsigned long>(result)) + ")");
        view.Format = DXGI_FORMAT_R8G8_UNORM;
        result = d.device->CreateShaderResourceView(texture.Get(), &view, &uvView);
        if (FAILED(result))
            return no("vista dei piani UV non creabile (errore " + std::to_string(static_cast<unsigned long>(result)) + ")");
        source.packed = texture;
        source.packedY = yView;
        source.packedUV = uvView;
        source.packedFailed = false;
    }
    const D3D11_BOX box{0, 0, 0, static_cast<UINT>(w), static_cast<UINT>(h), 1};
    d.context->CopySubresourceRegion(source.packed.Get(), 0, 0, 0, 0, decoded, D3D11CalcSubresource(0, slice, desc.MipLevels), &box);
    d.setParams(colors);
    ID3D11ShaderResourceView* views[2] = {source.packedY.Get(), source.packedUV.Get()};
    d.pass(source.rgbTarget.Get(), 0, 0, w, h, d.psToRgb.Get(), views, 2);
    return d.drawLayerView(source.rgbView.Get(), w, h, t);
}

bool GpuFrameConverter::Impl::drawLayerView(ID3D11ShaderResourceView* view, int sourceWidth, int sourceHeight, const Transform& transform)
{
    const Transform t = normalized(transform);
    if (t.opacity <= 0.0)
        return true;
    const TransformGeometry g = computeGeometry(t, sourceWidth, sourceHeight, width, height);
    const PixelBounds box = pixelBounds(g.corners, width, height);
    if (box.empty())
        return true;
    const Affine inv = g.toProject.inverse();
    const float lenX = static_cast<float>(std::hypot(g.toProject.a, g.toProject.b));
    const float lenY = static_cast<float>(std::hypot(g.toProject.c, g.toProject.d));
    // Quanto si rimpicciolisce il file: da qui il livello di mip (rimpicciolito 4 volte = livello 2).
    const double scale = std::sqrt(std::abs(g.toProject.a * g.toProject.d - g.toProject.b * g.toProject.c));
    const float lod = scale > 0.0 && scale < 1.0 ? static_cast<float>(std::log2(1.0 / scale)) : 0.0f;
    // I mipmap servono solo se il file si rimpicciolisce: a scala 100% o più grande si legge il livello 0.
    if (lod > 0.0f)
        context->GenerateMips(view);
    // I pixel leggibili restano dentro la parte visibile (così non entra il colore di quello ritagliato).
    const int minIx = std::clamp(static_cast<int>(std::floor(g.sourceLeft)), 0, sourceWidth - 1);
    const int maxIx = std::clamp(static_cast<int>(std::ceil(g.sourceRight)) - 1, minIx, sourceWidth - 1);
    const int minIy = std::clamp(static_cast<int>(std::floor(g.sourceTop)), 0, sourceHeight - 1);
    const int maxIy = std::clamp(static_cast<int>(std::ceil(g.sourceBottom)) - 1, minIy, sourceHeight - 1);

    const float values[20] = {
        static_cast<float>(inv.a), static_cast<float>(inv.c), static_cast<float>(inv.tx), lenX,
        static_cast<float>(inv.b), static_cast<float>(inv.d), static_cast<float>(inv.ty), lenY,
        static_cast<float>(g.sourceLeft), static_cast<float>(g.sourceRight), static_cast<float>(g.sourceTop), static_cast<float>(g.sourceBottom),
        static_cast<float>(minIx) + 0.5f, static_cast<float>(maxIx) + 0.5f, static_cast<float>(minIy) + 0.5f, static_cast<float>(maxIy) + 0.5f,
        static_cast<float>(t.opacity), lod, static_cast<float>(sourceWidth), static_cast<float>(sourceHeight),
    };
    context->UpdateSubresource(layerParams.Get(), 0, nullptr, values, 0, 0);
    // La correzione colore del pezzo: sempre scritta (anche neutra), così il livello non usa i valori di quello prima.
    const ColorGains cg = colorGains(t);
    // La LUT .cube (se ce n'è una che si legge): il cubo sulla GPU e i suoi parametri.
    std::shared_ptr<const CubeLut> cube;
    if (!t.lutFile.empty() && t.lutIntensity > 0.0)
        cube = cachedCubeLut(t.lutFile);
    ID3D11ShaderResourceView* lutSrv = cube ? ensureLutTexture(cube) : nullptr;
    const float lutIntensity = lutSrv != nullptr ? static_cast<float>(t.lutIntensity) : 0.0f;
    // Le curve RGB: la tabella (256 x 1, mezza precisione) riscritta per questo livello, solo se ce ne sono.
    ID3D11ShaderResourceView* curvesView = nullptr;
    if (!t.curves.neutral() && curveTexture) {
        const CurveTables tables = curveTables(t.curves);
        std::vector<std::uint16_t> texels(256 * 4);
        for (std::size_t i = 0; i < 256; ++i) {
            texels[i * 4 + 0] = floatToHalfBits(tables[0][i]);
            texels[i * 4 + 1] = floatToHalfBits(tables[1][i]);
            texels[i * 4 + 2] = floatToHalfBits(tables[2][i]);
            texels[i * 4 + 3] = floatToHalfBits(1.0f);
        }
        context->UpdateSubresource(curveTexture.Get(), 0, nullptr, texels.data(), 256 * 8, 0);
        curvesView = curveView.Get();
    }
    const CubeLut empty{};
    const CubeLut& lut = cube ? *cube : empty;
    const auto domainInverse = [&](std::size_t c) { return lutSrv != nullptr ? 1.0f / (lut.domainMax[c] - lut.domainMin[c]) : 1.0f; };
    const float color[32] = {static_cast<float>(cg.red), static_cast<float>(cg.green), static_cast<float>(cg.blue),
                             static_cast<float>(cg.contrast), static_cast<float>(cg.saturation), static_cast<float>(cg.shadows),
                             static_cast<float>(cg.highlights), t.hasColorCorrection() ? 1.0f : 0.0f,
                             static_cast<float>(cg.lift[0]), static_cast<float>(cg.lift[1]), static_cast<float>(cg.lift[2]), 0.0f,
                             static_cast<float>(cg.gain[0]), static_cast<float>(cg.gain[1]), static_cast<float>(cg.gain[2]), 0.0f,
                             static_cast<float>(cg.gammaExp[0]), static_cast<float>(cg.gammaExp[1]), static_cast<float>(cg.gammaExp[2]), 0.0f,
                             lutIntensity, static_cast<float>(lut.size), curvesView != nullptr ? 1.0f : 0.0f, 0.0f,
                             lut.domainMin[0], lut.domainMin[1], lut.domainMin[2], 0.0f,
                             domainInverse(0), domainInverse(1), domainInverse(2), 0.0f};
    context->UpdateSubresource(colorParams.Get(), 0, nullptr, color, 0, 0);
    ID3D11ShaderResourceView* views[6] = {nullptr, nullptr, nullptr, view, lutSrv, curvesView};
    pass(rgbTarget.Get(), box.x0, box.y0, box.x1 - box.x0, box.y1 - box.y0, psLayer.Get(), views, 6, layerBlend.Get());
    return true;
}

ID3D11ShaderResourceView* GpuFrameConverter::Impl::ensureLutTexture(const std::shared_ptr<const CubeLut>& cube)
{
    if (lutSource == cube)
        return lutView.Get();
    lutSource.reset();
    lutTexture.Reset();
    lutView.Reset();
    const int n = cube->size;
    const std::size_t points = static_cast<std::size_t>(n) * n * n;
    if (n < 2 || cube->data.size() < points * 3)
        return nullptr;
    // RGBA in mezza precisione (si filtra anche sulle GPU più semplici): x = rosso, y = verde, z = blu.
    std::vector<std::uint16_t> texels(points * 4);
    for (std::size_t i = 0; i < points; ++i) {
        texels[i * 4 + 0] = floatToHalfBits(cube->data[i * 3 + 0]);
        texels[i * 4 + 1] = floatToHalfBits(cube->data[i * 3 + 1]);
        texels[i * 4 + 2] = floatToHalfBits(cube->data[i * 3 + 2]);
        texels[i * 4 + 3] = floatToHalfBits(1.0f);
    }
    D3D11_TEXTURE3D_DESC desc{};
    desc.Width = static_cast<UINT>(n);
    desc.Height = static_cast<UINT>(n);
    desc.Depth = static_cast<UINT>(n);
    desc.MipLevels = 1;
    desc.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
    desc.Usage = D3D11_USAGE_IMMUTABLE;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA init{};
    init.pSysMem = texels.data();
    init.SysMemPitch = static_cast<UINT>(n) * 8;
    init.SysMemSlicePitch = static_cast<UINT>(n) * static_cast<UINT>(n) * 8;
    if (FAILED(device->CreateTexture3D(&desc, &init, &lutTexture)) || FAILED(device->CreateShaderResourceView(lutTexture.Get(), nullptr, &lutView))) {
        lutTexture.Reset();
        lutView.Reset();
        return nullptr;
    }
    lutSource = cube;
    return lutView.Get();
}

bool GpuFrameConverter::supportsTransition(const std::string& transitionId)
{
    const Transition* transition = findTransition(transitionId);
    return transition != nullptr && transition->gpu(2, 2, 0.0, TransitionParams{}).supported;
}

bool GpuFrameConverter::blendTransition(GpuFrameConverter& to, const std::string& transitionId, double progress, const TransitionParams& params)
{
    Impl& d = *impl_;
    Impl& other = *to.impl_;
    if (other.width != d.width || other.height != d.height || other.device != d.device || !d.ensureLayerResources())
        return false;
    const Transition* transition = findTransition(transitionId);
    if (transition == nullptr)
        return false;
    const GpuTransition gpu = transition->gpu(d.width, d.height, progress, params);
    if (!gpu.supported)
        return false;
    const float values[20] = {
        0, 0, 0, 0, 0, 0, 0, 0,
        gpu.weightFrom, gpu.weightTo, gpu.shift, static_cast<float>(static_cast<int>(params.direction)),
        0, 0, 0, 0,
        static_cast<float>(static_cast<int>(gpu.effect)), gpu.extra, static_cast<float>(d.width), static_cast<float>(d.height),
    };
    d.context->UpdateSubresource(d.layerParams.Get(), 0, nullptr, values, 0, 0);
    ID3D11ShaderResourceView* views[4] = {nullptr, nullptr, d.rgbView.Get(), other.rgbView.Get()};
    d.pass(d.scratchTarget.Get(), 0, 0, d.width, d.height, d.psTransition.Get(), views, 4);
    d.context->CopyResource(d.rgbTex.Get(), d.scratch.Get());
    return true;
}

std::shared_ptr<GpuTextImage> GpuFrameConverter::createText(const TextImage& image)
{
    Impl& d = *impl_;
    if (image.empty() || image.rgba.size() < static_cast<std::size_t>(image.width) * image.height * 4)
        return nullptr;
    auto text = std::make_shared<GpuTextImage>();
    text->x = image.x;
    text->y = image.y;
    text->width = image.width;
    text->height = image.height;
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = static_cast<UINT>(image.width);
    desc.Height = static_cast<UINT>(image.height);
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_IMMUTABLE;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA data{};
    data.pSysMem = image.rgba.data();
    data.SysMemPitch = static_cast<UINT>(image.width) * 4;
    if (FAILED(d.device->CreateTexture2D(&desc, &data, &text->texture)) || FAILED(d.device->CreateShaderResourceView(text->texture.Get(), nullptr, &text->view)))
        return nullptr;
    return text;
}

bool GpuFrameConverter::drawText(const GpuTextImage& text, const Transform& transform, double pivotX, double pivotY, double opacity)
{
    Impl& d = *impl_;
    const double op = std::clamp(opacity, 0.0, 1.0);
    if (op <= 0.0)
        return true;
    if (!d.ensureLayerResources())
        return false;
    // Dal pixel del fotogramma al pixel della scritta: la stessa geometria di transformTextImage.
    const Transform t = normalized(transform);
    Affine forward;  // identità: la scritta sta dov'è
    if (t.movesPicture()) {
        forward = linearPart(t);
        forward.tx = pivotX + t.posX - (forward.a * pivotX + forward.c * pivotY);
        forward.ty = pivotY + t.posY - (forward.b * pivotX + forward.d * pivotY);
    }
    const Affine inverse = forward.inverse();
    const double left = text.x;
    const double top = text.y;
    const double right = text.x + text.width;
    const double bottom = text.y + text.height;
    const PixelBounds box = pixelBounds({forward.apply(left, top), forward.apply(right, top), forward.apply(right, bottom), forward.apply(left, bottom)},
                                        d.width, d.height);
    if (box.empty())
        return true;
    const float values[20] = {
        static_cast<float>(inverse.a), static_cast<float>(inverse.c), static_cast<float>(inverse.tx - text.x), 0.0f,
        static_cast<float>(inverse.b), static_cast<float>(inverse.d), static_cast<float>(inverse.ty - text.y), 0.0f,
        0.0f, 0.0f, 0.0f, 0.0f,
        0.0f, 0.0f, 0.0f, 0.0f,
        static_cast<float>(op), 0.0f, static_cast<float>(text.width), static_cast<float>(text.height),
    };
    d.context->UpdateSubresource(d.layerParams.Get(), 0, nullptr, values, 0, 0);
    ID3D11ShaderResourceView* views[4] = {nullptr, nullptr, nullptr, text.view.Get()};
    d.pass(d.rgbTarget.Get(), box.x0, box.y0, box.x1 - box.x0, box.y1 - box.y0, d.psText.Get(), views, 4, d.textBlend.Get());
    return true;
}

}  // namespace editor::core

#else  // altri sistemi

namespace editor::core {

bool GpuFrameConverter::clearCanvas(float, float, float) { return false; }
bool GpuFrameConverter::setCanvasBgra(const BgraImage&) { return false; }
bool GpuFrameConverter::drawLayer(const BgraImage&, const Transform&) { return false; }
bool GpuFrameConverter::drawNv12(const AVFrame*, const GpuColorSpace&, const Transform&) { return false; }
bool GpuFrameConverter::drawD3d11Frame(const AVFrame*, const GpuColorSpace&, const Transform&, std::string* why)
{
    if (why != nullptr)
        *why = "solo Windows";
    return false;
}
std::shared_ptr<GpuTextImage> GpuFrameConverter::createText(const TextImage&) { return nullptr; }
bool GpuFrameConverter::supportsTransition(const std::string&) { return false; }
bool GpuFrameConverter::blendTransition(GpuFrameConverter&, const std::string&, double, const TransitionParams&) { return false; }
bool GpuFrameConverter::drawText(const GpuTextImage&, const Transform&, double, double, double) { return false; }

}  // namespace editor::core

#endif
