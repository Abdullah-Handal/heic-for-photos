// Test tool: asks Windows (not our DLL) to open files, the way Photos and Explorer do.
//   wintest <out folder> <file>...
// .heic: every pixel through WIC, written as raw BGR to <out>/<n>.bgr. Others: frames through the MF source reader;
// changes = how often the picture format changed on the way, turn = the "show it turned" note that reaches the player.
// Every clip is read like a simple program does (8 bits, no graphics chip) and like a player does (10 bits if it has them, with
// the chip: chip_...); picture 8 goes to <n>.soft and <n>.chip, and that of the two other pairings to <n>.soft10 and <n>.chip8.
// cpu = seconds of processor work.
// Both: the folder preview, asked from the shell, written as raw BGR to <out>/<n>.preview.
//   wintest <out folder> -hard <clip>...
// What other programs do to the decoder: keep every picture, export with an encoder that reads without the chip (<n>.mp4, its
// picture 8 to <n>.export, that of the clip to <n>.soft), exchange the graphics device or take it back half-way.
// Environment DEC=<dll>: use that decoder, in this program only, whatever is installed (not for photos and previews).
#define INITGUID
#include <windows.h>
#include <d3d10.h>
#include <d3d11.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mftransform.h>
#include <shobjidl.h>
#include <stdio.h>
#include <wincodec.h>
#include <vector>

static double now() {
    LARGE_INTEGER f, c;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&c);
    return double(c.QuadPart) / double(f.QuadPart);
}

// Seconds of processor work this program has used so far: near nothing while the graphics chip decodes.
static double work() {
    FILETIME a, b, k, u;
    GetProcessTimes(GetCurrentProcess(), &a, &b, &k, &u);
    return double((ULONGLONG(k.dwHighDateTime) << 32 | k.dwLowDateTime) + (ULONGLONG(u.dwHighDateTime) << 32 | u.dwLowDateTime)) / 1e7;
}

static HRESULT photo(IWICImagingFactory *w, const wchar_t *file, const wchar_t *out, UINT *x, UINT *y) {
    IWICBitmapDecoder *d = nullptr;
    IWICBitmapFrameDecode *f = nullptr;
    IWICFormatConverter *c = nullptr;
    BYTE *p = nullptr;
    HRESULT hr = w->CreateDecoderFromFilename(file, nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &d);
    if (SUCCEEDED(hr)) hr = d->GetFrame(0, &f);
    if (SUCCEEDED(hr)) hr = f->GetSize(x, y);
    if (SUCCEEDED(hr)) hr = w->CreateFormatConverter(&c);
    if (SUCCEEDED(hr))
        hr = c->Initialize(f, GUID_WICPixelFormat24bppBGR, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom);
    if (SUCCEEDED(hr)) {
        const UINT n = *x * *y * 3;
        p = static_cast<BYTE *>(malloc(n));
        hr = p ? c->CopyPixels(nullptr, *x * 3, n, p) : E_OUTOFMEMORY;
        if (SUCCEEDED(hr)) {
            FILE *o = _wfopen(out, L"wb");
            if (o) fwrite(p, 1, n, o), fclose(o);
        }
        free(p);
    }
    if (c) c->Release();
    if (f) f->Release();
    if (d) d->Release();
    return hr;
}

static HRESULT preview(const wchar_t *file, const wchar_t *out, LONG *x, LONG *y) {
    IShellItemImageFactory *f = nullptr;
    HBITMAP b = nullptr;
    HRESULT hr = SHCreateItemFromParsingName(file, nullptr, IID_PPV_ARGS(&f));
    if (SUCCEEDED(hr)) hr = f->GetImage(SIZE{256, 256}, SIIGBF_THUMBNAILONLY, &b);
    if (f) f->Release();
    if (FAILED(hr)) return hr;
    BITMAP m = {};
    GetObjectW(b, sizeof m, &m);
    *x = m.bmWidth;
    *y = m.bmHeight;
    BITMAPINFO i = {};
    i.bmiHeader = {sizeof i.bmiHeader, *x, -*y, 1, 32, BI_RGB, 0, 0, 0, 0, 0};
    BYTE *p = static_cast<BYTE *>(malloc(size_t(*x) * *y * 4));
    HDC dc = GetDC(nullptr);
    FILE *o = p && GetDIBits(dc, b, 0, *y, p, &i, DIB_RGB_COLORS) ? _wfopen(out, L"wb") : nullptr;
    for (LONG n = 0; o && n < *x * *y; n++) fwrite(p + n * 4, 1, 3, o);
    if (o) fclose(o);
    ReleaseDC(nullptr, dc);
    free(p);
    DeleteObject(b);
    return o ? S_OK : E_FAIL;
}

