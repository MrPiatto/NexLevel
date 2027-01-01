// NexLevel Installer (Windows): finds Geometry Dash, checks Geode, downloads the newest NexLevel from our GitHub
// releases over HTTPS and puts it in Geode's mods folder. One small program: no admin rights, nothing else is
// installed or changed, nothing is sent anywhere.
// Win32 + GDI+ (drawing) + WinHTTP (download).
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <commdlg.h>
#include <dwmapi.h>
#include <objidl.h>
#include <shellapi.h>
#include <tlhelp32.h>
#include <winhttp.h>
#include <algorithm>
namespace Gdiplus {
using std::max;
using std::min;
}
#include <gdiplus.h>

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <tuple>
#include <iterator>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace fs = std::filesystem;
namespace gp = Gdiplus;

namespace {

constexpr wchar_t kHost[] = L"github.com";
constexpr wchar_t kPath[] = L"/MrPiatto/NexLevel/releases/latest/download/forg3studios.nexlevel-2.2091.geode";
constexpr wchar_t kFile[] = L"forg3studios.nexlevel.geode";
constexpr wchar_t kGeodePage[] = L"https://geode-sdk.org/install";
constexpr int kW = 620, kH = 430;  // at 100%
constexpr UINT WM_STEP = WM_APP + 1;

enum class Step { Ready, Working, Done, Failed };
struct App {
    HWND window = nullptr;
    fs::path game;
    bool geode = false, running = false, had = false;
    Step step = Step::Ready;
    std::atomic<int> percent{0};
    std::wstring error;
    std::mutex lock;  // error, written by the download
    int hover = 0, pressed = 0;
    std::unique_ptr<gp::Bitmap> logo;
    std::thread work;
} app;

// ---------------------------------------------------------------- Geometry Dash and Geode

std::wstring registry(HKEY root, const wchar_t* key, const wchar_t* name) {
    wchar_t value[1024];
    DWORD size = sizeof value;
    return RegGetValueW(root, key, name, RRF_RT_REG_SZ, nullptr, value, &size) == ERROR_SUCCESS ? value : L"";
}
bool isGame(fs::path const& dir) {
    std::error_code ec;
    return !dir.empty() && fs::is_regular_file(dir / L"GeometryDash.exe", ec);
}
std::wstring wide(std::string const& s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring out(static_cast<std::size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n);
    return out;
}
// Every Steam library ("path" lines of libraryfolders.vdf).
fs::path findGame() {
    std::vector<fs::path> libraries;
    for (auto const& steam : {registry(HKEY_CURRENT_USER, L"Software\\Valve\\Steam", L"SteamPath"), registry(HKEY_LOCAL_MACHINE, L"SOFTWARE\\WOW6432Node\\Valve\\Steam", L"InstallPath")}) {
        if (steam.empty()) continue;
        libraries.emplace_back(steam);
        std::ifstream in(fs::path(steam) / L"steamapps" / L"libraryfolders.vdf", std::ios::binary);
        const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        for (std::size_t at = text.find("\"path\""); at != std::string::npos; at = text.find("\"path\"", at + 6)) {
            const auto open = text.find('"', at + 6), close = open == std::string::npos ? open : text.find('"', open + 1);
            if (close == std::string::npos) break;
            std::string path;
            for (std::size_t i = open + 1; i < close; ++i) {
                if (text[i] == '\\' && i + 1 < close && text[i + 1] == '\\') ++i;
                path += text[i];
            }
            libraries.emplace_back(wide(path));
        }
    }
    for (auto const& l : libraries) {
        const auto dir = l / L"steamapps" / L"common" / L"Geometry Dash";
        if (isGame(dir)) return fs::path(dir).make_preferred();
    }
    return {};
}
bool gameRunning() {
    HANDLE all = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (all == INVALID_HANDLE_VALUE) return false;
    PROCESSENTRY32W e{};
    e.dwSize = sizeof e;
    bool found = false;
    for (BOOL ok = Process32FirstW(all, &e); ok && !found; ok = Process32NextW(all, &e)) found = _wcsicmp(e.szExeFile, L"GeometryDash.exe") == 0;
    CloseHandle(all);
    return found;
}
fs::path modFile() { return app.game / L"geode" / L"mods" / kFile; }
void look() {
    std::error_code ec;
    if (app.game.empty()) app.game = findGame();
    app.geode = !app.game.empty() && fs::is_regular_file(app.game / L"Geode.dll", ec);
    app.running = gameRunning();
    app.had = !app.game.empty() && fs::is_regular_file(modFile(), ec);
}

// ---------------------------------------------------------------- download

struct Handle {
    HINTERNET h = nullptr;
    ~Handle() { if (h) WinHttpCloseHandle(h); }
};
// Downloads into memory, checks it is a Geode package, then writes it next to the mod and swaps them.
std::wstring install(fs::path const& target) {
    const std::wstring offline = L"Couldn't download NexLevel. Check your connection and try again.";
    Handle session{WinHttpOpen(L"NexLevel-Installer/1", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, nullptr, nullptr, 0)};
    if (!session.h) return offline;
    WinHttpSetTimeouts(session.h, 15000, 15000, 30000, 30000);
    Handle connection{WinHttpConnect(session.h, kHost, INTERNET_DEFAULT_HTTPS_PORT, 0)};
    Handle request{connection.h ? WinHttpOpenRequest(connection.h, L"GET", kPath, nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE) : nullptr};
    if (!request.h || !WinHttpSendRequest(request.h, WINHTTP_NO_ADDITIONAL_HEADERS, 0, nullptr, 0, 0, 0) || !WinHttpReceiveResponse(request.h, nullptr)) return offline;
    DWORD status = 0, size = sizeof status;
    WinHttpQueryHeaders(request.h, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr, &status, &size, nullptr);
    if (status != 200) return L"GitHub answered with an error (" + std::to_wstring(status) + L"). Try again in a few minutes.";
    DWORD total = 0;
    size = sizeof total;
    WinHttpQueryHeaders(request.h, WINHTTP_QUERY_CONTENT_LENGTH | WINHTTP_QUERY_FLAG_NUMBER, nullptr, &total, &size, nullptr);
    std::vector<char> data;
    for (;;) {
        char part[65536];
        DWORD got = 0;
        if (!WinHttpReadData(request.h, part, sizeof part, &got)) return offline;
        if (got == 0) break;
        data.insert(data.end(), part, part + got);
        if (data.size() > 200u * 1024 * 1024) return offline;
        if (total > 0) app.percent = static_cast<int>(std::min<std::uint64_t>(99, data.size() * 100ull / total));
        PostMessageW(app.window, WM_STEP, 0, 0);
    }
    // a .geode is a ZIP: "PK\3\4"
    if ((total > 0 && data.size() != total) || data.size() < 100 * 1024 || data[0] != 'P' || data[1] != 'K' || data[2] != 3 || data[3] != 4) return offline;
    std::error_code ec;
    fs::create_directories(target.parent_path(), ec);
    auto part = target;
    part += L".new";
    {
        std::ofstream out(part, std::ios::binary | std::ios::trunc);
        out.write(data.data(), static_cast<std::streamsize>(data.size()));
        out.flush();
        if (!out) {
            out.close();
            fs::remove(part, ec);
            return L"Couldn't write in the Geometry Dash folder.";
        }
    }
    if (!MoveFileExW(part.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        fs::remove(part, ec);
        return L"Couldn't replace the old file. Close Geometry Dash and try again.";
    }
    return {};
}

// ---------------------------------------------------------------- drawing (units: pixels at 100%)

gp::Color rgb(int r, int g, int b, int a = 255) { return gp::Color(static_cast<BYTE>(a), static_cast<BYTE>(r), static_cast<BYTE>(g), static_cast<BYTE>(b)); }
const gp::Color kText = rgb(235, 238, 255), kMuted = rgb(150, 156, 190);

void rounded(gp::GraphicsPath& p, gp::RectF r, float radius) {
    const float d = radius * 2.f;
    p.AddArc(r.X, r.Y, d, d, 180.f, 90.f);
    p.AddArc(r.GetRight() - d, r.Y, d, d, 270.f, 90.f);
    p.AddArc(r.GetRight() - d, r.GetBottom() - d, d, d, 0.f, 90.f);
    p.AddArc(r.X, r.GetBottom() - d, d, d, 90.f, 90.f);
    p.CloseFigure();
}
void text(gp::Graphics& g, std::wstring const& s, float size, gp::RectF box, gp::Color c, bool bold, gp::StringAlignment align = gp::StringAlignmentNear) {
    gp::FontFamily family(L"Segoe UI");
    gp::Font font(family.IsAvailable() ? &family : gp::FontFamily::GenericSansSerif(), size, bold ? gp::FontStyleBold : gp::FontStyleRegular, gp::UnitPixel);
    gp::SolidBrush brush(c);
    gp::StringFormat format;
    format.SetAlignment(align);
    format.SetLineAlignment(gp::StringAlignmentCenter);
    format.SetFormatFlags(gp::StringFormatFlagsNoWrap);
    format.SetTrimming(gp::StringTrimmingEllipsisPath);
    g.DrawString(s.c_str(), -1, &font, box, &format, &brush);
}
struct Button {
    int id;
    gp::RectF box;
    std::wstring label;
    bool primary;
};
enum { kMain = 1, kPick, kClose };
std::vector<Button> buttons() {
    std::vector<Button> out;
    std::wstring label;
    switch (app.step) {
        case Step::Ready:
            label = app.game.empty() ? L"Choose GeometryDash.exe" : !app.geode ? L"Get Geode" : app.running ? L"Close Geometry Dash first" : app.had ? L"Update NexLevel" : L"Install NexLevel";
            break;
        case Step::Done: label = L"Play Geometry Dash"; break;
        case Step::Failed: label = L"Try again"; break;
        case Step::Working: break;
    }
    if (!label.empty()) out.push_back({kMain, {160, 336, 300, 50}, label, !(app.step == Step::Ready && app.running && app.geode)});
    if (!app.game.empty() && app.step == Step::Ready) out.push_back({kPick, {474, 182, 92, 24}, L"Change", false});
    return out;
}
void draw(gp::Graphics& g) {
    g.SetSmoothingMode(gp::SmoothingModeAntiAlias);
    g.SetInterpolationMode(gp::InterpolationModeHighQualityBicubic);
    g.SetPixelOffsetMode(gp::PixelOffsetModeHalf);
    g.SetTextRenderingHint(gp::TextRenderingHintAntiAlias);
    gp::LinearGradientBrush back(gp::RectF(0, 0, kW, kH), rgb(24, 20, 58), rgb(12, 13, 30), gp::LinearGradientModeVertical);
    g.FillRectangle(&back, 0, 0, kW, kH);
    if (app.logo) {
        const float w = 340.f, h = w * static_cast<float>(app.logo->GetHeight()) / static_cast<float>(app.logo->GetWidth());
        g.DrawImage(app.logo.get(), gp::RectF((kW - w) / 2.f, 84.f - h / 2.f, w, h));
    }
    gp::GraphicsPath card;
    rounded(card, {40, 164, 540, 148}, 14);
    gp::SolidBrush fill(rgb(30, 34, 66));
    gp::Pen edge(rgb(165, 95, 255, 110), 1.2f);
    g.FillPath(&fill, &card);
    g.DrawPath(&edge, &card);
    const auto row = [&](int i, bool good, std::wstring const& what, std::wstring const& note) {
        const float y = 184.f + static_cast<float>(i) * 42.f;
        gp::SolidBrush dot(good ? rgb(61, 217, 208) : rgb(255, 200, 80));
        g.FillEllipse(&dot, 60.f, y + 2.f, 20.f, 20.f);
        gp::Pen mark(rgb(16, 18, 38), 2.6f);
        mark.SetStartCap(gp::LineCapRound);
        mark.SetEndCap(gp::LineCapRound);
        if (good) {
            const gp::PointF tick[] = {{65.f, y + 12.5f}, {68.8f, y + 16.2f}, {75.2f, y + 8.4f}};
            g.DrawLines(&mark, tick, 3);
        } else {
            g.DrawLine(&mark, 70.f, y + 7.f, 70.f, y + 12.5f);
            g.DrawLine(&mark, 70.f, y + 16.8f, 70.f, y + 17.f);
        }
        text(g, what, 17.f, {92, y - 4.f, 370, 18}, kText, true);
        text(g, note, 12.5f, {92, y + 13.f, i == 0 ? 370.f : 480.f, 16}, kMuted, false);
    };
    row(0, !app.game.empty(), app.game.empty() ? L"Geometry Dash not found" : L"Geometry Dash found", app.game.empty() ? L"Choose the file GeometryDash.exe yourself" : app.game.wstring());
    row(1, app.geode, app.geode ? L"Geode is installed" : L"Geode is missing", app.geode ? L"The mod loader NexLevel needs" : L"A free mod loader that NexLevel needs. Install it, then come back");
    std::wstring third = app.had ? L"NexLevel is here already" : L"NexLevel is ready to install", note = L"The newest version, straight from our GitHub page";
    bool good = true;
    if (app.step == Step::Working) {
        third = L"Downloading NexLevel";
        note = std::to_wstring(app.percent.load()) + L"%";
    } else if (app.step == Step::Done) {
        third = L"NexLevel is installed";
        note = L"Open the game and tap the NexLevel button in the main menu";
    } else if (app.step == Step::Failed) {
        std::lock_guard held(app.lock);
        third = L"It didn't work";
        note = app.error;
        good = false;
    } else if (app.running) {
        third = L"Geometry Dash is open";
        note = L"Close it, then install";
        good = false;
    }
    row(2, good, third, note);
    if (app.step == Step::Working) {
        gp::GraphicsPath track, done;
        rounded(track, {100, 354, 420, 12}, 6);
        gp::SolidBrush dark(rgb(30, 34, 66));
        g.FillPath(&dark, &track);
        rounded(done, {100, 354, std::max(12.f, 4.2f * static_cast<float>(app.percent.load())), 12}, 6);
        gp::LinearGradientBrush bright(gp::RectF(99, 350, 422, 20), rgb(61, 217, 208), rgb(165, 95, 255), gp::LinearGradientModeHorizontal);
        g.FillPath(&bright, &done);
    }
    for (auto const& b : buttons()) {
        const float slant = b.box.Height * .16f;
        gp::GraphicsPath shape;
        const gp::PointF at[] = {{b.box.X + slant, b.box.Y}, {b.box.GetRight(), b.box.Y}, {b.box.GetRight() - slant, b.box.GetBottom()}, {b.box.X, b.box.GetBottom()}};
        shape.AddPolygon(at, 4);
        const bool over = app.hover == b.id;
        gp::LinearGradientBrush violet(b.box, over ? rgb(138, 92, 255) : rgb(122, 70, 255), over ? rgb(210, 120, 255) : rgb(190, 92, 255), gp::LinearGradientModeHorizontal);
        gp::SolidBrush plain(over ? rgb(54, 50, 110) : rgb(36, 34, 78));
        gp::Brush* inside = b.primary ? static_cast<gp::Brush*>(&violet) : &plain;
        gp::Pen line(b.primary ? rgb(222, 190, 255) : rgb(165, 95, 255), 1.4f);
        line.SetLineJoin(gp::LineJoinRound);
        g.FillPath(inside, &shape);
        g.DrawPath(&line, &shape);
        text(g, b.label, b.id == kMain ? 18.f : 12.5f, b.box, kText, true, gp::StringAlignmentCenter);
    }
    text(g, L"Free, no admin rights, nothing else is installed.   Forg3 Studios", 12.f, {40, 398, 540, 18}, kMuted, false, gp::StringAlignmentCenter);
}

// ---------------------------------------------------------------- window

float scale() {
    HDC screen = GetDC(app.window);
    const int dpi = GetDeviceCaps(screen, LOGPIXELSX);
    ReleaseDC(app.window, screen);
    return static_cast<float>(dpi) / 96.f;
}
int buttonAt(LPARAM lp) {
    RECT r;
    GetClientRect(app.window, &r);
    const float s = static_cast<float>(r.right) / kW;
    const gp::PointF p{static_cast<float>(static_cast<short>(LOWORD(lp))) / s, static_cast<float>(static_cast<short>(HIWORD(lp))) / s};
    for (auto const& b : buttons()) {
        if (b.box.Contains(p)) return b.id;
    }
    return 0;
}
void redraw() { InvalidateRect(app.window, nullptr, FALSE); }
void open(const wchar_t* what, const wchar_t* dir = nullptr) { ShellExecuteW(app.window, L"open", what, nullptr, dir, SW_SHOWNORMAL); }
void pick() {
    wchar_t path[2048] = L"";
    OPENFILENAMEW o{};
    o.lStructSize = sizeof o;
    o.hwndOwner = app.window;
    o.lpstrFilter = L"Geometry Dash\0GeometryDash.exe\0";
    o.lpstrFile = path;
    o.nMaxFile = 2048;
    o.lpstrTitle = L"Where is GeometryDash.exe?";
    o.Flags = OFN_FILEMUSTEXIST | OFN_NOCHANGEDIR | OFN_HIDEREADONLY;
    if (GetOpenFileNameW(&o) && isGame(fs::path(path).parent_path())) app.game = fs::path(path).parent_path();
    look();
    redraw();
}
void start() {
    if (app.work.joinable()) app.work.join();
    app.step = Step::Working;
    app.percent = 0;
    app.work = std::thread([target = modFile()] {
        auto error = install(target);
        {
            std::lock_guard held(app.lock);
            app.error = error;
        }
        PostMessageW(app.window, WM_STEP, 1, error.empty() ? 1 : 0);
    });
    redraw();
}
void press(int id) {
    if (id == kPick) return pick();
    if (id != kMain) return;
    if (app.step == Step::Done) {  // through Steam when it is the Steam copy
        if (app.game.wstring().find(L"steamapps") != std::wstring::npos) open(L"steam://rungameid/322170");
        else open((app.game / L"GeometryDash.exe").c_str(), app.game.c_str());
        PostMessageW(app.window, WM_CLOSE, 0, 0);
        return;
    }
    look();
    if (app.game.empty()) pick();
    else if (!app.geode) open(kGeodePage);
    else if (!app.running) start();
    redraw();
}

LRESULT CALLBACK handle(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_ERASEBKGND: return 1;
        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC screen = BeginPaint(w, &ps);
            RECT r;
            GetClientRect(w, &r);
            gp::Bitmap page(r.right, r.bottom, PixelFormat32bppPARGB);
            {
                gp::Graphics g(&page);
                const float s = static_cast<float>(r.right) / kW;
                g.ScaleTransform(s, s);
                draw(g);
            }
            gp::Graphics(screen).DrawImage(&page, 0, 0);
            EndPaint(w, &ps);
            return 0;
        }
        case WM_MOUSEMOVE: {
            const int over = buttonAt(lp);
            if (over != app.hover) {
                app.hover = over;
                TRACKMOUSEEVENT t{sizeof t, TME_LEAVE, w, 0};
                TrackMouseEvent(&t);
                redraw();
            }
            return 0;
        }
        case WM_MOUSELEAVE:
            app.hover = 0;
            redraw();
            return 0;
        case WM_SETCURSOR:
            if (LOWORD(lp) == HTCLIENT) {
                SetCursor(LoadCursorW(nullptr, app.hover ? IDC_HAND : IDC_ARROW));
                return TRUE;
            }
            break;
        case WM_LBUTTONDOWN: app.pressed = buttonAt(lp); return 0;
        case WM_LBUTTONUP:
            if (const int id = buttonAt(lp); id && id == app.pressed) press(id);
            app.pressed = 0;
            return 0;
        case WM_KEYDOWN:
            if (wp == VK_RETURN) press(kMain);
            if (wp == VK_ESCAPE && app.step != Step::Working) PostMessageW(w, WM_CLOSE, 0, 0);
            return 0;
        case WM_TIMER:  // Geode was installed, the game was closed...
            if (app.step == Step::Ready) {
                const auto before = std::tuple(app.geode, app.running, app.had);
                look();
                if (before != std::tuple(app.geode, app.running, app.had)) redraw();
            }
            return 0;
        case WM_STEP:
            if (wp == 1) app.step = lp ? Step::Done : Step::Failed;
            redraw();
            return 0;
        case WM_CLOSE:
            if (app.step == Step::Working) return 0;  // a few seconds, then it can be closed
            DestroyWindow(w);
            return 0;
        case WM_DPICHANGED: {  // moved to a screen with another scale
            const auto* r = reinterpret_cast<const RECT*>(lp);
            SetWindowPos(w, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
            redraw();
            return 0;
        }
        case WM_DESTROY: PostQuitMessage(0); return 0;
        default: break;
    }
    return DefWindowProcW(w, msg, wp, lp);
}

std::unique_ptr<gp::Bitmap> loadLogo(HINSTANCE me) {
    HRSRC found = FindResourceW(me, MAKEINTRESOURCEW(2), MAKEINTRESOURCEW(10));
    HGLOBAL data = found ? LoadResource(me, found) : nullptr;
    if (!data) return nullptr;
    const DWORD size = SizeofResource(me, found);
    HGLOBAL copy = GlobalAlloc(GMEM_MOVEABLE, size);
    if (!copy) return nullptr;
    std::copy_n(static_cast<const char*>(LockResource(data)), size, static_cast<char*>(GlobalLock(copy)));
    GlobalUnlock(copy);
    IStream* stream = nullptr;
    if (CreateStreamOnHGlobal(copy, TRUE, &stream) != S_OK) return nullptr;
    auto image = std::make_unique<gp::Bitmap>(stream);
    stream->Release();
    return image->GetLastStatus() == gp::Ok ? std::move(image) : nullptr;
}

} // namespace

