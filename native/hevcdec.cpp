// HEVC decoder for Windows Media Foundation, built on FFmpeg's libavcodec.
// Microsoft's HEIF decoder (Photos, folder previews) and the Windows video player ask Windows for
// "a video decoder that takes HEVC". Windows 10 Home has none; this DLL is one. It also draws the folder previews of .mov.
#define COBJMACROS
#define INITGUID
#include <windows.h>
#include <d3d10.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <mfapi.h>
#include <codecapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mftransform.h>
#include <propsys.h>
#include <thumbcache.h>
#include <new>
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/hwcontext_d3d11va.h>
#include <libavutil/pixdesc.h>
}

// {5B1E7A60-6A0C-4B0E-9B55-2D0C6E4B7F11}
static const GUID CLSID_HevcDec = {0x5b1e7a60, 0x6a0c, 0x4b0e, {0x9b, 0x55, 0x2d, 0x0c, 0x6e, 0x4b, 0x7f, 0x11}};
static const GUID CLSID_MovPreview = {0x5b1e7a61, 0x6a0c, 0x4b0e, {0x9b, 0x55, 0x2d, 0x0c, 0x6e, 0x4b, 0x7f, 0x11}};
static const GUID FMT_HEVC = {0x43564548, 0, 0x10, {0x80, 0, 0, 0xaa, 0, 0x38, 0x9b, 0x71}};
static const GUID FMT_NV12 = {0x3231564e, 0, 0x10, {0x80, 0, 0, 0xaa, 0, 0x38, 0x9b, 0x71}};
static const GUID FMT_P010 = {0x30313050, 0, 0x10, {0x80, 0, 0, 0xaa, 0, 0x38, 0x9b, 0x71}};

extern "C" HRESULT WINAPI MFCreateMFByteStreamOnStream(IStream *, IMFByteStream **);  // missing in the MinGW headers

static volatile LONG g_refs;

template <class T> static void drop(T *&p) {
    if (p) p->Release();
    p = nullptr;
}

struct Lock {
    CRITICAL_SECTION &cs;
    explicit Lock(CRITICAL_SECTION &c) : cs(c) { EnterCriticalSection(&cs); }
    ~Lock() { LeaveCriticalSection(&cs); }
};

// The graphics device's own lock. A player may hold it while it asks for a picture, and our work on the device waits for it:
// with a lock of ours around that work, each waited for the other for ever (provoked 2026-12-27). So this one, and no other.
struct DeviceLock {
    ID3D10Multithread *all = nullptr;
    explicit DeviceLock(ID3D11Device *d) {
        if (SUCCEEDED(d->QueryInterface(__uuidof(ID3D10Multithread), reinterpret_cast<void **>(&all)))) all->Enter();
    }
    ~DeviceLock() {
        if (all) all->Leave();
        drop(all);
    }
};

// iPhone HDR video (HLG, 10 bits) to ordinary video (8 bits), on the chip. Windows' file reader does not know HLG and gives
// "unknown", so a player takes the signal for ordinary video: white comes out at 192 of 255, pale. Telling it HLG is no way out:
// graphics drivers may not know it either, then Windows converts by itself, slowly and blown out (all measured 2026-12-27).
// Colours up to 0.8 of ordinary white (203 nits, BT.2408) stay as they are, the brighter lights share what is left at the top.
// 8 bits, because writing and reading twice as much took the chip longer. A table instead of the formula was hardly faster and
// up to 13 of 255 off in strong colours.
class Tone {
    volatile LONG refs = 1;
    ID3D11DeviceContext *notes = nullptr;  // the work is written down here and handed over in one go: the player draws beside us
    ID3D11VertexShader *corners = nullptr;
    ID3D11PixelShader *light = nullptr, *colour = nullptr;
    ID3D11SamplerState *between = nullptr;
    ID3D11Buffer *cut = nullptr;
    ID3D11Texture2D *spare[4] = {};  // changed pictures nobody needs any more, for the next ones

    ~Tone() {
        for (ID3D11Texture2D *&t : spare) drop(t);
        drop(cut);
        drop(between);
        drop(colour);
        drop(light);
        drop(corners);
        drop(notes);
    }

    HRESULT init(ID3D11Device *d) {
        static const char code[] = R"(
Texture2DArray<float> Y : register(t0);
Texture2DArray<float2> C : register(t1);
SamplerState S : register(s0);
cbuffer Cut : register(b0) { float2 cut, last; }    // last: the last colours that can be seen, spare rows come after them
float4 corners(uint i : SV_VertexID) : SV_Position { return float4(i == 1 ? 3 : -1, i == 2 ? -3 : 1, 0, 1); }
float3 look(float y, float2 c) {
    y = (y * 65535 / 64 - 64) / 876;                                                   // the 10 bits lie at the upper end
    c = (c * 65535 / 64 - 512) / 896;
    float3 s = saturate(y + float3(1.4746 * c.y, -.16455 * c.x - .57135 * c.y, 1.8814 * c.x));     // BT.2020
    float3 e = s <= .5 ? s * s / 3 : (exp((s - .55991073) / .17883277) + .28466892) / 12;          // HLG, BT.2100
    float3 o = mul(float3x3(1.6605, -.5876, -.0728, -.1246, 1.1329, -.0083, -.0182, -.1006, 1.1187), e);    // to BT.709
    o *= 1000 / 203. * pow(dot(e, float3(.2627, .678, .0593)), .2);                    // on a screen of 1000 nits; 1 = white
    float top = max(o.r, max(o.g, o.b)), u = max(top - .8, 0) / .2, all = (1000 / 203. - .8) / .2;
    if (top > .8) o *= (.8 + .2 * u * (1 + u / (all * all)) / (1 + u)) / top;          // one factor for all three keeps the shade
    o = pow(saturate(o), 1 / 2.2);
    y = dot(o, float3(.2126, .7152, .0722));
    return float3(16 + 219 * y, 128 + 224 * (o.b - y) / 1.8556, 128 + 224 * (o.r - y) / 1.5748) / 255;
}
float light(float4 p : SV_Position) : SV_Target {
    float3 n;
    C.GetDimensions(n.x, n.y, n.z);
    float2 q = p.xy + cut;
    return look(Y.Load(int4(q, 0, 0)), C.SampleLevel(S, float3(min(float2(q.x / 2 + .25, q.y / 2), last) / n.xy, 0), 0)).x;
}
float2 colour(float4 p : SV_Position) : SV_Target {
    float3 n;
    Y.GetDimensions(n.x, n.y, n.z);
    float2 q = p.xy * 2 + cut;
    return look(Y.SampleLevel(S, float3(float2(q.x - .5, q.y) / n.xy, 0), 0), C.Load(int4(q / 2, 0, 0))).yz;
}
)";
        UINT from = 0, to = 0;
        d->CheckFormatSupport(DXGI_FORMAT_P010, &from);
        d->CheckFormatSupport(DXGI_FORMAT_NV12, &to);
        if (!(from & D3D11_FORMAT_SUPPORT_SHADER_SAMPLE) || !(to & D3D11_FORMAT_SUPPORT_RENDER_TARGET)) return E_FAIL;
        static HMODULE lib = LoadLibraryExW(L"d3dcompiler_47.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);  // a part of Windows
        const auto compile = lib ? reinterpret_cast<decltype(&D3DCompile)>(reinterpret_cast<void *>(GetProcAddress(lib, "D3DCompile"))) : nullptr;
        ID3DBlob *b[3] = {};
        const char *const names[3] = {"corners", "light", "colour"};
        HRESULT hr = compile ? S_OK : E_FAIL;
        for (int i = 0; i < 3 && SUCCEEDED(hr); i++)
            hr = compile(code, sizeof code - 1, nullptr, nullptr, nullptr, names[i], i ? "ps_4_0" : "vs_4_0", 0, 0, &b[i], nullptr);
        if (SUCCEEDED(hr)) hr = d->CreateVertexShader(b[0]->GetBufferPointer(), b[0]->GetBufferSize(), nullptr, &corners);
        if (SUCCEEDED(hr)) hr = d->CreatePixelShader(b[1]->GetBufferPointer(), b[1]->GetBufferSize(), nullptr, &light);
        if (SUCCEEDED(hr)) hr = d->CreatePixelShader(b[2]->GetBufferPointer(), b[2]->GetBufferSize(), nullptr, &colour);
        for (ID3DBlob *&x : b) drop(x);
        D3D11_SAMPLER_DESC s = {};
        s.Filter = D3D11_FILTER_MIN_MAG_LINEAR_MIP_POINT;
        s.AddressU = s.AddressV = s.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        if (SUCCEEDED(hr)) hr = d->CreateSamplerState(&s, &between);
        const D3D11_BUFFER_DESC c = {16, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0};
        if (SUCCEEDED(hr)) hr = d->CreateBuffer(&c, nullptr, &cut);
        return SUCCEEDED(hr) ? d->CreateDeferredContext(0, &notes) : hr;
    }

public:
    UINT refused = 0;  // what a program wished for and this chip cannot do together with the change: not asked for each time again