struct Film {
    HRESULT hr = E_FAIL;
    UINT x = 0, y = 0, frames = 0, backwards = 0, changes = 0, turn = 0;
    UINT primaries = 0, curve = 0, matrix = 0;  // the notes on colour that reach the program
    bool on_chip = false;  // the graphics chip decodes
    double length = 0, s = 0, cpu = 0, first = 0;  // first = seconds from opening the file to its first picture
};

// The graphics chip the way a player hands it to a decoder; none = nullptr. With g: a new device for that one.
static IMFDXGIDeviceManager *graphics_chip(IMFDXGIDeviceManager *g = nullptr) {
    static UINT token = 0;  // one manager at a time is enough here
    ID3D11Device *d = nullptr;
    ID3D10Multithread *m = nullptr;
    if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_VIDEO_SUPPORT, nullptr, 0, D3D11_SDK_VERSION, &d,
                                 nullptr, nullptr)))
        return nullptr;
    if (SUCCEEDED(d->QueryInterface(IID_PPV_ARGS(&m)))) m->SetMultithreadProtected(TRUE), m->Release();
    if (g || SUCCEEDED(MFCreateDXGIDeviceManager(&token, &g))) g->ResetDevice(d, token);
    d->Release();
    return g;
}

static void save(IMFSample *s, const wchar_t *out) {
    IMFMediaBuffer *b = nullptr;
    BYTE *p = nullptr;
    DWORD n = 0;
    if (FAILED(s->ConvertToContiguousBuffer(&b))) return;
    if (SUCCEEDED(b->Lock(&p, nullptr, &n))) {
        FILE *o = _wfopen(out, L"wb");
        if (o) fwrite(p, 1, n, o), fclose(o);
        b->Unlock();
    }
    b->Release();
}

static const DWORD V = MF_SOURCE_READER_FIRST_VIDEO_STREAM;

static HRESULT open(const wchar_t *file, IMFDXGIDeviceManager *chip, bool ten, IMFSourceReader **r) {
    IMFAttributes *a = nullptr;
    IMFMediaType *t = nullptr;
    MFCreateAttributes(&a, 1);
    if (chip) a->SetUnknown(MF_SOURCE_READER_D3D_MANAGER, chip);
    HRESULT hr = MFCreateSourceReaderFromURL(file, a, r);
    a->Release();
    if (SUCCEEDED(hr)) hr = (*r)->SetStreamSelection(MF_SOURCE_READER_ALL_STREAMS, FALSE);
    if (SUCCEEDED(hr)) hr = (*r)->SetStreamSelection(V, TRUE);
    const GUID formats[] = {ten ? MFVideoFormat_P010 : MFVideoFormat_NV12, ten ? MFVideoFormat_NV12 : MFVideoFormat_P010};
    if (SUCCEEDED(hr))
        for (const GUID &sub : formats) {
            MFCreateMediaType(&t);
            t->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
            t->SetGUID(MF_MT_SUBTYPE, sub);
            hr = (*r)->SetCurrentMediaType(V, nullptr, t);
            t->Release();
            if (SUCCEEDED(hr)) break;
        }
    return hr;
}

static IMFTransform *decoder(IMFSourceReader *r) {
    IMFSourceReaderEx *x = nullptr;
    IMFTransform *t = nullptr;
    if (FAILED(r->QueryInterface(IID_PPV_ARGS(&x)))) return nullptr;
    x->GetTransformForStream(V, 0, nullptr, &t);
    x->Release();
    return t;
}

