#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#ifndef WINVER
#define WINVER 0x0A00
#endif
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#include <windows.h>
#include <mfplay.h>
#include <propvarutil.h>
#include <wincodec.h>

#include <atomic>
#include <math.h>
#include <mutex>
#include <string>
#include <vector>

#include "audio_player.h"
#include "netease_api.h"

namespace radio {

namespace {

template <typename T>
class ComPtr {
public:
    ComPtr() = default;
    ~ComPtr() { reset(); }
    ComPtr(const ComPtr&) = delete;
    ComPtr& operator=(const ComPtr&) = delete;
    void reset() { if (p_) { p_->Release(); p_ = nullptr; } }
    T* get() const { return p_; }
    T* operator->() const { return p_; }
    explicit operator bool() const { return p_ != nullptr; }
    T** put() { reset(); return &p_; }
    void** put_void() { reset(); return reinterpret_cast<void**>(&p_); }
private:
    T* p_ = nullptr;
};

bool savePng(const std::wstring& out, int w, int h, const std::vector<uint8_t>& px) {
    ComPtr<IWICImagingFactory> wic;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, __uuidof(IWICImagingFactory), wic.put_void()))) return false;
    ComPtr<IWICStream> stream;
    if (FAILED(wic->CreateStream(stream.put())) || FAILED(stream->InitializeFromFilename(out.c_str(), GENERIC_WRITE))) return false;
    ComPtr<IWICBitmapEncoder> enc;
    if (FAILED(wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, enc.put())) || FAILED(enc->Initialize(stream.get(), WICBitmapEncoderNoCache))) return false;
    ComPtr<IWICBitmapFrameEncode> fe;
    if (FAILED(enc->CreateNewFrame(fe.put(), nullptr)) || FAILED(fe->Initialize(nullptr))) return false;
    WICPixelFormatGUID fmt = GUID_WICPixelFormat32bppBGRA;
    if (FAILED(fe->SetSize(static_cast<UINT>(w), static_cast<UINT>(h))) || FAILED(fe->SetPixelFormat(&fmt)) || fmt != GUID_WICPixelFormat32bppBGRA) return false;
    if (FAILED(fe->WritePixels(static_cast<UINT>(h), static_cast<UINT>(w * 4), static_cast<UINT>(px.size()), const_cast<uint8_t*>(px.data())))) return false;
    return SUCCEEDED(fe->Commit()) && SUCCEEDED(enc->Commit());
}

template <class Paint>
std::vector<uint8_t> renderShapeColor(int w, int h, float size, Paint paint) {
    std::vector<uint8_t> px(static_cast<size_t>(w) * h * 4);
    const float k = size / w;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            float a = 0, bSum = 0, gSum = 0, rSum = 0;
            for (int sy = 0; sy < 4; ++sy)
                for (int sx = 0; sx < 4; ++sx) {
                    const int c = paint((x + (sx + 0.5f) / 4.0f) * k, (y + (sy + 0.5f) / 4.0f) * k);
                    if (c == 1) { a += 1; bSum += 255; gSum += 255; rSum += 255; }
                    else if (c == 2) { a += 1; bSum += 65; gSum += 65; rSum += 236; }  // NetEase Red #EC4141
                }
            uint8_t* o = &px[(static_cast<size_t>(y) * w + x) * 4];
            if (a > 0) {
                o[0] = static_cast<uint8_t>(bSum / a + 0.5f);
                o[1] = static_cast<uint8_t>(gSum / a + 0.5f);
                o[2] = static_cast<uint8_t>(rSum / a + 0.5f);
                o[3] = static_cast<uint8_t>(255.0f * a / 16.0f + 0.5f);
            } else {
                o[0] = o[1] = o[2] = o[3] = 0;
            }
        }
    return px;
}

int buttonPaint(float u, float v, bool isPause) {
    const float dx = u - 16.0f, dy = v - 16.0f;
    if (dx * dx + dy * dy > 16.0f * 16.0f) return 0;
    if (isPause) {
        if (v >= 10.0f && v <= 22.0f && ((u >= 11.0f && u <= 14.5f) || (u >= 17.5f && u <= 21.0f))) return 1;
    } else {
        const float x0 = 12.5f, w = 10.0f, half = 6.5f, ady = fabsf(v - 16.0f);
        if (u >= x0 && ady <= half && u <= x0 + w * (1.0f - ady / half)) return 1;
    }
    return 2;
}