    static Tone *make(ID3D11Device *d) {
        Tone *t = new (std::nothrow) Tone;
        if (t && FAILED(t->init(d))) drop(t);
        return t;
    }
    void AddRef() { InterlockedIncrement(&refs); }
    void Release() {
        if (!InterlockedDecrement(&refs)) delete this;
    }

    // A picture to draw on. A new one each time costs memory traffic: Windows may hand it out only after clearing its 12 MB (4K).
    HRESULT take(ID3D11Device *d, const D3D11_TEXTURE2D_DESC &want, ID3D11Texture2D **p) {
        for (ID3D11Texture2D *&place : spare) {
            ID3D11Texture2D *t = static_cast<ID3D11Texture2D *>(InterlockedExchangePointer(reinterpret_cast<void **>(&place), nullptr));
            D3D11_TEXTURE2D_DESC is = {};
            if (t) t->GetDesc(&is);
            if (t && !memcmp(&is, &want, sizeof is)) return *p = t, S_OK;
            drop(t);
        }
        return d->CreateTexture2D(&want, nullptr, p);
    }
    // Takes over the caller's reference. Drawing already asked for on this device still sees the old picture: the device works in
    // order. Another device (a shared texture) does not wait, so those are not used again.
    void give(ID3D11Texture2D *t) {
        D3D11_TEXTURE2D_DESC is = {};
        t->GetDesc(&is);
        t->AddRef();
        if (t->Release() == 1 && !is.MiscFlags)  // otherwise a program still has it
            for (ID3D11Texture2D *&place : spare)
                if (!InterlockedCompareExchangePointer(reinterpret_cast<void **>(&place), t, nullptr)) return;
        t->Release();
    }

    // x, y: the cut-off left and upper edge. `to` has exactly the size of what is left. The caller holds the device's lock.
    HRESULT draw(ID3D11Device *d, ID3D11Texture2D *from, UINT slice, UINT x, UINT y, ID3D11Texture2D *to) {
        ID3D11ShaderResourceView *in[2] = {};
        ID3D11RenderTargetView *out[2] = {};
        D3D11_TEXTURE2D_DESC t = {};
        to->GetDesc(&t);
        HRESULT hr = S_OK;
        for (int i = 0; i < 2 && SUCCEEDED(hr); i++) {
            const CD3D11_SHADER_RESOURCE_VIEW_DESC v(D3D11_SRV_DIMENSION_TEXTURE2DARRAY, i ? DXGI_FORMAT_R16G16_UNORM : DXGI_FORMAT_R16_UNORM,
                                                     0, 1, slice, 1);
            const CD3D11_RENDER_TARGET_VIEW_DESC r(D3D11_RTV_DIMENSION_TEXTURE2D, i ? DXGI_FORMAT_R8G8_UNORM : DXGI_FORMAT_R8_UNORM);
            hr = d->CreateShaderResourceView(from, &v, &in[i]);
            if (SUCCEEDED(hr)) hr = d->CreateRenderTargetView(to, &r, &out[i]);
        }
        ID3D11CommandList *list = nullptr;
        if (SUCCEEDED(hr)) {
            const float edge[4] = {static_cast<float>(x), static_cast<float>(y), (x + t.Width - 1) / 2.0f, (y + t.Height - 1) / 2.0f};
            notes->UpdateSubresource(cut, 0, nullptr, edge, 0, 0);
            notes->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            notes->VSSetShader(corners, nullptr, 0);
            notes->PSSetShaderResources(0, 2, in);
            notes->PSSetSamplers(0, 1, &between);
            notes->PSSetConstantBuffers(0, 1, &cut);
            for (UINT i = 0; i < 2; i++) {
                const D3D11_VIEWPORT area = {0, 0, static_cast<float>(t.Width >> i), static_cast<float>(t.Height >> i), 0, 1};
                notes->RSSetViewports(1, &area);
                notes->OMSetRenderTargets(1, &out[i], nullptr);
                notes->PSSetShader(i ? colour : light, nullptr, 0);
                notes->Draw(3, 0);
            }
            hr = notes->FinishCommandList(FALSE, &list);
        }
        if (SUCCEEDED(hr)) {
            ID3D11DeviceContext *c = nullptr;
            d->GetImmediateContext(&c);
            c->ExecuteCommandList(list, TRUE);  // TRUE: the player finds its own settings again
            drop(c);
        }
        drop(list);
        drop(in[0]);
        drop(in[1]);
        drop(out[0]);
        drop(out[1]);
        return hr;
    }
};

// A picture that stays on the chip, as the buffer of a sample. A player draws straight from FFmpeg's picture: with a copy of
// every picture its drawing waited for all decoding in progress, up to 83 of 313 pictures were lost (measured 2026-12-27).
// FFmpeg's pictures have spare rows below the visible part, so a program that reads without the chip would take the colours
// from the wrong place: it gets a copy of the visible part, made when it first asks.
class Picture final : public IMFMediaBuffer, public IMF2DBuffer2, public IMFDXGIBuffer {
    volatile LONG refs = 1;
    AVFrame *frame = nullptr;         // as long as we hold it, FFmpeg does not draw over it
    AVBufferRef *count = nullptr;     // the decoder counts the pictures handed out by the references to this
    IMFDXGIBuffer *theirs = nullptr;  // FFmpeg's picture
    Tone *tone = nullptr;             // HDR: the copy gets ordinary colours, and it is what a player draws
    ID3D11Texture2D *paper = nullptr; // the copy, and the same again in its three other roles
    IMFMediaBuffer *own = nullptr;
    IMF2DBuffer2 *own_2d = nullptr;
    IMFDXGIBuffer *volatile own_chip = nullptr;
    DWORD size = 0, used = 0;
    UINT32 w = 0, h = 0, bind = 0, misc = 0;

    ~Picture() {
        IMFDXGIBuffer *c = own_chip;
        drop(c);
        drop(own_2d);
        drop(own);
        if (tone && paper) tone->give(paper);
        else drop(paper);
        drop(theirs);
        drop(tone);
        av_frame_free(&frame);
        av_buffer_unref(&count);
        InterlockedDecrement(&g_refs);
    }

    HRESULT copy() {
        if (own_chip) return S_OK;
        ID3D11Device *d = nullptr;
        reinterpret_cast<ID3D11Texture2D *>(frame->data[0])->GetDevice(&d);
        const HRESULT hr = copy_on(d);
        drop(d);
        return hr;
    }

    HRESULT copy_on(ID3D11Device *d) {
        DeviceLock l(d);
        if (own_chip) return S_OK;  // another thread was faster
        drop(own_2d);  // of a try that failed half-way
        drop(own);
        drop(paper);
        ID3D11Texture2D *from = reinterpret_cast<ID3D11Texture2D *>(frame->data[0]), *&to = paper;
        ID3D11DeviceContext *c = nullptr;
        D3D11_TEXTURE2D_DESC t = {};
        from->GetDesc(&t);
        t.Width = w;
        t.Height = h;
        t.ArraySize = 1;
        if (bind) t.BindFlags = bind;
        if (tone) {
            t.Format = DXGI_FORMAT_NV12;
            t.BindFlags = (bind && bind == tone->refused ? 0 : t.BindFlags & ~D3D11_BIND_DECODER) | D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        }
        t.MiscFlags = misc;
        HRESULT hr = tone ? tone->take(d, t, &to) : d->CreateTexture2D(&t, nullptr, &to);
        if (FAILED(hr) && tone && bind && bind != tone->refused) {  // a chip may refuse the wish together with what the change of colours needs
            const bool no = hr == E_INVALIDARG;
            t.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
            hr = tone->take(d, t, &to);
            if (no && SUCCEEDED(hr)) tone->refused = bind;
        }
        if (SUCCEEDED(hr)) {
            const UINT x = static_cast<UINT>(frame->crop_left), y = static_cast<UINT>(frame->crop_top);
            const UINT slice = static_cast<UINT>(reinterpret_cast<intptr_t>(frame->data[1]));
            const D3D11_BOX box = {x, y, 0, x + w, y + h, 1};
            d->GetImmediateContext(&c);
            if (tone) hr = tone->draw(d, from, slice, x, y, to);
            else c->CopySubresourceRegion(to, 0, 0, 0, 0, from, slice, &box);
        }
        if (SUCCEEDED(hr)) hr = MFCreateDXGISurfaceBuffer(__uuidof(ID3D11Texture2D), to, 0, FALSE, &own);
        IMFDXGIBuffer *chip = nullptr;
        if (SUCCEEDED(hr)) hr = own->SetCurrentLength(size);
        if (SUCCEEDED(hr)) hr = own->QueryInterface(__uuidof(IMF2DBuffer2), reinterpret_cast<void **>(&own_2d));
        if (SUCCEEDED(hr)) hr = own->QueryInterface(__uuidof(IMFDXGIBuffer), reinterpret_cast<void **>(&chip));
        if (SUCCEEDED(hr)) own_chip = chip;
        drop(c);
        return hr;
    }