static Film video(const wchar_t *file, const wchar_t *out, IMFDXGIDeviceManager *chip, bool ten, UINT stop = UINT_MAX) {
    Film f;
    const double opened = now();
    IMFSourceReader *r = nullptr;
    IMFMediaType *t = nullptr;
    f.hr = open(file, chip, ten, &r);
    MFT_OUTPUT_STREAM_INFO info = {};
    if (IMFTransform *d = SUCCEEDED(f.hr) ? decoder(r) : nullptr) d->GetOutputStreamInfo(0, &info), d->Release();
    f.on_chip = info.dwFlags & MFT_OUTPUT_STREAM_PROVIDES_SAMPLES;
    LONGLONG last = -1;
    const double start = now(), before = work();
    while (SUCCEEDED(f.hr) && f.frames < stop && now() - start < 20) {
        DWORD flags = 0;
        LONGLONG ts = 0;
        IMFSample *s = nullptr;
        f.hr = r->ReadSample(V, 0, nullptr, &flags, &ts, &s);
        if (s) {
            if (++f.frames == 1) f.first = now() - opened;
            if (f.frames == 8) save(s, out);
            if (ts <= last) ++f.backwards;
            last = ts;
            s->Release();
        }
        if (flags & MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED) ++f.changes;
        if (flags & MF_SOURCE_READERF_ENDOFSTREAM) break;
    }
    f.s = now() - start;
    f.cpu = work() - before;
    f.length = last / 1e7;
    if (SUCCEEDED(f.hr) && SUCCEEDED(r->GetCurrentMediaType(V, &t))) {
        MFGetAttributeSize(t, MF_MT_FRAME_SIZE, &f.x, &f.y);
        f.turn = MFGetAttributeUINT32(t, MF_MT_VIDEO_ROTATION, 0);
        f.primaries = MFGetAttributeUINT32(t, MF_MT_VIDEO_PRIMARIES, 0);
        f.curve = MFGetAttributeUINT32(t, MF_MT_TRANSFER_FUNCTION, 0);
        f.matrix = MFGetAttributeUINT32(t, MF_MT_YUV_MATRIX, 0);
        t->Release();
    }
    if (r) r->Release();
    return f;
}

// All pictures of a clip in one number.
struct Sum {
    UINT frames = 0, on_chip = 0;
    unsigned all = 2166136261u;

    void add(IMFSample *s) {
        IMFMediaBuffer *b = nullptr;
        IMFDXGIBuffer *c = nullptr;
        BYTE *p = nullptr;
        DWORD n = 0;
        if (FAILED(s->ConvertToContiguousBuffer(&b))) return;
        if (SUCCEEDED(b->QueryInterface(IID_PPV_ARGS(&c)))) on_chip++, c->Release();
        if (SUCCEEDED(b->Lock(&p, nullptr, &n))) {
            for (DWORD i = 0; i < n; i++) all = (all ^ p[i]) * 16777619u;
            b->Unlock();
            frames++;
        }
        b->Release();
    }
};

// Reads on to the end, or `stop` pictures. keep: holds every picture until the last one is there.
static Sum read(IMFSourceReader *r, bool keep, size_t stop = 1000) {
    Sum f;
    std::vector<IMFSample *> held;
    for (DWORD flags = 0; !(flags & MF_SOURCE_READERF_ENDOFSTREAM) && f.frames + held.size() < stop;) {
        IMFSample *s = nullptr;
        if (FAILED(r->ReadSample(V, 0, nullptr, &flags, nullptr, &s))) break;
        if (s && keep) {
            held.push_back(s);
        } else if (s) {
            f.add(s);
            s->Release();
        }
    }
    for (IMFSample *s : held) f.add(s), s->Release();
    return f;
}

// What an editor does: our decoder on the chip, then Windows' H.264 encoder on the processor.
static HRESULT export_clip(const wchar_t *file, const wchar_t *out, IMFDXGIDeviceManager *chip) {
    IMFSourceReader *r = nullptr;
    IMFSinkWriter *w = nullptr;
    IMFMediaType *in = nullptr, *t = nullptr;
    DWORD stream = 0;
    HRESULT hr = open(file, chip, false, &r);
    if (SUCCEEDED(hr)) hr = r->GetCurrentMediaType(V, &in);
    if (SUCCEEDED(hr)) hr = MFCreateSinkWriterFromURL(out, nullptr, nullptr, &w);
    if (SUCCEEDED(hr)) hr = MFCreateMediaType(&t);
    if (SUCCEEDED(hr)) {
        for (const GUID *k : {&MF_MT_FRAME_SIZE, &MF_MT_FRAME_RATE, &MF_MT_PIXEL_ASPECT_RATIO}) {
            UINT64 v = 0;
            in->GetUINT64(*k, &v);
            t->SetUINT64(*k, v);
        }
        t->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        t->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_H264);
        t->SetUINT32(MF_MT_AVG_BITRATE, 20000000);
        t->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
        hr = w->AddStream(t, &stream);
    }
    if (SUCCEEDED(hr)) hr = w->SetInputMediaType(stream, in, nullptr);
    if (SUCCEEDED(hr)) hr = w->BeginWriting();
    for (DWORD flags = 0; SUCCEEDED(hr) && !(flags & MF_SOURCE_READERF_ENDOFSTREAM);) {
        IMFSample *s = nullptr;
        hr = r->ReadSample(V, 0, nullptr, &flags, nullptr, &s);
        if (s) {
            if (SUCCEEDED(hr)) hr = w->WriteSample(stream, s);
            s->Release();
        }
    }
    if (SUCCEEDED(hr)) hr = w->Finalize();
    if (t) t->Release();
    if (in) in->Release();
    if (w) w->Release();
    if (r) r->Release();
    return hr;
}