int nextPaint(float u, float v) {
    const float ady = fabsf(v - 7.0f);
    if (u >= 1.0f && ady <= 6.0f && u <= 1.0f + 9.0f * (1.0f - ady / 6.0f)) return 1;
    if (u >= 10.5f && u <= 13.0f && v >= 1.0f && v <= 13.0f) return 1;
    return 0;
}

void boxBlur(std::vector<float>& img, int w, int h, int r) {
    std::vector<float> tmp(img.size());
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            for (int c = 0; c < 3; ++c) {
                float sum = 0; int n = 0;
                for (int k = -r; k <= r; ++k) {
                    int xx = x + k < 0 ? 0 : (x + k >= w ? w - 1 : x + k);
                    sum += img[(static_cast<size_t>(y) * w + xx) * 3 + c];
                    ++n;
                }
                tmp[(static_cast<size_t>(y) * w + x) * 3 + c] = sum / n;
            }
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            for (int c = 0; c < 3; ++c) {
                float sum = 0; int n = 0;
                for (int k = -r; k <= r; ++k) {
                    int yy = y + k < 0 ? 0 : (y + k >= h ? h - 1 : y + k);
                    sum += tmp[(static_cast<size_t>(yy) * w + x) * 3 + c];
                    ++n;
                }
                img[(static_cast<size_t>(y) * w + x) * 3 + c] = sum / n;
            }
}

class PlayerCallback final : public IMFPMediaPlayerCallback {
public:
    explicit PlayerCallback(std::function<void(MFP_EVENT_HEADER*)> cb) : cb_(std::move(cb)) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IMFPMediaPlayerCallback)) {
            *ppv = static_cast<IMFPMediaPlayerCallback*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return static_cast<ULONG>(++refs_); }
    ULONG STDMETHODCALLTYPE Release() override {
        long r = --refs_;
        if (r == 0) delete this;
        return static_cast<ULONG>(r);
    }
    void STDMETHODCALLTYPE OnMediaPlayerEvent(MFP_EVENT_HEADER* pEventHeader) override {
        if (pEventHeader && cb_) cb_(pEventHeader);
    }
private:
    std::atomic<long> refs_{1};
    std::function<void(MFP_EVENT_HEADER*)> cb_;
};

}  // namespace

struct AudioPlayer::Impl {
    mutable std::recursive_mutex mu;
    IMFPMediaPlayer* player = nullptr;
    PlayerCallback* cb = nullptr;
    std::function<void()> onEnded;
    std::atomic<bool> playing{false};
    std::atomic<bool> paused{false};
    std::atomic<bool> wantPlayOnSet{false};
    std::atomic<int>  volumePct{70};
    std::atomic<int64_t> cachedDurMs{0};
    std::string icons[4];
    std::atomic<bool> iconsReady{false};
    bool comInited = false;
    DWORD comTid = 0;   // CoInitializeEx 发生在哪个线程。COM 单元是每线程的，
                        // 换线程调 CoUninitialize 会记错账，所以 shutdown 要核对。

    void onEvent(MFP_EVENT_HEADER* hdr) {
        if (!hdr) return;
        switch (hdr->eEventType) {
            case MFP_EVENT_TYPE_MEDIAITEM_SET: {
                std::lock_guard<std::recursive_mutex> lk(mu);
                if (player) {
                    player->SetVolume(static_cast<float>(volumePct.load()) / 100.0f);
                    PROPVARIANT var;
                    PropVariantInit(&var);
                    if (SUCCEEDED(player->GetDuration(MFP_POSITIONTYPE_100NS, &var))) {
                        if (var.vt == VT_I8) cachedDurMs.store(var.hVal.QuadPart / 10000);
                        else if (var.vt == VT_UI8) cachedDurMs.store(static_cast<int64_t>(var.uhVal.QuadPart / 10000));
                    }
                    PropVariantClear(&var);
                    if (wantPlayOnSet.load()) {
                        if (SUCCEEDED(player->Play())) {
                            playing.store(true);
                            paused.store(false);
                        }
                    } else {
                        playing.store(false);
                        paused.store(true);
                    }
                }
                break;
            }
            case MFP_EVENT_TYPE_PLAY:
                playing.store(true);
                paused.store(false);
                break;
            case MFP_EVENT_TYPE_PAUSE:
                playing.store(false);
                paused.store(true);
                break;
            case MFP_EVENT_TYPE_STOP:
                playing.store(false);
                paused.store(false);
                break;
            case MFP_EVENT_TYPE_PLAYBACK_ENDED:
                playing.store(false);
                paused.store(false);
                if (onEnded) onEnded();
                break;
            default:
                break;
        }
    }
};