    // What to draw from: the copy once there is one, somebody may have painted on it. HDR is changed only now, when the player
    // draws: right after decoding, its drawing would have to wait for that.
    IMFDXGIBuffer *chip() {
        if (tone) copy();
        return own_chip ? own_chip : theirs;
    }

public:
    Picture() { InterlockedIncrement(&g_refs); }

    // f: a picture on the chip without its cut edges. direct = false: a copy at once, and FFmpeg gets its picture back.
    // bind_flags, misc_flags: how the program wants its textures made, 0 = no wish.
    HRESULT init(const AVFrame *f, bool direct, AVBufferRef *counter, UINT32 bind_flags, UINT32 misc_flags, Tone *change) {
        if (!(frame = av_frame_clone(f))) return E_OUTOFMEMORY;
        if ((tone = change)) tone->AddRef();
        bind = bind_flags;
        misc = misc_flags;
        w = f->width;
        h = f->height;
        size = used = w * h * 3 / 2 * (!tone && reinterpret_cast<AVHWFramesContext *>(f->hw_frames_ctx->data)->sw_format == AV_PIX_FMT_P010 ? 2 : 1);
        if (!direct) {
            const HRESULT hr = copy();
            av_frame_free(&frame);
            return hr;
        }
        if (!(count = av_buffer_ref(counter))) return E_OUTOFMEMORY;
        IMFMediaBuffer *b = nullptr;
        HRESULT hr = MFCreateDXGISurfaceBuffer(__uuidof(ID3D11Texture2D), reinterpret_cast<IUnknown *>(f->data[0]),
                                               static_cast<UINT>(reinterpret_cast<intptr_t>(f->data[1])), FALSE, &b);
        if (SUCCEEDED(hr)) hr = b->QueryInterface(__uuidof(IMFDXGIBuffer), reinterpret_cast<void **>(&theirs));
        drop(b);
        return hr;
    }

    STDMETHODIMP QueryInterface(REFIID iid, void **p) override {
        if (!p) return E_POINTER;
        *p = nullptr;
        if (iid == IID_IUnknown || iid == __uuidof(IMFMediaBuffer)) *p = static_cast<IMFMediaBuffer *>(this);
        if (iid == __uuidof(IMF2DBuffer) || iid == __uuidof(IMF2DBuffer2)) *p = static_cast<IMF2DBuffer2 *>(this);
        if (iid == __uuidof(IMFDXGIBuffer)) *p = static_cast<IMFDXGIBuffer *>(this);
        if (!*p) return E_NOINTERFACE;
        AddRef();
        return S_OK;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return InterlockedIncrement(&refs); }
    STDMETHODIMP_(ULONG) Release() override {
        const LONG n = InterlockedDecrement(&refs);
        if (!n) delete this;
        return n;
    }

    // Drawing.
    STDMETHODIMP GetResource(REFIID iid, void **p) override {
        IMFDXGIBuffer *b = chip();
        return tone && b == theirs ? E_FAIL : b->GetResource(iid, p);  // the change failed: 8 bits were promised, that one has 10
    }
    STDMETHODIMP GetSubresourceIndex(UINT *n) override { return chip()->GetSubresourceIndex(n); }
    STDMETHODIMP GetUnknown(REFIID key, REFIID iid, void **p) override { return chip()->GetUnknown(key, iid, p); }
    STDMETHODIMP SetUnknown(REFIID key, IUnknown *u) override { return chip()->SetUnknown(key, u); }

    // Reading without the chip. Unlocking and the like without a lock before: there is no copy to ask.
    STDMETHODIMP GetMaxLength(DWORD *n) override { return n ? *n = size, S_OK : E_POINTER; }
    STDMETHODIMP GetContiguousLength(DWORD *n) override { return GetMaxLength(n); }
    STDMETHODIMP GetCurrentLength(DWORD *n) override { return n ? *n = used, S_OK : E_POINTER; }
    STDMETHODIMP SetCurrentLength(DWORD n) override { return n > size ? E_INVALIDARG : (used = n, S_OK); }
    STDMETHODIMP Lock(BYTE **p, DWORD *max, DWORD *n) override {
        HRESULT hr = copy();
        if (SUCCEEDED(hr)) hr = own->Lock(p, max, nullptr);
        if (SUCCEEDED(hr) && n) *n = used;
        return hr;
    }
    STDMETHODIMP Unlock() override { return own_chip ? own->Unlock() : HRESULT_FROM_WIN32(ERROR_NOT_LOCKED); }
    STDMETHODIMP Lock2D(BYTE **p, LONG *pitch) override {
        const HRESULT hr = copy();
        return FAILED(hr) ? hr : own_2d->Lock2D(p, pitch);
    }
    STDMETHODIMP Lock2DSize(MF2DBuffer_LockFlags f, BYTE **p, LONG *pitch, BYTE **start, DWORD *n) override {
        const HRESULT hr = copy();
        return FAILED(hr) ? hr : own_2d->Lock2DSize(f, p, pitch, start, n);
    }
    STDMETHODIMP Unlock2D() override { return own_chip ? own_2d->Unlock2D() : HRESULT_FROM_WIN32(ERROR_NOT_LOCKED); }
    STDMETHODIMP GetScanline0AndPitch(BYTE **p, LONG *pitch) override {
        return own_chip ? own_2d->GetScanline0AndPitch(p, pitch) : HRESULT_FROM_WIN32(ERROR_NOT_LOCKED);
    }
    STDMETHODIMP IsContiguousFormat(BOOL *yes) override {
        const HRESULT hr = copy();
        return FAILED(hr) ? hr : own_2d->IsContiguousFormat(yes);
    }
    STDMETHODIMP ContiguousCopyTo(BYTE *p, DWORD n) override {
        const HRESULT hr = copy();
        return FAILED(hr) ? hr : own_2d->ContiguousCopyTo(p, n);
    }
    STDMETHODIMP ContiguousCopyFrom(const BYTE *p, DWORD n) override {
        const HRESULT hr = copy();
        return FAILED(hr) ? hr : own_2d->ContiguousCopyFrom(p, n);
    }
    STDMETHODIMP Copy2DTo(IMF2DBuffer2 *to) override {
        const HRESULT hr = copy();
        return FAILED(hr) ? hr : own_2d->Copy2DTo(to);
    }
};

class Decoder final : public IMFTransform {
    static const int SPARE = 8;  // pictures on the chip for the player to hold (Windows' own holds 4), on top of those FFmpeg needs itself
    volatile LONG refs = 1;
    CRITICAL_SECTION cs;
    IMFAttributes *attrs = nullptr, *out_attrs = nullptr;
    IMFMediaType *in = nullptr, *out = nullptr;
    AVCodecContext *ctx = nullptr;
    AVPacket *pkt = nullptr;
    AVFrame *frame = nullptr;
    IMFDXGIDeviceManager *manager = nullptr;     // the player's graphics chip, if it gave us one,
    HANDLE handle = nullptr;                     // tells when it was exchanged for another,
    AVBufferRef *chip = nullptr;                 // and the same for FFmpeg
    AVBufferRef *handed = nullptr;               // see Picture: count
    Tone *tone = nullptr;   // changes HDR to ordinary colours on this chip
    bool no_tone = false;   // the chip cannot
    bool toned = false;     // HDR in ordinary colours is on offer, as the 8-bit choice
    bool on_chip = false;   // the chip decodes; otherwise the processor
    bool ready = false;     // frame holds a picture that was not delivered yet
    bool draining = false;
    bool announced = false;  // the type of the pictures, at the first one
    UINT32 w = 0, h = 0;    // what the output type currently promises
    bool deep = false;      // the picture has 10 bits
    bool wide = false;      // so has the output (P010); otherwise it is NV12, 8 bits