// A decoder that cannot start again when it gets the chip (the header has grown too big to be true) must survive the next flush.
static HRESULT refused_restart(IMFDXGIDeviceManager *chip) {
    const MFT_REGISTER_TYPE_INFO hevc = {MFMediaType_Video, MFVideoFormat_HEVC};
    IMFActivate **found = nullptr;
    UINT32 n = 0;
    IMFTransform *d = nullptr;
    IMFMediaType *t = nullptr;
    HRESULT hr = MFTEnumEx(MFT_CATEGORY_VIDEO_DECODER, MFT_ENUM_FLAG_SYNCMFT | MFT_ENUM_FLAG_LOCALMFT, &hevc, nullptr, &found, &n);
    if (SUCCEEDED(hr)) hr = n ? found[0]->ActivateObject(IID_PPV_ARGS(&d)) : E_FAIL;
    for (UINT32 i = 0; i < n; i++) found[i]->Release();
    CoTaskMemFree(found);
    if (SUCCEEDED(hr)) hr = MFCreateMediaType(&t);
    if (FAILED(hr)) return hr;
    t->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    t->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_HEVC);
    MFSetAttributeSize(t, MF_MT_FRAME_SIZE, 640, 480);
    hr = d->SetInputType(0, t, 0);
    const std::vector<BYTE> header(2 << 20, 1);
    t->SetBlob(MF_MT_MPEG_SEQUENCE_HEADER, header.data(), static_cast<UINT32>(header.size()));
    if (SUCCEEDED(hr)) hr = SUCCEEDED(d->ProcessMessage(MFT_MESSAGE_SET_D3D_MANAGER, reinterpret_cast<ULONG_PTR>(chip))) ? E_FAIL : S_OK;
    if (SUCCEEDED(hr)) hr = d->ProcessMessage(MFT_MESSAGE_COMMAND_FLUSH, 0);
    t->Release();
    d->Release();
    return hr;
}

static void hard(const wchar_t *file, const wchar_t *folder, int n) {
    wchar_t out[MAX_PATH], film[MAX_PATH];
    IMFSourceReader *r = nullptr;
    IMFDXGIDeviceManager *chip = graphics_chip();
    auto print = [](const char *what, const Sum &f) { printf(" %s=%08X/%u/%u", what, f.all, f.frames, f.on_chip); };
    printf("hard %d", n);
    if (SUCCEEDED(open(file, nullptr, true, &r))) print("plain", read(r, false));
    if (r) r->Release();
    for (const char *what : {"kept", "exchanged", "taken_back"}) {
        r = nullptr;
        IMFTransform *d = SUCCEEDED(open(file, chip, true, &r)) ? decoder(r) : nullptr;
        if (d && *what != 'k') {
            read(r, false, 40);
            if (*what == 'e') graphics_chip(chip);
            else d->ProcessMessage(MFT_MESSAGE_SET_D3D_MANAGER, 0);
            PROPVARIANT start = {};
            start.vt = VT_I8;
            r->SetCurrentPosition(GUID{}, start);  // from the first picture again: every one must be right
        }
        if (d) print(what, read(r, *what == 'k')), d->Release();
        if (r) r->Release();
    }
    swprintf(out, MAX_PATH, L"%ls\\%d.soft", folder, n);
    video(file, out, nullptr, false, 8);
    swprintf(film, MAX_PATH, L"%ls\\%d.mp4", folder, n);
    printf(" export_hr=%08lX", export_clip(file, film, chip));
    swprintf(out, MAX_PATH, L"%ls\\%d.export", folder, n);
    const Film f = video(film, out, nullptr, false);
    printf(" export=%ux%u/%u", f.x, f.y, f.frames);
    fflush(stdout);  // a decoder that fails the next one takes the program with it
    printf(" restart_hr=%08lX\n", refused_restart(chip));
    if (chip) chip->Release();
}

