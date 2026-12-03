#include "EditorCore/GpuScopes.h"

#ifdef _WIN32

#include "EditorCore/GpuInternal.h"

#include <algorithm>
#include <vector>

using Microsoft::WRL::ComPtr;

namespace editor::core {

namespace {

constexpr int kMaxColumns = 4096;
constexpr int kHistogramEntries = 4 * kScopeLevels;  // R, G, B, luminanza
constexpr int kVectorscopeEntries = kVectorscopeSize * kVectorscopeSize;

// Un thread per pixel: legge il pixel e somma 1 nei contatori (somme atomiche). Disposizione di `counts`, in uint:
//   [0, 1024)                          istogramma: canale * 256 + livello (0 = R, 1 = G, 2 = B, 3 = luminanza)
//   [1024, 1024 + W*256)               forma d'onda: colonna * 256 + luminanza
//   [1024 + (1 + c) * W*256, ...)      parade del canale c (0 = R, 1 = G, 2 = B): colonna * 256 + livello
//   [1024 + 4 * W*256, ... + 65536)    vettorscopio: Cr * 256 + Cb (128 = nessun colore, come ScopeData::vectorscope)
const char* const kShader = R"hlsl(
cbuffer Params : register(b0) { uint width; uint height; float kr; float kb; }
Texture2D<float4> src : register(t0);
RWStructuredBuffer<uint> counts : register(u0);

[numthreads(16, 16, 1)]
void cs(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= width || id.y >= height)
        return;
    float3 c = src.Load(int3(id.x, id.y, 0)).rgb;
    uint3 v = (uint3)(c * 255.0 + 0.5);
    float kg = 1.0 - kr - kb;
    uint luma = (uint)clamp(kr * v.x + kg * v.y + kb * v.z + 0.5, 0.0, 255.0);
    uint plane = width * 256;
    InterlockedAdd(counts[v.x], 1);
    InterlockedAdd(counts[256 + v.y], 1);
    InterlockedAdd(counts[512 + v.z], 1);
    InterlockedAdd(counts[768 + luma], 1);
    InterlockedAdd(counts[1024 + id.x * 256 + luma], 1);
    InterlockedAdd(counts[1024 + plane + id.x * 256 + v.x], 1);
    InterlockedAdd(counts[1024 + 2 * plane + id.x * 256 + v.y], 1);
    InterlockedAdd(counts[1024 + 3 * plane + id.x * 256 + v.z], 1);
    // Vettorscopio: Cb e Cr da -0.5..0.5, bin = floor(c * 255 + 128.5 + 1e-4) (la stessa formula della CPU, margine compreso).
    float yn = (kr * v.x + kg * v.y + kb * v.z) / 255.0;
    int cbBin = clamp((int)floor((v.z / 255.0 - yn) / (2.0 * (1.0 - kb)) * 255.0 + 128.5 + 1e-4), 0, 255);
    int crBin = clamp((int)floor((v.x / 255.0 - yn) / (2.0 * (1.0 - kr)) * 255.0 + 128.5 + 1e-4), 0, 255);
    InterlockedAdd(counts[1024 + 4 * plane + crBin * 256 + cbBin], 1);
}
)hlsl";

struct Params
{
    UINT width;
    UINT height;
    float kr;
    float kb;
};

}  // namespace

struct GpuScopes::Impl
{
    GpuDevice* gpu = nullptr;
    ID3D11Device* device = nullptr;
    ID3D11DeviceContext* context = nullptr;
    ComPtr<ID3D11ComputeShader> shader;
    ComPtr<ID3D11Buffer> constants;

    // Le risorse che dipendono dalla misura (rifatte se cambia).
    int width = 0;
    int height = 0;
    ComPtr<ID3D11Texture2D> texture;
    ComPtr<ID3D11ShaderResourceView> textureView;
    ComPtr<ID3D11Buffer> counts;
    ComPtr<ID3D11UnorderedAccessView> countsView;
    ComPtr<ID3D11Buffer> staging;
    std::vector<std::uint32_t> zeros;

    bool init()
    {
        ComPtr<ID3DBlob> code = compileShader(kShader, "cs", "cs_5_0");
        if (!code || FAILED(device->CreateComputeShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, &shader)))
            return false;
        D3D11_BUFFER_DESC desc{};
        desc.ByteWidth = sizeof(Params);
        desc.Usage = D3D11_USAGE_DEFAULT;
        desc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        return SUCCEEDED(device->CreateBuffer(&desc, nullptr, &constants));
    }

    bool ensureSize(int w, int h)
    {
        if (w == width && h == height && texture && counts)
            return true;
        width = height = 0;
        texture.Reset();
        textureView.Reset();
        counts.Reset();
        countsView.Reset();
        staging.Reset();

        D3D11_TEXTURE2D_DESC td{};
        td.Width = static_cast<UINT>(w);
        td.Height = static_cast<UINT>(h);
        td.MipLevels = 1;
        td.ArraySize = 1;
        td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_DEFAULT;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        if (FAILED(device->CreateTexture2D(&td, nullptr, &texture)) || FAILED(device->CreateShaderResourceView(texture.Get(), nullptr, &textureView)))
            return false;

        const UINT entries = static_cast<UINT>(kHistogramEntries + 4 * w * kScopeLevels + kVectorscopeEntries);
        D3D11_BUFFER_DESC bd{};
        bd.ByteWidth = entries * sizeof(std::uint32_t);
        bd.Usage = D3D11_USAGE_DEFAULT;
        bd.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
        bd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
        bd.StructureByteStride = sizeof(std::uint32_t);
        if (FAILED(device->CreateBuffer(&bd, nullptr, &counts)))
            return false;
        D3D11_UNORDERED_ACCESS_VIEW_DESC uv{};
        uv.Format = DXGI_FORMAT_UNKNOWN;
        uv.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
        uv.Buffer.FirstElement = 0;
        uv.Buffer.NumElements = entries;
        if (FAILED(device->CreateUnorderedAccessView(counts.Get(), &uv, &countsView)))
            return false;
        D3D11_BUFFER_DESC sd = bd;
        sd.Usage = D3D11_USAGE_STAGING;
        sd.BindFlags = 0;
        sd.MiscFlags = 0;
        sd.StructureByteStride = 0;
        sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        if (FAILED(device->CreateBuffer(&sd, nullptr, &staging)))
            return false;
        zeros.assign(entries, 0u);
        width = w;
        height = h;
        return true;
    }
};