int WINAPI wWinMain(HINSTANCE me, HINSTANCE, PWSTR, int show) {
    gp::GdiplusStartupInput input;
    ULONG_PTR token = 0;
    gp::GdiplusStartup(&token, &input, nullptr);
    app.logo = loadLogo(me);
    WNDCLASSEXW c{};
    c.cbSize = sizeof c;
    c.lpfnWndProc = handle;
    c.hInstance = me;
    c.hIcon = LoadIconW(me, MAKEINTRESOURCEW(1));
    c.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    c.lpszClassName = L"NexLevelInstaller";
    RegisterClassExW(&c);
    const DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    app.window = CreateWindowExW(0, c.lpszClassName, L"NexLevel Installer", style, CW_USEDEFAULT, CW_USEDEFAULT, kW, kH, nullptr, nullptr, me, nullptr);
    if (!app.window) return 1;
    const float s = scale();
    RECT r{0, 0, static_cast<LONG>(kW * s), static_cast<LONG>(kH * s)};
    AdjustWindowRect(&r, style, FALSE);
    RECT desk;
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &desk, 0);
    const int w = r.right - r.left, h = r.bottom - r.top;
    SetWindowPos(app.window, nullptr, (desk.left + desk.right - w) / 2, (desk.top + desk.bottom - h) / 2, w, h, SWP_NOZORDER);
    const BOOL dark = TRUE;
    DwmSetWindowAttribute(app.window, 20, &dark, sizeof dark);  // dark title bar
    look();
    ShowWindow(app.window, show);
    SetTimer(app.window, 1, 1500, nullptr);
    MSG m;
    while (GetMessageW(&m, nullptr, 0, 0) > 0) {
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    if (app.work.joinable()) app.work.join();
    app.logo.reset();
    gp::GdiplusShutdown(token);
    return 0;
}