AudioPlayer::AudioPlayer() : impl_(new Impl()) {}
AudioPlayer::~AudioPlayer() {
    shutdown();
    delete impl_;
}

void AudioPlayer::init(const std::wstring& cacheDir, std::function<void()> onTrackEnded) {
    std::lock_guard<std::recursive_mutex> lk(impl_->mu);
    HRESULT hrCom = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    impl_->comInited = SUCCEEDED(hrCom);
    impl_->comTid = impl_->comInited ? GetCurrentThreadId() : 0;
    impl_->onEnded = std::move(onTrackEnded);

    // Pre-generate 4 anti-aliased NetEase Red PNG icons
    if (!cacheDir.empty()) {
        const wchar_t* names[4] = {L"icon-play.png", L"icon-pause.png", L"icon-prev.png", L"icon-next.png"};
        for (int i = 0; i < 4; ++i) {
            std::vector<uint8_t> px;
            int w = 128;
            if (i == 0) px = renderShapeColor(w, w, 32.0f, [](float u, float v) { return buttonPaint(u, v, false); });
            else if (i == 1) px = renderShapeColor(w, w, 32.0f, [](float u, float v) { return buttonPaint(u, v, true); });
            else { w = 56; px = renderShapeColor(w, w, 14.0f, [i](float u, float v) { return nextPaint(i == 2 ? 14.0f - u : u, v); }); }
            std::wstring p = cacheDir + names[i];
            if (savePng(p, w, w, px)) impl_->icons[i] = utf8FromWide(p);
        }
        impl_->iconsReady.store(true, std::memory_order_release);
    }

    impl_->cb = new PlayerCallback([this](MFP_EVENT_HEADER* h) { impl_->onEvent(h); });
    // CRITICAL: MFP_OPTION_FREE_THREADED_CALLBACK allows OnMediaPlayerEvent to fire on worker threads without a message pump!
    HRESULT hr = MFPCreateMediaPlayer(nullptr, FALSE, MFP_OPTION_FREE_THREADED_CALLBACK, impl_->cb, nullptr, &impl_->player);
    if (FAILED(hr)) {
        impl_->player = nullptr;
    } else if (impl_->player) {
        impl_->player->SetVolume(static_cast<float>(impl_->volumePct.load()) / 100.0f);
    }
}

void AudioPlayer::shutdown() {
    std::lock_guard<std::recursive_mutex> lk(impl_->mu);
    impl_->onEnded = nullptr;
    if (impl_->player) {
        impl_->player->Shutdown();
        impl_->player->Release();
        impl_->player = nullptr;
    }
    if (impl_->cb) {
        impl_->cb->Release();
        impl_->cb = nullptr;
    }
    impl_->playing.store(false);
    impl_->paused.store(false);
    if (impl_->comInited) {
        // 只有当初做初始化的那个线程才有资格反初始化；换线程调用只会把
        // 别人的计数减掉，留下一个永远不会释放的单元。
        if (impl_->comTid == GetCurrentThreadId()) CoUninitialize();
        impl_->comInited = false;
        impl_->comTid = 0;
    }
}

bool AudioPlayer::loadAndPlay(const std::wstring& filePath, bool startPlaying, int volumePct) {
    std::lock_guard<std::recursive_mutex> lk(impl_->mu);
    if (!impl_->player) return false;
    impl_->volumePct.store(volumePct < 0 ? 0 : (volumePct > 100 ? 100 : volumePct));
    impl_->wantPlayOnSet.store(startPlaying);
    impl_->cachedDurMs.store(0);
    impl_->playing.store(false);
    impl_->paused.store(false);

    IMFPMediaItem* item = nullptr;
    HRESULT hr = impl_->player->CreateMediaItemFromURL(filePath.c_str(), TRUE, 0, &item);
    if (FAILED(hr) || !item) return false;
    hr = impl_->player->SetMediaItem(item);
    item->Release();
    if (FAILED(hr)) return false;

    impl_->player->SetVolume(static_cast<float>(impl_->volumePct.load()) / 100.0f);
    return true;
}

void AudioPlayer::play() {
    std::lock_guard<std::recursive_mutex> lk(impl_->mu);
    impl_->wantPlayOnSet.store(true);
    if (impl_->player && SUCCEEDED(impl_->player->Play())) {
        impl_->playing.store(true);
        impl_->paused.store(false);
    }
}

void AudioPlayer::pause() {
    std::lock_guard<std::recursive_mutex> lk(impl_->mu);
    impl_->wantPlayOnSet.store(false);
    if (impl_->player && SUCCEEDED(impl_->player->Pause())) {
        impl_->playing.store(false);
        impl_->paused.store(true);
    }
}