    ~Decoder() {
        close();
        av_packet_free(&pkt);
        av_frame_free(&frame);
        drop(in);
        drop(out);
        forget_chip();
        av_buffer_unref(&handed);
        drop(attrs);
        drop(out_attrs);
        DeleteCriticalSection(&cs);
        InterlockedDecrement(&g_refs);
    }

    void close() {
        avcodec_free_context(&ctx);
        if (frame) av_frame_unref(frame);
        ready = draining = false;
    }

    HRESULT open(bool use_chip) {
        close();
        const AVCodec *codec = avcodec_find_decoder_by_name("hevc");
        if (!codec || !(ctx = avcodec_alloc_context3(codec))) return E_OUTOFMEMORY;
        UINT32 n = 0;
        if (SUCCEEDED(in->GetBlobSize(MF_MT_MPEG_SEQUENCE_HEADER, &n)) && n) {
            if (n > 1 << 20) return MF_E_INVALIDMEDIATYPE;  // real ones are a few hundred bytes
            ctx->extradata = static_cast<uint8_t *>(av_mallocz(n + AV_INPUT_BUFFER_PADDING_SIZE));
            if (!ctx->extradata) return E_OUTOFMEMORY;
            in->GetBlob(MF_MT_MPEG_SEQUENCE_HEADER, ctx->extradata, n, nullptr);
            ctx->extradata_size = static_cast<int>(n);
        }
        ctx->max_pixels = 1 << 26;  // 8192x8192: a crafted file must not make Photos or Explorer reserve gigabytes
        ctx->pkt_timebase = {1, 10000000};
        if (use_chip) {
            av_buffer_unref(&handed);
            if (!(handed = av_buffer_allocz(1)) || !(ctx->hw_device_ctx = av_buffer_ref(chip))) return E_OUTOFMEMORY;
            ctx->extra_hw_frames = SPARE;
            ctx->get_format = where;
            ctx->opaque = this;
        }
        ctx->thread_count = use_chip ? 1 : 0;  // more threads do not make the chip faster, but each takes a picture of its own
        if (MFGetAttributeUINT32(attrs, MF_LOW_LATENCY, FALSE)) ctx->thread_type = FF_THREAD_SLICE;
        return avcodec_open2(ctx, codec, nullptr) < 0 ? MF_E_INVALIDMEDIATYPE : S_OK;
    }

    // The chip reserves its whole set of pictures at once: up to 1.4 GB here, a small file saying 8192x8192 took over 4 GB.
    static bool fits(int64_t pixels, bool ten) { return pixels * (ten ? 2 : 1) <= 1 << 25; }  // 8K, 10 bits up to 16 million
    // FFmpeg asks this right before it reserves them; the stream may say another size than the file did.
    static AVPixelFormat where(AVCodecContext *c, const AVPixelFormat *list) {
        const bool ten = c->sw_pix_fmt == AV_PIX_FMT_YUV420P10;
        if (!fits(static_cast<int64_t>(c->coded_width) * c->coded_height, ten)) return c->sw_pix_fmt;
        static_cast<Decoder *>(c->opaque)->choose_kind(ten ? DXGI_FORMAT_P010 : DXGI_FORMAT_NV12);
        return avcodec_default_get_format(c, list);
    }

    // The pictures are made so that a player can draw from them, and also the way the program wishes (Windows' source reader:
    // good for an encoder) if the chip can do both in one: a small one is made to see.
    void choose_kind(DXGI_FORMAT format) {
        const UINT usual = D3D11_BIND_DECODER | D3D11_BIND_SHADER_RESOURCE;
        const UINT all = usual | MFGetAttributeUINT32(out_attrs, MF_SA_D3D11_BINDFLAGS, 0);
        const D3D11_TEXTURE2D_DESC t = {256, 256, 1, 2, format, {1, 0}, D3D11_USAGE_DEFAULT, all, 0, 0};
        ID3D11Texture2D *sample = nullptr;
        side()->BindFlags = SUCCEEDED(side()->device->CreateTexture2D(&t, nullptr, &sample)) ? all : usual;
        drop(sample);
    }

    // Opens the decoder for `in` and learns what its pictures will be.
    HRESULT start() {
        on_chip = false;
        HRESULT hr = open(false);
        if (FAILED(hr)) return hr;
        if (ctx->width > 1 && ctx->height > 1 && !((ctx->width | ctx->height) & 1)) {  // the header knows better than the file
            w = ctx->width;
            h = ctx->height;
        }
        // Files give no header here, only the profile. Without it P010 would not be on offer before the first picture.
        deep = ctx->pix_fmt == AV_PIX_FMT_YUV420P10 ||
               (ctx->pix_fmt == AV_PIX_FMT_NONE && MFGetAttributeUINT32(in, MF_MT_MPEG2_PROFILE, 0) == eAVEncH265VProfile_Main_420_10);
        BOOL can = FALSE;
        if (chip && fits(static_cast<int64_t>(w) * h, deep))
            side()->video_device->CheckVideoDecoderFormat(deep ? &D3D11_DECODER_PROFILE_HEVC_VLD_MAIN10 : &D3D11_DECODER_PROFILE_HEVC_VLD_MAIN,
                                                          deep ? DXGI_FORMAT_P010 : DXGI_FORMAT_NV12, &can);
        if (can) hr = open(true);
        on_chip = can && SUCCEEDED(hr);
        return hr;
    }

    AVD3D11VADeviceContext *side() const {
        return static_cast<AVD3D11VADeviceContext *>(reinterpret_cast<AVHWDeviceContext *>(chip->data)->hwctx);
    }

    // The player lends its graphics chip, or takes it back (nullptr). A chip that cannot do it is no error: the processor decodes.
    HRESULT take_chip(IUnknown *given) {
        forget_chip();
        HRESULT hr = S_OK;
        if (given) {
            ID3D11Device *device = nullptr;
            ID3D10Multithread *threads = nullptr;
            hr = given->QueryInterface(__uuidof(IMFDXGIDeviceManager), reinterpret_cast<void **>(&manager));
            if (SUCCEEDED(hr)) hr = manager->OpenDeviceHandle(&handle);
            if (SUCCEEDED(hr)) hr = manager->GetVideoService(handle, __uuidof(ID3D11Device), reinterpret_cast<void **>(&device));
            // We use the device beside the player's drawing. Most players have switched this on already.
            if (SUCCEEDED(hr) && SUCCEEDED(device->QueryInterface(__uuidof(ID3D10Multithread), reinterpret_cast<void **>(&threads))))
                threads->SetMultithreadProtected(TRUE);
            drop(threads);
            if (SUCCEEDED(hr) && (chip = av_hwdevice_ctx_alloc(AV_HWDEVICE_TYPE_D3D11VA))) {
                side()->device = device;  // FFmpeg releases it
                device = nullptr;
                if (av_hwdevice_ctx_init(chip) < 0) av_buffer_unref(&chip);
            }
            drop(device);
            if (!chip) forget_chip();
        }
        if (in) {
            const HRESULT again = start();
            if (FAILED(again)) {
                close();
                hr = again;
            }
        }
        return hr;
    }

    void forget_chip() {
        if (handle) manager->CloseDeviceHandle(handle);
        handle = nullptr;
        drop(manager);
        drop(tone);
        no_tone = false;
        av_buffer_unref(&chip);
    }

    // A player gets a new device when the graphics driver was restarted, for instance. We go on with it from the next full picture.
    void check_chip() {
        if (!manager || SUCCEEDED(manager->TestDevice(handle))) return;
        IMFDXGIDeviceManager *m = manager;
        m->AddRef();
        take_chip(m);
        m->Release();
    }

    static int kind(const AVFrame *f) {  // how the picture is stored, on the chip or not
        return f->format == AV_PIX_FMT_D3D11 ? reinterpret_cast<AVHWFramesContext *>(f->hw_frames_ctx->data)->sw_format : f->format;
    }
    static bool usable(int k) {
        return k == AV_PIX_FMT_YUV420P || k == AV_PIX_FMT_YUVJ420P || k == AV_PIX_FMT_YUV420P10 || k == AV_PIX_FMT_NV12 || k == AV_PIX_FMT_P010;
    }

    UINT32 bytes(bool wide10) const { return w * h * 3 / 2 * (wide10 ? 2 : 1); }

