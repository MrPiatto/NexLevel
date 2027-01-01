#pragma once
// Writes an MP4 (H.264) with the encoder that comes with Windows (Media Foundation), on its own thread.
// Nothing to install. On other systems, and on Windows editions without the media parts, open() says no.
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace nexlevel::mod {

// RGBA rows from the bottom up (as OpenGL gives them) to NV12 (BT.709, top row first). w and h are even.
void rgbaToNv12(const std::uint8_t* rgba, int w, int h, std::uint8_t* out);

class VideoWriter {
public:
    ~VideoWriter() { cancel(); }
    static bool available();
    bool open(const std::filesystem::path& file, int w, int h, int fps, int bitrate);
    bool full();                                  // too many frames waiting: try again later
    void add(std::vector<std::uint8_t>&& rgba);   // one frame, w * h * 4 bytes, bottom row first
    void finish();                                // no more frames; then done() becomes true
    bool done();
    std::string error();                          // empty: fine so far
    void cancel();                                // stops and deletes the file

private:
    void work();
    void fail(const std::string& what);
    std::filesystem::path m_file;
    int m_w = 0, m_h = 0, m_fps = 30, m_bitrate = 0;
    std::thread m_thread;
    std::mutex m_mutex;
    std::condition_variable m_wake;
    std::deque<std::vector<std::uint8_t>> m_queue;
    bool m_closing = false, m_stop = false, m_done = false;
    std::string m_error;
};

} // namespace nexlevel::mod