void AudioPlayer::stop() {
    std::lock_guard<std::recursive_mutex> lk(impl_->mu);
    impl_->wantPlayOnSet.store(false);
    if (impl_->player) impl_->player->Stop();
    impl_->playing.store(false);
    impl_->paused.store(false);
}

void AudioPlayer::setVolume(int pct) {
    pct = pct < 0 ? 0 : (pct > 100 ? 100 : pct);
    impl_->volumePct.store(pct);
    std::lock_guard<std::recursive_mutex> lk(impl_->mu);
    if (impl_->player) impl_->player->SetVolume(static_cast<float>(pct) / 100.0f);
}

bool AudioPlayer::isPlaying() const { return impl_->playing.load(); }
bool AudioPlayer::isPaused() const  { return impl_->paused.load(); }

int64_t AudioPlayer::getPositionMs() const {
    std::lock_guard<std::recursive_mutex> lk(impl_->mu);
    if (!impl_->player) return 0;
    PROPVARIANT var;
    PropVariantInit(&var);
    int64_t ms = 0;
    if (SUCCEEDED(impl_->player->GetPosition(MFP_POSITIONTYPE_100NS, &var))) {
        if (var.vt == VT_I8) ms = var.hVal.QuadPart / 10000;
        else if (var.vt == VT_UI8) ms = static_cast<int64_t>(var.uhVal.QuadPart / 10000);
    }
    PropVariantClear(&var);
    return ms;
}

int64_t AudioPlayer::getDurationMs() const {
    int64_t d = impl_->cachedDurMs.load();
    if (d > 0) return d;
    std::lock_guard<std::recursive_mutex> lk(impl_->mu);
    if (!impl_->player) return 0;
    PROPVARIANT var;
    PropVariantInit(&var);
    if (SUCCEEDED(impl_->player->GetDuration(MFP_POSITIONTYPE_100NS, &var))) {
        if (var.vt == VT_I8) d = var.hVal.QuadPart / 10000;
        else if (var.vt == VT_UI8) d = static_cast<int64_t>(var.uhVal.QuadPart / 10000);
        if (d > 0) impl_->cachedDurMs.store(d);
    }
    PropVariantClear(&var);
    return d;
}