    HRESULT make_type(IMFMediaType **p, bool wide10) {
        IMFMediaType *t = nullptr;
        HRESULT hr = MFCreateMediaType(&t);
        if (FAILED(hr)) return hr;
        // Rate, pixel shape, turn and colour come from the file; the picture's own colour notes fill the gaps.
        static const GUID *const keep[] = {&MF_MT_FRAME_RATE, &MF_MT_PIXEL_ASPECT_RATIO, &MF_MT_VIDEO_ROTATION,
                                           &MF_MT_VIDEO_PRIMARIES, &MF_MT_TRANSFER_FUNCTION, &MF_MT_YUV_MATRIX, &MF_MT_VIDEO_NOMINAL_RANGE};
        for (const GUID *k : keep) {
            PROPVARIANT v;
            PropVariantInit(&v);
            if (SUCCEEDED(in->GetItem(*k, &v))) t->SetItem(*k, v);
            PropVariantClear(&v);
        }
        if (!wide10 && toned) {
            t->SetUINT32(MF_MT_VIDEO_PRIMARIES, MFVideoPrimaries_BT709);
            t->SetUINT32(MF_MT_TRANSFER_FUNCTION, MFVideoTransFunc_709);
            t->SetUINT32(MF_MT_YUV_MATRIX, MFVideoTransferMatrix_BT709);
            t->SetUINT32(MF_MT_VIDEO_NOMINAL_RANGE, MFNominalRange_16_235);
        }
        UINT32 x;
        if (ctx && FAILED(t->GetUINT32(MF_MT_VIDEO_NOMINAL_RANGE, &x)) && ctx->color_range != AVCOL_RANGE_UNSPECIFIED)
            t->SetUINT32(MF_MT_VIDEO_NOMINAL_RANGE,
                         ctx->color_range == AVCOL_RANGE_JPEG ? MFNominalRange_0_255 : MFNominalRange_16_235);
        if (ctx && FAILED(t->GetUINT32(MF_MT_YUV_MATRIX, &x))) {
            if (ctx->colorspace == AVCOL_SPC_BT709) t->SetUINT32(MF_MT_YUV_MATRIX, MFVideoTransferMatrix_BT709);
            if (ctx->colorspace == AVCOL_SPC_SMPTE170M || ctx->colorspace == AVCOL_SPC_BT470BG)
                t->SetUINT32(MF_MT_YUV_MATRIX, MFVideoTransferMatrix_BT601);
            if (ctx->colorspace == AVCOL_SPC_BT2020_NCL) t->SetUINT32(MF_MT_YUV_MATRIX, MFVideoTransferMatrix_BT2020_10);
        }
        t->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        t->SetGUID(MF_MT_SUBTYPE, wide10 ? FMT_P010 : FMT_NV12);
        MFSetAttributeSize(t, MF_MT_FRAME_SIZE, w, h);
        t->SetUINT32(MF_MT_DEFAULT_STRIDE, w * (wide10 ? 2 : 1));
        t->SetUINT32(MF_MT_SAMPLE_SIZE, bytes(wide10));
        t->SetUINT32(MF_MT_FIXED_SIZE_SAMPLES, TRUE);
        t->SetUINT32(MF_MT_ALL_SAMPLES_INDEPENDENT, TRUE);
        t->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
        *p = t;
        return S_OK;
    }

    // Is the waiting picture HDR (HLG) that we can hand out in ordinary colours? Without the chip it stays pale.
    bool can_tone() {
        if (frame->format != AV_PIX_FMT_D3D11 || kind(frame) != AV_PIX_FMT_P010 || frame->color_trc != AVCOL_TRC_ARIB_STD_B67 ||
            frame->colorspace != AVCOL_SPC_BT2020_NCL || frame->color_range == AVCOL_RANGE_JPEG)
            return false;
        if (!tone && !no_tone) no_tone = !(tone = Tone::make(side()->device));
        return tone;
    }

    // Hands out FFmpeg's own picture, or a copy: when a program holds so many that FFmpeg could run out of them, when the left
    // or upper edge is cut (whoever draws starts at the corner), and when it wants textures FFmpeg's could not be.
    HRESULT on_the_chip(IMFMediaBuffer **b) {
        const UINT32 bind = MFGetAttributeUINT32(out_attrs, MF_SA_D3D11_BINDFLAGS, 0);
        const UINT32 misc = MFGetAttributeUINT32(out_attrs, MF_SA_D3D11_SHARED_WITHOUT_MUTEX, FALSE) ? D3D11_RESOURCE_MISC_SHARED : 0;
        const bool direct = av_buffer_get_ref_count(handed) <= SPARE && !frame->crop_left && !frame->crop_top && !misc &&
                            !(bind & ~side()->BindFlags);
        Picture *p = new (std::nothrow) Picture;
        if (!p) return E_OUTOFMEMORY;
        const HRESULT hr = p->init(frame, direct, handed, bind, misc, toned && !wide ? tone : nullptr);
        if (SUCCEEDED(hr)) *b = p;
        else p->Release();
        return hr;
    }

    // The changed picture for a program that brought a sample of its own.
    HRESULT toned_to(IMFMediaBuffer *b) {
        IMFMediaBuffer *p = nullptr;
        IMF2DBuffer2 *from = nullptr;
        BYTE *d = nullptr;
        DWORD max = 0;
        HRESULT hr = on_the_chip(&p);
        if (SUCCEEDED(hr)) hr = p->QueryInterface(__uuidof(IMF2DBuffer2), reinterpret_cast<void **>(&from));
        if (SUCCEEDED(hr)) hr = b->Lock(&d, &max, nullptr);
        if (SUCCEEDED(hr)) {
            hr = max < bytes(wide) ? MF_E_BUFFERTOOSMALL : from->ContiguousCopyTo(d, bytes(wide));
            b->Unlock();
        }
        drop(from);
        drop(p);
        return SUCCEEDED(hr) ? b->SetCurrentLength(bytes(wide)) : hr;
    }

    // Brings a picture back from the chip, for a program that takes only 8 of its 10 bits or has a sample of its own. Slow.
    HRESULT fetch() {
        AVFrame *f = av_frame_alloc();
        // FFmpeg copies width x height from the uncut corner, so the size next_frame() cut off goes back on for that.
        const int cut_x = static_cast<int>(frame->crop_left), cut_y = static_cast<int>(frame->crop_top);
        frame->width += cut_x;
        frame->height += cut_y;
        const int r = f ? av_hwframe_transfer_data(f, frame, 0) : AVERROR(ENOMEM);
        frame->width -= cut_x;  // a failed copy is tried again with the same picture
        frame->height -= cut_y;
        if (r >= 0) {
            const size_t x = frame->crop_left * (f->format == AV_PIX_FMT_P010 ? 2 : 1), y = frame->crop_top;
            f->data[0] += y * f->linesize[0] + x;
            f->data[1] += y / 2 * f->linesize[1] + x;
            f->width = frame->width;
            f->height = frame->height;
            f->pts = frame->pts;
            f->duration = frame->duration;
            av_frame_unref(frame);
            av_frame_move_ref(frame, f);
        }
        av_frame_free(&f);
        return r >= 0 ? S_OK : E_FAIL;
    }

