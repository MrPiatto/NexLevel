// Windows: Media Foundation (IMFSinkWriter), loaded when needed: a Windows without it still starts the mod.
#include "video_writer.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <system_error>
#include <type_traits>
#include <utility>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <initguid.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mferror.h>
#endif

namespace nexlevel::mod {

void rgbaToNv12(const std::uint8_t* rgba, int w, int h, std::uint8_t* out) {
    std::uint8_t* uv = out + static_cast<std::size_t>(w) * h;
    const std::size_t row = static_cast<std::size_t>(w) * 4;
    for (int y = 0; y < h; ++y) {
        const std::uint8_t* p = rgba + static_cast<std::size_t>(h - 1 - y) * row;
        std::uint8_t* o = out + static_cast<std::size_t>(y) * w;
        for (int x = 0; x < w; ++x, p += 4) o[x] = static_cast<std::uint8_t>((47 * p[0] + 157 * p[1] + 16 * p[2] + 4224) >> 8);
    }
    for (int y = 0; y + 1 < h; y += 2) {
        const std::uint8_t* a = rgba + static_cast<std::size_t>(h - 1 - y) * row;
        const std::uint8_t* b = a - row;
        std::uint8_t* o = uv + static_cast<std::size_t>(y / 2) * w;
        for (int x = 0; x + 1 < w; x += 2, a += 8, b += 8) {
            const int r = (a[0] + a[4] + b[0] + b[4]) >> 2, g = (a[1] + a[5] + b[1] + b[5]) >> 2, bl = (a[2] + a[6] + b[2] + b[6]) >> 2;
            o[x] = static_cast<std::uint8_t>(std::clamp(((-26 * r - 86 * g + 112 * bl + 128) >> 8) + 128, 0, 255));
            o[x + 1] = static_cast<std::uint8_t>(std::clamp(((112 * r - 102 * g - 10 * bl + 128) >> 8) + 128, 0, 255));
        }
    }
}

bool VideoWriter::open(const std::filesystem::path& file, int w, int h, int fps, int bitrate) {
    if (!available() || m_thread.joinable()) return false;
    m_file = file;
    m_w = w;
    m_h = h;
    m_fps = fps;
    m_bitrate = bitrate;
    m_closing = m_stop = m_done = false;
    m_error.clear();
    m_thread = std::thread([this] { work(); });
    return true;
}
bool VideoWriter::full() {
    std::lock_guard lock(m_mutex);
    return m_queue.size() >= 6;
}
void VideoWriter::add(std::vector<std::uint8_t>&& rgba) {
    {
        std::lock_guard lock(m_mutex);
        m_queue.push_back(std::move(rgba));
    }
    m_wake.notify_one();
}
void VideoWriter::finish() {
    {
        std::lock_guard lock(m_mutex);
        m_closing = true;
    }
    m_wake.notify_one();
}
bool VideoWriter::done() {
    std::lock_guard lock(m_mutex);
    return m_done;
}
std::string VideoWriter::error() {
    std::lock_guard lock(m_mutex);
    return m_error;
}
void VideoWriter::fail(const std::string& what) {
    std::lock_guard lock(m_mutex);
    if (m_error.empty()) m_error = what;
}
void VideoWriter::cancel() {
    if (!m_thread.joinable()) return;
    bool whole = false;
    {
        std::lock_guard lock(m_mutex);
        whole = m_done && m_error.empty();
        m_stop = true;
    }
    m_wake.notify_one();
    m_thread.join();
    if (!whole) {
        std::error_code ec;
        std::filesystem::remove(m_file, ec);
    }
}

#ifdef _WIN32

namespace {

struct Mf {
    HMODULE plat = nullptr, rw = nullptr;
    decltype(&::MFStartup) startup = nullptr;
    decltype(&::MFShutdown) shutdown = nullptr;
    decltype(&::MFCreateAttributes) attributes = nullptr;
    decltype(&::MFCreateMediaType) mediaType = nullptr;
    decltype(&::MFCreateMemoryBuffer) buffer = nullptr;
    decltype(&::MFCreateSample) sample = nullptr;
    decltype(&::MFCreateSinkWriterFromURL) writer = nullptr;
    bool ok = false;
};
Mf const& mf() {
    static const Mf loaded = [] {
        Mf m;
        m.plat = LoadLibraryExW(L"mfplat.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        m.rw = LoadLibraryExW(L"mfreadwrite.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!m.plat || !m.rw) return m;
        auto get = [](HMODULE lib, const char* name, auto& fn) {
            fn = reinterpret_cast<std::remove_reference_t<decltype(fn)>>(reinterpret_cast<void*>(GetProcAddress(lib, name)));
            return fn != nullptr;
        };
        m.ok = get(m.plat, "MFStartup", m.startup) && get(m.plat, "MFShutdown", m.shutdown) && get(m.plat, "MFCreateAttributes", m.attributes) &&
               get(m.plat, "MFCreateMediaType", m.mediaType) && get(m.plat, "MFCreateMemoryBuffer", m.buffer) && get(m.plat, "MFCreateSample", m.sample) &&
               get(m.rw, "MFCreateSinkWriterFromURL", m.writer);
        return m;
    }();
    return loaded;
}
template <class T>
struct Com {
    T* p = nullptr;
    Com() = default;
    Com(Com const&) = delete;
    Com& operator=(Com const&) = delete;
    ~Com() { reset(); }
    void reset() {
        if (p) p->Release();
        p = nullptr;
    }
    T* operator->() const { return p; }
};

} // namespace

bool VideoWriter::available() { return mf().ok; }

void VideoWriter::work() {
    auto const& api = mf();
    HRESULT hr = S_OK;
    const char* step = "";
    auto ok = [&](const char* name, HRESULT result) {
        hr = result;
        step = name;
        return SUCCEEDED(result);
    };
    auto report = [&] {
        char text[96];
        std::snprintf(text, sizeof text, "%s: 0x%08lX", step, static_cast<unsigned long>(hr));
        fail(text);
    };
    using CoInit = HRESULT(WINAPI*)(LPVOID, DWORD);
    using CoUninit = void(WINAPI*)();
    HMODULE ole = LoadLibraryExW(L"ole32.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    auto coInit = ole ? reinterpret_cast<CoInit>(reinterpret_cast<void*>(GetProcAddress(ole, "CoInitializeEx"))) : nullptr;
    auto coUninit = ole ? reinterpret_cast<CoUninit>(reinterpret_cast<void*>(GetProcAddress(ole, "CoUninitialize"))) : nullptr;
    const bool com = coInit && SUCCEEDED(coInit(nullptr, 0 /* COINIT_MULTITHREADED */));
    bool started = ok("start", api.startup(MF_VERSION, MFSTARTUP_FULL));
    if (started) {
        Com<IMFAttributes> options;
        Com<IMFSinkWriter> writer;
        Com<IMFMediaType> out, in;
        DWORD stream = 0;
        auto describe = [&](IMFMediaType* t, GUID const& format) {
            return ok("type", t->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video)) && ok("type", t->SetGUID(MF_MT_SUBTYPE, format)) &&
                   ok("type", t->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive)) &&
                   ok("size", MFSetAttributeSize(t, MF_MT_FRAME_SIZE, static_cast<UINT32>(m_w), static_cast<UINT32>(m_h))) &&
                   ok("rate", MFSetAttributeRatio(t, MF_MT_FRAME_RATE, static_cast<UINT32>(m_fps), 1)) &&
                   ok("ratio", MFSetAttributeRatio(t, MF_MT_PIXEL_ASPECT_RATIO, 1, 1)) &&
                   ok("colour", t->SetUINT32(MF_MT_YUV_MATRIX, MFVideoTransferMatrix_BT709)) &&
                   ok("colour", t->SetUINT32(MF_MT_VIDEO_PRIMARIES, MFVideoPrimaries_BT709)) &&
                   ok("colour", t->SetUINT32(MF_MT_TRANSFER_FUNCTION, MFVideoTransFunc_709)) &&
                   ok("colour", t->SetUINT32(MF_MT_VIDEO_NOMINAL_RANGE, MFNominalRange_16_235));
        };
        bool ready = ok("options", api.attributes(&options.p, 1)) && ok("options", options->SetUINT32(MF_SINK_WRITER_DISABLE_THROTTLING, TRUE)) &&
                     ok("file", api.writer(m_file.wstring().c_str(), nullptr, options.p, &writer.p)) && ok("type", api.mediaType(&out.p)) &&
                     describe(out.p, MFVideoFormat_H264) && ok("bitrate", out->SetUINT32(MF_MT_AVG_BITRATE, static_cast<UINT32>(m_bitrate))) &&
                     ok("profile", out->SetUINT32(MF_MT_MPEG2_PROFILE, 100 /* High */)) && ok("stream", writer->AddStream(out.p, &stream)) &&
                     ok("type", api.mediaType(&in.p)) && describe(in.p, MFVideoFormat_NV12) &&
                     ok("stride", in->SetUINT32(MF_MT_DEFAULT_STRIDE, static_cast<UINT32>(m_w))) &&
                     ok("encoder", writer->SetInputMediaType(stream, in.p, nullptr)) && ok("begin", writer->BeginWriting());
        const DWORD bytes = static_cast<DWORD>(m_w) * static_cast<DWORD>(m_h) * 3 / 2;
        LONGLONG frame = 0;
        while (ready) {
            std::vector<std::uint8_t> rgba;
            {
                std::unique_lock lock(m_mutex);
                m_wake.wait(lock, [this] { return m_stop || m_closing || !m_queue.empty(); });
                if (m_stop || m_queue.empty()) break;  // cancelled, or the last one is written
                rgba = std::move(m_queue.front());
                m_queue.pop_front();
            }
            if (rgba.size() != static_cast<std::size_t>(m_w) * m_h * 4) continue;
            Com<IMFMediaBuffer> buffer;
            Com<IMFSample> sample;
            BYTE* data = nullptr;
            ready = ok("buffer", api.buffer(bytes, &buffer.p)) && ok("buffer", buffer->Lock(&data, nullptr, nullptr));
            if (!ready) break;
            rgbaToNv12(rgba.data(), m_w, m_h, data);
            buffer->Unlock();
            const LONGLONG from = frame * 10000000 / m_fps, to = (frame + 1) * 10000000 / m_fps;
            ready = ok("buffer", buffer->SetCurrentLength(bytes)) && ok("frame", api.sample(&sample.p)) && ok("frame", sample->AddBuffer(buffer.p)) &&
                    ok("frame", sample->SetSampleTime(from)) && ok("frame", sample->SetSampleDuration(to - from)) &&
                    ok("frame", writer->WriteSample(stream, sample.p));
            ++frame;
        }
        bool stop = false;
        {
            std::lock_guard lock(m_mutex);
            stop = m_stop;
        }
        if (ready && !stop) ready = ok("end", writer->Finalize());
        if (!ready) report();
        in.reset();
        out.reset();
        writer.reset();
        options.reset();
        api.shutdown();
    } else {
        report();
    }
    if (com && coUninit) coUninit();
    std::lock_guard lock(m_mutex);
    m_done = true;
    m_queue.clear();
}

#else

bool VideoWriter::available() { return false; }
void VideoWriter::work() {}

#endif

} // namespace nexlevel::mod