static HRESULT use_local(const wchar_t *dll) {
    typedef HRESULT(WINAPI * Get)(REFCLSID, REFIID, void **);
    const GUID id = {0x5b1e7a60, 0x6a0c, 0x4b0e, {0x9b, 0x55, 0x2d, 0x0c, 0x6e, 0x4b, 0x7f, 0x11}};
    HMODULE m = LoadLibraryExW(dll, nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    Get get = m ? reinterpret_cast<Get>(reinterpret_cast<void *>(GetProcAddress(m, "DllGetClassObject"))) : nullptr;
    IClassFactory *f = nullptr;
    const HRESULT hr = get ? get(id, IID_PPV_ARGS(&f)) : E_FAIL;
    const MFT_REGISTER_TYPE_INFO in = {MFMediaType_Video, MFVideoFormat_HEVC};
    const MFT_REGISTER_TYPE_INFO out[] = {{MFMediaType_Video, MFVideoFormat_NV12}, {MFMediaType_Video, MFVideoFormat_P010}};
    return FAILED(hr) ? hr : MFTRegisterLocal(f, MFT_CATEGORY_VIDEO_DECODER, L"HEVC decoder under test", 0, 1, &in, 2, out);
}

int wmain(int argc, wchar_t **argv) {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    MFStartup(MF_VERSION, MFSTARTUP_FULL);
    if (const wchar_t *dll = _wgetenv(L"DEC"))
        if (FAILED(use_local(dll))) return 2;
    if (argc > 2 && !wcscmp(argv[2], L"-hard")) {
        for (int i = 3; i < argc; i++) hard(argv[i], argv[1], i - 3), fflush(stdout);
        MFShutdown();
        return 0;
    }
    IWICImagingFactory *w = nullptr;
    CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&w));
    for (int i = 2; i < argc; i++) {
        UINT x = 0, y = 0;
        LONG px = 0, py = 0;
        const size_t n = wcslen(argv[i]);
        const double t = now();
        wchar_t out[MAX_PATH];
        if (n > 5 && !_wcsicmp(argv[i] + n - 5, L".heic")) {
            swprintf(out, MAX_PATH, L"%ls\\%d.bgr", argv[1], i - 2);
            const HRESULT hr = photo(w, argv[i], out, &x, &y);
            printf("photo %d hr=%08lX size=%ux%u s=%.2f", i - 2, hr, x, y, now() - t);
        } else {
            swprintf(out, MAX_PATH, L"%ls\\%d.soft", argv[1], i - 2);
            Film f = video(argv[i], out, nullptr, false);
            printf("video %d hr=%08lX size=%ux%u frames=%u upto=%.2f backwards=%u changes=%u turn=%u s=%.2f cpu=%.2f first=%.2f", i - 2, f.hr, f.x, f.y,
                   f.frames, f.length, f.backwards, f.changes, f.turn, f.s, f.cpu, f.first);
            swprintf(out, MAX_PATH, L"%ls\\%d.chip", argv[1], i - 2);
            IMFDXGIDeviceManager *chip = graphics_chip();
            f = chip ? video(argv[i], out, chip, true) : Film();
            printf(" chip_hr=%08lX chip_size=%ux%u chip_frames=%u chip_backwards=%u chip_turn=%u chip_s=%.2f chip_cpu=%.2f chip_first=%.2f chip_used=%d chip_notes=%u/%u/%u", f.hr,
                   f.x, f.y, f.frames, f.backwards, f.turn, f.s, f.cpu, f.first, f.on_chip, f.primaries, f.curve, f.matrix);
            swprintf(out, MAX_PATH, L"%ls\\%d.soft10", argv[1], i - 2);
            printf(" soft10_hr=%08lX", video(argv[i], out, nullptr, true, 8).hr);
            swprintf(out, MAX_PATH, L"%ls\\%d.chip8", argv[1], i - 2);
            f = chip ? video(argv[i], out, chip, false, 8) : Film();
            printf(" chip8_hr=%08lX chip8_notes=%u/%u/%u", f.hr, f.primaries, f.curve, f.matrix);
            if (chip) chip->Release();
        }
        swprintf(out, MAX_PATH, L"%ls\\%d.preview", argv[1], i - 2);
        const HRESULT hr = preview(argv[i], out, &px, &py);
        printf(" preview_hr=%08lX preview=%ldx%ld\n", hr, px, py);
        fflush(stdout);
    }
    if (w) w->Release();
    MFShutdown();
    return 0;
}