    // FFmpeg's picture to the layout Windows uses: colours in pairs. Pictures from the chip have them in pairs already.
    HRESULT copy_to(IMFMediaBuffer *buf) {
        IMF2DBuffer2 *b2 = nullptr;
        BYTE *dst = nullptr, *start = nullptr;
        LONG pitch = 0;
        DWORD len = 0;
        HRESULT hr;
        const UINT32 row = w * (wide ? 2 : 1);
        if (SUCCEEDED(buf->QueryInterface(__uuidof(IMF2DBuffer2), reinterpret_cast<void **>(&b2)))) {
            hr = b2->Lock2DSize(MF2DBuffer_LockFlags_Write, &dst, &pitch, &start, &len);
            if (SUCCEEDED(hr) && (pitch < static_cast<LONG>(row) || len < static_cast<DWORD>(pitch) * h * 3 / 2)) {
                b2->Unlock2D();
                hr = MF_E_BUFFERTOOSMALL;
            }
        } else {
            DWORD max = 0;
            hr = buf->Lock(&dst, &max, nullptr);
            pitch = row;
            if (SUCCEEDED(hr) && max < bytes(wide)) {
                buf->Unlock();
                hr = MF_E_BUFFERTOOSMALL;
            }
        }
        if (FAILED(hr)) {
            drop(b2);
            return hr;
        }
        const bool pairs = frame->format == AV_PIX_FMT_NV12 || frame->format == AV_PIX_FMT_P010;
        for (UINT32 y = 0; y < (pairs ? h + h / 2 : h); y++) {
            const uint8_t *s = y < h ? frame->data[0] + static_cast<ptrdiff_t>(y) * frame->linesize[0]
                                     : frame->data[1] + static_cast<ptrdiff_t>(y - h) * frame->linesize[1];
            BYTE *d = dst + static_cast<ptrdiff_t>(y) * pitch;
            if (!deep || (pairs && wide)) {
                memcpy(d, s, row);
            } else {
                const uint16_t *s16 = reinterpret_cast<const uint16_t *>(s);
                uint16_t *d16 = reinterpret_cast<uint16_t *>(d);
                const int drop8 = pairs ? 8 : 2;  // the chip keeps the 10 bits at the upper end
                if (wide)
                    for (UINT32 x = 0; x < w; x++) d16[x] = static_cast<uint16_t>(s16[x] << 6);
                else
                    for (UINT32 x = 0; x < w; x++) d[x] = static_cast<BYTE>(s16[x] >> drop8);
            }
        }
        for (UINT32 y = 0; !pairs && y < h / 2; y++) {
            const uint8_t *u = frame->data[1] + static_cast<ptrdiff_t>(y) * frame->linesize[1];
            const uint8_t *v = frame->data[2] + static_cast<ptrdiff_t>(y) * frame->linesize[2];
            BYTE *d = dst + static_cast<ptrdiff_t>(h + y) * pitch;
            if (!deep) {
                for (UINT32 x = 0; x < w / 2; x++) d[2 * x] = u[x], d[2 * x + 1] = v[x];
            } else {
                const uint16_t *u16 = reinterpret_cast<const uint16_t *>(u), *v16 = reinterpret_cast<const uint16_t *>(v);
                uint16_t *d16 = reinterpret_cast<uint16_t *>(d);
                if (!wide)
                    for (UINT32 x = 0; x < w / 2; x++) d[2 * x] = static_cast<BYTE>(u16[x] >> 2), d[2 * x + 1] = static_cast<BYTE>(v16[x] >> 2);
                else for (UINT32 x = 0; x < w / 2; x++)
                    d16[2 * x] = static_cast<uint16_t>(u16[x] << 6), d16[2 * x + 1] = static_cast<uint16_t>(v16[x] << 6);
            }
        }
        if (b2) {
            b2->Unlock2D();
            drop(b2);
        } else {
            buf->Unlock();
        }
        return buf->SetCurrentLength(bytes(wide));
    }

    // S_OK: a picture is waiting in `frame`.
    HRESULT next_frame() {
        if (ready) return S_OK;
        if (!ctx) return MF_E_TRANSFORM_NEED_MORE_INPUT;
        const int r = avcodec_receive_frame(ctx, frame);
        if (r == AVERROR_EOF) {  // drained: make the decoder accept input again
            avcodec_flush_buffers(ctx);
            draining = false;
            return MF_E_TRANSFORM_NEED_MORE_INPUT;
        }
        if (r == AVERROR(EAGAIN)) return MF_E_TRANSFORM_NEED_MORE_INPUT;
        if (r < 0) return MF_E_INVALID_STREAM_DATA;
        if (frame->format == AV_PIX_FMT_D3D11) {  // FFmpeg leaves cutting the left and upper edge of chip pictures to us
            frame->width -= static_cast<int>(frame->crop_left);
            frame->height -= static_cast<int>(frame->crop_top);
        }
        if (!usable(kind(frame)) || frame->width < 2 || frame->height < 2 || (frame->width | frame->height) & 1) {
            av_frame_unref(frame);
            return MF_E_UNSUPPORTED_FORMAT;
        }
        ready = true;
        return S_OK;
    }

public:
    Decoder() {
        InterlockedIncrement(&g_refs);
        InitializeCriticalSection(&cs);
    }

    HRESULT init() {
        av_log_set_level(AV_LOG_QUIET);  // we are a guest in Photos and Explorer: print nothing
        pkt = av_packet_alloc();
        frame = av_frame_alloc();
        if (!pkt || !frame) return E_OUTOFMEMORY;
        HRESULT hr = MFCreateAttributes(&attrs, 2);
        if (SUCCEEDED(hr)) hr = attrs->SetUINT32(MF_SA_D3D11_AWARE, TRUE);
        return SUCCEEDED(hr) ? MFCreateAttributes(&out_attrs, 0) : hr;
    }

    STDMETHODIMP QueryInterface(REFIID iid, void **p) override {
        if (!p) return E_POINTER;
        *p = iid == IID_IUnknown || iid == __uuidof(IMFTransform) ? this : nullptr;
        if (!*p) return E_NOINTERFACE;
        AddRef();
        return S_OK;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return InterlockedIncrement(&refs); }
    STDMETHODIMP_(ULONG) Release() override {
        const LONG n = InterlockedDecrement(&refs);
        if (!n) delete this;
        return n;
    }

    STDMETHODIMP GetStreamLimits(DWORD *a, DWORD *b, DWORD *c, DWORD *d) override {
        if (!a || !b || !c || !d) return E_POINTER;
        *a = *b = *c = *d = 1;
        return S_OK;
    }
    STDMETHODIMP GetStreamCount(DWORD *a, DWORD *b) override {
        if (!a || !b) return E_POINTER;
        *a = *b = 1;
        return S_OK;
    }
    STDMETHODIMP GetStreamIDs(DWORD, DWORD *, DWORD, DWORD *) override { return E_NOTIMPL; }
    STDMETHODIMP GetInputStreamInfo(DWORD id, MFT_INPUT_STREAM_INFO *i) override {
        if (id) return MF_E_INVALIDSTREAMNUMBER;
        if (!i) return E_POINTER;
        *i = {};
        i->dwFlags = MFT_INPUT_STREAM_WHOLE_SAMPLES | MFT_INPUT_STREAM_SINGLE_SAMPLE_PER_BUFFER;
        return S_OK;
    }
    STDMETHODIMP GetOutputStreamInfo(DWORD id, MFT_OUTPUT_STREAM_INFO *i) override {
        if (id) return MF_E_INVALIDSTREAMNUMBER;
        if (!i) return E_POINTER;
        Lock l(cs);
        *i = {};
        i->dwFlags = MFT_OUTPUT_STREAM_WHOLE_SAMPLES | MFT_OUTPUT_STREAM_SINGLE_SAMPLE_PER_BUFFER |
                     MFT_OUTPUT_STREAM_FIXED_SAMPLE_SIZE | (on_chip ? MFT_OUTPUT_STREAM_PROVIDES_SAMPLES : 0);
        i->cbSize = bytes(wide);
        return S_OK;
    }
    STDMETHODIMP GetAttributes(IMFAttributes **p) override {
        if (!p) return E_POINTER;
        (*p = attrs)->AddRef();
        return S_OK;
    }
    STDMETHODIMP GetInputStreamAttributes(DWORD, IMFAttributes **) override { return E_NOTIMPL; }
    STDMETHODIMP GetOutputStreamAttributes(DWORD id, IMFAttributes **p) override {
        if (id) return MF_E_INVALIDSTREAMNUMBER;
        if (!p) return E_POINTER;
        (*p = out_attrs)->AddRef();
        return S_OK;
    }
    STDMETHODIMP DeleteInputStream(DWORD) override { return E_NOTIMPL; }
    STDMETHODIMP AddInputStreams(DWORD, DWORD *) override { return E_NOTIMPL; }

    STDMETHODIMP GetInputAvailableType(DWORD id, DWORD n, IMFMediaType **p) override {
        if (id) return MF_E_INVALIDSTREAMNUMBER;
        if (!p) return E_POINTER;
        if (n) return MF_E_NO_MORE_TYPES;
        HRESULT hr = MFCreateMediaType(p);
        if (FAILED(hr)) return hr;
        (*p)->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        (*p)->SetGUID(MF_MT_SUBTYPE, FMT_HEVC);
        return S_OK;
    }
    STDMETHODIMP GetOutputAvailableType(DWORD id, DWORD n, IMFMediaType **p) override {
        if (id) return MF_E_INVALIDSTREAMNUMBER;
        if (!p) return E_POINTER;
        Lock l(cs);
        if (!in) return MF_E_TRANSFORM_TYPE_NOT_SET;
        // 10 bit first, then 8 bit for all those that cannot take more: Windows itself has no converter for it.
        // After a choice was made, that one first: a change of size must not change it.
        return n > (deep ? 1u : 0u) ? MF_E_NO_MORE_TYPES : make_type(p, deep && wide == !n);
    }