GpuScopes::GpuScopes() = default;
GpuScopes::~GpuScopes() = default;

std::unique_ptr<GpuScopes> GpuScopes::create(GpuDevice& device)
{
    std::unique_ptr<GpuScopes> scopes(new GpuScopes);
    scopes->impl_ = std::make_unique<Impl>();
    scopes->impl_->gpu = &device;
    scopes->impl_->device = device.impl().device.Get();
    scopes->impl_->context = device.impl().context.Get();
    if (!scopes->impl_->init())
        return nullptr;
    return scopes;
}

bool GpuScopes::compute(const std::uint8_t* pixels, int stride, int width, int height, bool bt709, ScopeData& out)
{
    out = ScopeData{};
    if (pixels == nullptr || width <= 0 || height <= 0 || width > kMaxColumns || stride < width * 4)
        return false;
    Impl& g = *impl_;
    if (!g.ensureSize(width, height))
        return false;
    ID3D11DeviceContext* ctx = g.context;

    ctx->UpdateSubresource(g.texture.Get(), 0, nullptr, pixels, static_cast<UINT>(stride), 0);
    ctx->UpdateSubresource(g.counts.Get(), 0, nullptr, g.zeros.data(), 0, 0);  // contatori a zero
    const Params params{static_cast<UINT>(width), static_cast<UINT>(height), bt709 ? 0.2126f : 0.299f, bt709 ? 0.0722f : 0.114f};
    ctx->UpdateSubresource(g.constants.Get(), 0, nullptr, &params, 0, 0);

    ctx->CSSetShader(g.shader.Get(), nullptr, 0);
    ID3D11Buffer* constants = g.constants.Get();
    ctx->CSSetConstantBuffers(0, 1, &constants);
    ID3D11ShaderResourceView* view = g.textureView.Get();
    ctx->CSSetShaderResources(0, 1, &view);
    ID3D11UnorderedAccessView* uav = g.countsView.Get();
    ctx->CSSetUnorderedAccessViews(0, 1, &uav, nullptr);
    ctx->Dispatch(static_cast<UINT>((width + 15) / 16), static_cast<UINT>((height + 15) / 16), 1);
    // Si sciolgono i legami (la stessa risorsa può poi essere copiata).
    ID3D11UnorderedAccessView* noUav = nullptr;
    ctx->CSSetUnorderedAccessViews(0, 1, &noUav, nullptr);
    ID3D11ShaderResourceView* noView = nullptr;
    ctx->CSSetShaderResources(0, 1, &noView);
    ctx->CSSetShader(nullptr, nullptr, 0);

    ctx->CopyResource(g.staging.Get(), g.counts.Get());
    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(ctx->Map(g.staging.Get(), 0, D3D11_MAP_READ, 0, &mapped)))
        return false;
    const auto* data = static_cast<const std::uint32_t*>(mapped.pData);
    const std::size_t plane = static_cast<std::size_t>(width) * kScopeLevels;
    out.width = width;
    out.height = height;
    out.bt709 = bt709;
    for (int c = 0; c < 4; ++c)
        std::copy(data + c * kScopeLevels, data + (c + 1) * kScopeLevels, out.histogram[static_cast<std::size_t>(c)].begin());
    out.waveform.assign(data + kHistogramEntries, data + kHistogramEntries + plane);
    for (std::size_t c = 0; c < 3; ++c)
        out.parade[c].assign(data + kHistogramEntries + plane * (c + 1), data + kHistogramEntries + plane * (c + 2));
    out.vectorscope.assign(data + kHistogramEntries + plane * 4, data + kHistogramEntries + plane * 4 + kVectorscopeEntries);
    ctx->Unmap(g.staging.Get(), 0);
    return true;
}

}  // namespace editor::core

#else  // non Windows: niente GPU, si misura in CPU

namespace editor::core {

struct GpuScopes::Impl
{
};

GpuScopes::GpuScopes() = default;
GpuScopes::~GpuScopes() = default;

std::unique_ptr<GpuScopes> GpuScopes::create(GpuDevice&)
{
    return nullptr;
}

bool GpuScopes::compute(const std::uint8_t*, int, int, int, bool, ScopeData&)
{
    return false;
}

}  // namespace editor::core

#endif