bool AudioPlayer::buildCoverAndBg(const std::wstring& rawImagePath, const std::wstring& outCoverPng, const std::wstring& outBgPng) {
    HRESULT hrCom = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    bool didCom = SUCCEEDED(hrCom);
    bool ok = false;
    {
        ComPtr<IWICImagingFactory> wic;
        if (SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, __uuidof(IWICImagingFactory), wic.put_void()))) {
            ComPtr<IWICBitmapDecoder> dec;
            if (SUCCEEDED(wic->CreateDecoderFromFilename(rawImagePath.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, dec.put())) && dec) {
                ComPtr<IWICBitmapFrameDecode> frame;
                UINT fw = 0, fh = 0;
                if (SUCCEEDED(dec->GetFrame(0, frame.put())) && frame && SUCCEEDED(frame->GetSize(&fw, &fh)) && fw && fh) {
                    // 1. Rounded square cover 176x176
                    constexpr int S = 176;
                    const UINT sw = fw <= fh ? S : static_cast<UINT>(static_cast<double>(fw) * S / fh + 0.5);
                    const UINT sh = fw <= fh ? static_cast<UINT>(static_cast<double>(fh) * S / fw + 0.5) : S;
                    ComPtr<IWICBitmapScaler> sc;
                    ComPtr<IWICFormatConverter> conv;
                    if (SUCCEEDED(wic->CreateBitmapScaler(sc.put())) &&
                        SUCCEEDED(sc->Initialize(frame.get(), sw, sh, WICBitmapInterpolationModeFant)) &&
                        SUCCEEDED(wic->CreateFormatConverter(conv.put())) &&
                        SUCCEEDED(conv->Initialize(sc.get(), GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom))) {
                        std::vector<uint8_t> coverPx(S * S * 4);
                        WICRect rc{static_cast<INT>(sw - S) / 2, static_cast<INT>(sh - S) / 2, S, S};
                        if (SUCCEEDED(conv->CopyPixels(&rc, S * 4, static_cast<UINT>(coverPx.size()), coverPx.data()))) {
                            const float cr = 8.0f;
                            for (int y = 0; y < S; ++y)
                                for (int x = 0; x < S; ++x) {
                                    float cx = x + 0.5f < cr ? cr : (x + 0.5f > S - cr ? S - cr : x + 0.5f);
                                    float cy = y + 0.5f < cr ? cr : (y + 0.5f > S - cr ? S - cr : y + 0.5f);
                                    float d = sqrtf((x + 0.5f - cx) * (x + 0.5f - cx) + (y + 0.5f - cy) * (y + 0.5f - cy));
                                    float a = cr + 0.5f - d;
                                    a = a < 0 ? 0 : (a > 1 ? 1 : a);
                                    coverPx[(static_cast<size_t>(y) * S + x) * 4 + 3] = static_cast<uint8_t>(a * 255.0f + 0.5f);
                                }
                            ok = savePng(outCoverPng, S, S, coverPx);
                        }
                    }

                    // 2. Blurred glass background 190x56
                    if (ok) {
                        constexpr int kBgW = 190, kBgH = 56;
                        ComPtr<IWICBitmapScaler> scBg;
                        ComPtr<IWICFormatConverter> convBg;
                        if (SUCCEEDED(wic->CreateBitmapScaler(scBg.put())) &&
                            SUCCEEDED(scBg->Initialize(frame.get(), kBgW, kBgW, WICBitmapInterpolationModeFant)) &&
                            SUCCEEDED(wic->CreateFormatConverter(convBg.put())) &&
                            SUCCEEDED(convBg->Initialize(scBg.get(), GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom))) {
                            std::vector<uint8_t> srcBg(kBgW * kBgW * 4);
                            if (SUCCEEDED(convBg->CopyPixels(nullptr, kBgW * 4, static_cast<UINT>(srcBg.size()), srcBg.data()))) {
                                std::vector<float> img(kBgW * kBgH * 3);
                                int top = (kBgW - kBgH) / 2;
                                for (int y = 0; y < kBgH; ++y)
                                    for (int x = 0; x < kBgW; ++x)
                                        for (int c = 0; c < 3; ++c)
                                            img[(static_cast<size_t>(y) * kBgW + x) * 3 + c] = srcBg[(static_cast<size_t>(top + y) * kBgW + x) * 4 + c];
                                for (int pass = 0; pass < 3; ++pass) boxBlur(img, kBgW, kBgH, 7);
                                double lum = 0;
                                for (size_t i = 0; i < img.size(); i += 3) lum += 0.114 * img[i] + 0.587 * img[i + 1] + 0.299 * img[i + 2];
                                lum /= (img.size() / 3);
                                float k = lum > 1.0 ? static_cast<float>(62.0 / lum) : 1.0f;
                                if (k > 0.55f) k = 0.55f;
                                std::vector<uint8_t> bgPx(kBgW * kBgH * 4);
                                const float br = 4.0f;
                                for (int y = 0; y < kBgH; ++y)
                                    for (int x = 0; x < kBgW; ++x) {
                                        const float* p = &img[(static_cast<size_t>(y) * kBgW + x) * 3];
                                        float g = 0.114f * p[0] + 0.587f * p[1] + 0.299f * p[2];
                                        for (int c = 0; c < 3; ++c) {
                                            float v = (g + (p[c] - g) * 1.25f) * k;
                                            bgPx[(static_cast<size_t>(y) * kBgW + x) * 4 + c] = static_cast<uint8_t>(v < 0 ? 0 : (v > 255 ? 255 : v));
                                        }
                                        float cx = x + 0.5f < br ? br : (x + 0.5f > kBgW - br ? kBgW - br : x + 0.5f);
                                        float cy = y + 0.5f < br ? br : (y + 0.5f > kBgH - br ? kBgH - br : y + 0.5f);
                                        float d = sqrtf((x + 0.5f - cx) * (x + 0.5f - cx) + (y + 0.5f - cy) * (y + 0.5f - cy));
                                        float a = br + 0.5f - d;
                                        a = a < 0 ? 0 : (a > 1 ? 1 : a);
                                        bgPx[(static_cast<size_t>(y) * kBgW + x) * 4 + 3] = static_cast<uint8_t>(a * 255.0f + 0.5f);
                                    }
                                savePng(outBgPng, kBgW, kBgH, bgPx);
                            }
                        }
                    }
                }
            }
        }
    }
    if (didCom) CoUninitialize();
    return ok;
}

const char* AudioPlayer::iconPath(int idx) const {
    if (idx < 0 || idx > 3 || !impl_->iconsReady.load(std::memory_order_acquire)) return "";
    return impl_->icons[idx].c_str();
}

}  // namespace radio