    STDMETHODIMP SetInputType(DWORD id, IMFMediaType *t, DWORD flags) override {
        if (id) return MF_E_INVALIDSTREAMNUMBER;
        Lock l(cs);
        if (!t) {
            close();
            drop(in);
            drop(out);
            return S_OK;
        }
        GUID major = {}, sub = {};
        t->GetGUID(MF_MT_MAJOR_TYPE, &major);
        t->GetGUID(MF_MT_SUBTYPE, &sub);
        UINT32 nw = 0, nh = 0;
        if (major != MFMediaType_Video || sub != FMT_HEVC || FAILED(MFGetAttributeSize(t, MF_MT_FRAME_SIZE, &nw, &nh)) ||
            nw < 2 || nh < 2 || nw > 16384 || nh > 16384)
            return MF_E_INVALIDMEDIATYPE;
        if (flags & MFT_SET_TYPE_TEST_ONLY) return S_OK;
        drop(in);
        drop(out);
        (in = t)->AddRef();
        w = nw & ~1u;
        h = nh & ~1u;
        const HRESULT hr = start();
        wide = deep;
        toned = announced = false;
        if (FAILED(hr)) {
            close();
            drop(in);
            return hr;
        }
        return S_OK;
    }
    STDMETHODIMP SetOutputType(DWORD id, IMFMediaType *t, DWORD flags) override {
        if (id) return MF_E_INVALIDSTREAMNUMBER;
        Lock l(cs);
        if (!t) {
            drop(out);
            return S_OK;
        }
        if (!in) return MF_E_TRANSFORM_TYPE_NOT_SET;
        GUID sub = {};
        UINT32 nw = 0, nh = 0;
        t->GetGUID(MF_MT_SUBTYPE, &sub);
        MFGetAttributeSize(t, MF_MT_FRAME_SIZE, &nw, &nh);
        if ((sub != FMT_NV12 && !(deep && sub == FMT_P010)) || nw != w || nh != h) return MF_E_INVALIDMEDIATYPE;
        if (flags & MFT_SET_TYPE_TEST_ONLY) return S_OK;
        drop(out);
        (out = t)->AddRef();
        wide = sub == FMT_P010;
        return S_OK;
    }
    STDMETHODIMP GetInputCurrentType(DWORD id, IMFMediaType **p) override { return current(id, in, p); }
    STDMETHODIMP GetOutputCurrentType(DWORD id, IMFMediaType **p) override { return current(id, out, p); }
    HRESULT current(DWORD id, IMFMediaType *&src, IMFMediaType **p) {
        if (id) return MF_E_INVALIDSTREAMNUMBER;
        if (!p) return E_POINTER;
        Lock l(cs);
        if (!src) return MF_E_TRANSFORM_TYPE_NOT_SET;
        IMFMediaType *t = nullptr;
        HRESULT hr = MFCreateMediaType(&t);
        if (SUCCEEDED(hr)) hr = src->CopyAllItems(t);
        if (FAILED(hr)) drop(t);
        *p = t;
        return hr;
    }

    STDMETHODIMP GetInputStatus(DWORD id, DWORD *f) override {
        if (id) return MF_E_INVALIDSTREAMNUMBER;
        if (!f) return E_POINTER;
        Lock l(cs);
        *f = ready || draining ? 0 : MFT_INPUT_STATUS_ACCEPT_DATA;
        return S_OK;
    }
    STDMETHODIMP GetOutputStatus(DWORD *) override { return E_NOTIMPL; }
    STDMETHODIMP SetOutputBounds(LONGLONG, LONGLONG) override { return E_NOTIMPL; }
    STDMETHODIMP ProcessEvent(DWORD, IMFMediaEvent *) override { return E_NOTIMPL; }

    STDMETHODIMP ProcessMessage(MFT_MESSAGE_TYPE m, ULONG_PTR p) override {
        Lock l(cs);
        if (m == MFT_MESSAGE_SET_D3D_MANAGER) return take_chip(reinterpret_cast<IUnknown *>(p));
        if (!ctx) return S_OK;
        if (m == MFT_MESSAGE_COMMAND_FLUSH) {
            avcodec_flush_buffers(ctx);
            av_frame_unref(frame);
            ready = draining = false;
        } else if (m == MFT_MESSAGE_COMMAND_DRAIN && !draining) {
            avcodec_send_packet(ctx, nullptr);
            draining = true;
        }
        return S_OK;
    }

    STDMETHODIMP ProcessInput(DWORD id, IMFSample *s, DWORD) override {
        if (id) return MF_E_INVALIDSTREAMNUMBER;
        if (!s) return E_POINTER;
        Lock l(cs);
        check_chip();
        if (!ctx || !out) return MF_E_TRANSFORM_TYPE_NOT_SET;
        if (ready || draining) return MF_E_NOTACCEPTING;
        IMFMediaBuffer *b = nullptr;
        HRESULT hr = s->ConvertToContiguousBuffer(&b);
        if (FAILED(hr)) return hr;
        BYTE *d = nullptr;
        DWORD n = 0;
        hr = b->Lock(&d, nullptr, &n);
        if (SUCCEEDED(hr)) {
            hr = n > INT_MAX - AV_INPUT_BUFFER_PADDING_SIZE || av_new_packet(pkt, static_cast<int>(n)) < 0 ? E_OUTOFMEMORY : S_OK;
            if (SUCCEEDED(hr)) memcpy(pkt->data, d, n);
            b->Unlock();
        }
        drop(b);
        if (FAILED(hr)) return hr;
        LONGLONG t = 0;
        pkt->pts = SUCCEEDED(s->GetSampleTime(&t)) ? t : AV_NOPTS_VALUE;
        pkt->duration = SUCCEEDED(s->GetSampleDuration(&t)) ? t : 0;
        const int r = avcodec_send_packet(ctx, pkt);
        av_packet_unref(pkt);
        if (r == AVERROR(EAGAIN)) return MF_E_NOTACCEPTING;
        return r == AVERROR(ENOMEM) ? E_OUTOFMEMORY : S_OK;  // a damaged picture is skipped, the next one may be fine
    }

    STDMETHODIMP ProcessOutput(DWORD, DWORD n, MFT_OUTPUT_DATA_BUFFER *o, DWORD *status) override {
        if (n != 1 || !o || !status) return E_INVALIDARG;
        Lock l(cs);
        *status = 0;
        o->dwStatus = 0;
        if (!in) return MF_E_TRANSFORM_TYPE_NOT_SET;
        check_chip();
        HRESULT hr = next_frame();
        if (FAILED(hr)) return hr;
        const bool d = kind(frame) == AV_PIX_FMT_YUV420P10 || kind(frame) == AV_PIX_FMT_P010;
        const bool tones = can_tone();
        // Always at the first picture, as Microsoft's decoders do: without that a player that shows its pictures nowhere stopped
        // after three of them and never came to the end of the clip.
        if (static_cast<UINT32>(frame->width) != w || static_cast<UINT32>(frame->height) != h || d != deep || tones != toned || !announced) {
            announced = true;
            w = frame->width;
            h = frame->height;
            if (d != deep) wide = deep = d;
            if (tones != toned) {
                toned = tones;
                wide = deep && !toned;  // the better one comes first
            }
            drop(out);
            o->dwStatus = MFT_OUTPUT_DATA_BUFFER_FORMAT_CHANGE;
            return MF_E_TRANSFORM_STREAM_CHANGE;
        }
        if (!out) return MF_E_TRANSFORM_TYPE_NOT_SET;
        // Without a sample from the player: on the chip if it is there with all its bits, otherwise in plain memory (also for a
        // player that took its chip back and still waits for samples of ours).
        IMFSample *s = o->pSample;
        IMFMediaBuffer *b = nullptr;
        const bool stays = !s && frame->format == AV_PIX_FMT_D3D11 && (wide == deep || toned);
        if (s) {
            hr = s->GetBufferByIndex(0, &b);
        } else {
            hr = MFCreateSample(&s);
            if (SUCCEEDED(hr)) hr = stays ? on_the_chip(&b) : MFCreateMemoryBuffer(bytes(wide), &b);
            if (SUCCEEDED(hr)) hr = s->AddBuffer(b);
        }
        if (SUCCEEDED(hr) && !stays && toned && !wide) {
            hr = toned_to(b);
        } else if (SUCCEEDED(hr) && !stays) {
            if (frame->format == AV_PIX_FMT_D3D11) hr = fetch();
            if (SUCCEEDED(hr)) hr = copy_to(b);
        }
        drop(b);
        if (FAILED(hr)) {
            if (!o->pSample) drop(s);
            return hr;
        }
        if (frame->pts != AV_NOPTS_VALUE) s->SetSampleTime(frame->pts);
        if (frame->duration > 0) s->SetSampleDuration(frame->duration);
        o->pSample = s;
        av_frame_unref(frame);
        ready = false;
        return S_OK;
    }
};

// Folder previews of .mov files. Windows' own code gives none for iPhone clips: it stops at 10-bit pictures, and at the
// number notes (live-photo.auto and others) in every Live Photo, whatever the video format.
class MovPreview final : public IThumbnailProvider, public IInitializeWithStream {
    volatile LONG refs = 1;
    IStream *file = nullptr;

    ~MovPreview() {
        drop(file);
        InterlockedDecrement(&g_refs);
    }

    static HRESULT read(UINT side, IMFByteStream *bytes, IMFSourceReader **rp, IMFSample **sp, UINT32 *w, UINT32 *h) {
        static const DWORD V = MF_SOURCE_READER_FIRST_VIDEO_STREAM;
        IMFAttributes *a = nullptr;
        IMFMediaType *t = nullptr;
        if (SUCCEEDED(bytes->QueryInterface(__uuidof(IMFAttributes), reinterpret_cast<void **>(&a)))) {
            a->SetString(MF_BYTESTREAM_CONTENT_TYPE, L"video/quicktime");  // a stream has no file name to tell
            drop(a);
        }
        HRESULT hr = MFCreateAttributes(&a, 1);
        if (SUCCEEDED(hr)) hr = a->SetUINT32(MF_SOURCE_READER_ENABLE_ADVANCED_VIDEO_PROCESSING, TRUE);  // colours and size
        if (SUCCEEDED(hr)) hr = MFCreateSourceReaderFromByteStream(bytes, a, rp);
        drop(a);
        if (FAILED(hr)) return hr;
        IMFSourceReader *r = *rp;
        r->SetStreamSelection(MF_SOURCE_READER_ALL_STREAMS, FALSE);
        hr = r->SetStreamSelection(V, TRUE);
        if (SUCCEEDED(hr)) hr = r->GetNativeMediaType(V, 0, &t);
        if (SUCCEEDED(hr)) hr = MFGetAttributeSize(t, MF_MT_FRAME_SIZE, w, h);
        if (SUCCEEDED(hr) && MFGetAttributeUINT32(t, MF_MT_VIDEO_ROTATION, 0) % 180) {  // Windows turns the picture into this frame
            const UINT32 x = *w;
            *w = *h;
            *h = x;
        }
        drop(t);
        if (FAILED(hr)) return hr;
        const UINT32 big = *w > *h ? *w : *h;
        if (!*w || !*h || big > 16384 || !side) return MF_E_INVALIDMEDIATYPE;
        if (big > side) {
            *w = MulDiv(*w, side, big);
            *h = MulDiv(*h, side, big);
            if (!*w) *w = 1;
            if (!*h) *h = 1;
        }
        hr = MFCreateMediaType(&t);
        if (FAILED(hr)) return hr;
        t->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        t->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32);
        MFSetAttributeSize(t, MF_MT_FRAME_SIZE, *w, *h);
        t->SetUINT32(MF_MT_DEFAULT_STRIDE, *w * 4);  // top row first
        hr = r->SetCurrentMediaType(V, nullptr, t);
        drop(t);
        PROPVARIANT at;
        PropVariantInit(&at);
        if (SUCCEEDED(hr) && SUCCEEDED(r->GetPresentationAttribute(MF_SOURCE_READER_MEDIASOURCE, MF_PD_DURATION, &at))) {
            at.hVal.QuadPart = at.uhVal.QuadPart / 3;  // the first pictures are often black or shaky
            at.vt = VT_I8;
            r->SetCurrentPosition(GUID{}, at);
        }
        for (DWORD flags = 0; SUCCEEDED(hr) && !*sp && !(flags & MF_SOURCE_READERF_ENDOFSTREAM);)
            hr = r->ReadSample(V, 0, nullptr, &flags, nullptr, sp);
        return SUCCEEDED(hr) && !*sp ? MF_E_INVALID_STREAM_DATA : hr;
    }

    static HRESULT draw(IMFSample *s, UINT32 w, UINT32 h, HBITMAP *out) {
        IMFMediaBuffer *b = nullptr;
        BYTE *raw = nullptr;
        DWORD n = 0;
        HRESULT hr = s->ConvertToContiguousBuffer(&b);
        if (SUCCEEDED(hr)) hr = b->Lock(&raw, nullptr, &n);
        if (SUCCEEDED(hr)) {
            BITMAPINFO i = {};
            i.bmiHeader = {sizeof i.bmiHeader, static_cast<LONG>(w), -static_cast<LONG>(h), 1, 32, BI_RGB, 0, 0, 0, 0, 0};
            void *bits = nullptr;
            HBITMAP bmp = n < w * h * 4 ? nullptr : CreateDIBSection(nullptr, &i, DIB_RGB_COLORS, &bits, nullptr, 0);
            if (bmp) {
                memcpy(bits, raw, w * h * 4);
                *out = bmp;
            } else {
                hr = E_FAIL;
            }
            b->Unlock();
        }
        drop(b);
        return hr;
    }

public:
    MovPreview() { InterlockedIncrement(&g_refs); }
    HRESULT init() { return S_OK; }

    STDMETHODIMP QueryInterface(REFIID iid, void **p) override {
        if (!p) return E_POINTER;
        *p = nullptr;
        if (iid == IID_IUnknown || iid == __uuidof(IThumbnailProvider)) *p = static_cast<IThumbnailProvider *>(this);
        if (iid == __uuidof(IInitializeWithStream)) *p = static_cast<IInitializeWithStream *>(this);
        if (!*p) return E_NOINTERFACE;
        AddRef();
        return S_OK;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return InterlockedIncrement(&refs); }
    STDMETHODIMP_(ULONG) Release() override {
        const LONG n = InterlockedDecrement(&refs);
        if (!n) delete this;
        return n;
    }

    STDMETHODIMP Initialize(IStream *s, DWORD) override {
        if (!s) return E_POINTER;
        if (file) return HRESULT_FROM_WIN32(ERROR_ALREADY_INITIALIZED);
        (file = s)->AddRef();
        return S_OK;
    }
    STDMETHODIMP GetThumbnail(UINT side, HBITMAP *bmp, WTS_ALPHATYPE *alpha) override {
        if (!bmp || !alpha) return E_POINTER;
        *bmp = nullptr;
        *alpha = WTSAT_RGB;
        if (!file) return E_UNEXPECTED;
        HRESULT hr = MFStartup(MF_VERSION, MFSTARTUP_LITE);
        if (FAILED(hr)) return hr;
        IMFByteStream *bytes = nullptr;
        IMFSourceReader *r = nullptr;
        IMFSample *s = nullptr;
        UINT32 w = 0, h = 0;
        hr = MFCreateMFByteStreamOnStream(file, &bytes);
        if (SUCCEEDED(hr)) hr = read(side, bytes, &r, &s, &w, &h);
        if (SUCCEEDED(hr)) hr = draw(s, w, h, bmp);
        drop(s);
        drop(r);
        // shortcut: Windows may keep a clip it cannot open at all (cut off, 1 in 10) until this helper ends; a stream of our own
        // that can be taken away would solve it. Neither Close() nor keeping the platform up does (measured 2026-12-27).
        drop(bytes);
        MFShutdown();
        return hr;
    }
};

template <class T> class Factory final : public IClassFactory {
public:
    STDMETHODIMP QueryInterface(REFIID iid, void **p) override {
        if (!p) return E_POINTER;
        *p = iid == IID_IUnknown || iid == IID_IClassFactory ? this : nullptr;
        return *p ? S_OK : E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return 2; }  // one static object, never freed
    STDMETHODIMP_(ULONG) Release() override { return 1; }
    STDMETHODIMP CreateInstance(IUnknown *outer, REFIID iid, void **p) override {
        if (!p) return E_POINTER;
        *p = nullptr;
        if (outer) return CLASS_E_NOAGGREGATION;
        T *d = new (std::nothrow) T;
        if (!d) return E_OUTOFMEMORY;
        HRESULT hr = d->init();
        if (SUCCEEDED(hr)) hr = d->QueryInterface(iid, p);
        d->Release();
        return hr;
    }
    STDMETHODIMP LockServer(BOOL on) override {
        on ? InterlockedIncrement(&g_refs) : InterlockedDecrement(&g_refs);
        return S_OK;
    }
};

extern "C" __declspec(dllexport) HRESULT WINAPI DllGetClassObject(REFCLSID c, REFIID iid, void **p) {
    static Factory<Decoder> decoder;
    static Factory<MovPreview> preview;
    if (p) *p = nullptr;
    if (c == CLSID_HevcDec) return decoder.QueryInterface(iid, p);
    return c == CLSID_MovPreview ? preview.QueryInterface(iid, p) : CLASS_E_CLASSNOTAVAILABLE;
}

extern "C" __declspec(dllexport) HRESULT WINAPI DllCanUnloadNow() { return g_refs ? S_FALSE : S_OK; }
