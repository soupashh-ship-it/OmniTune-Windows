#pragma once
// Windows shell integration: AUMID identity (guarded when OMNITUNE_DATA_DIR is set), taskbar thumbnail toolbar
// (Previous / Play-Pause / Next) + progress, Jump List tasks & `--command` forwarding, theme-aware SVG glyph and
// app icon HICON rasterization, and DPI-aware window icons.

#include <windows.h>
#include <shobjidl.h>
#include <wrl/client.h>

#include <array>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace ot::winshell {

inline constexpr wchar_t kAppUserModelId[] = L"OmniTune.Desktop";
inline constexpr wchar_t kCommandMessage[] = L"OmniTune.Command";
inline constexpr uint32_t kDefaultAccentRgb = 0xE8E8EB;

enum class Command : int { None = 0, PlayPause = 1, Next = 2, Previous = 3, Mini = 4 };

Command parseCommand(std::wstring_view name);
const wchar_t* commandName(Command c);
Command commandFromArgs(const wchar_t* commandLine);
bool forwardCommand(Command c, const wchar_t* windowClass = L"OmniTune.MainWindow");

// Sandbox guard: returns false whenever OMNITUNE_DATA_DIR is set so tests/portable profiles never alter
// the user's real HKCU AppUserModelId key, Jump List, or Start Menu registration.
bool registrationAllowed();
std::filesystem::path currentExe();
std::filesystem::path shellDir();
bool writeIfChanged(const std::filesystem::path& path, const std::vector<uint8_t>& bytes);

bool setProcessAppId();
void setWindowIdentity(HWND hwnd, std::wstring_view exePath = {});
void clearWindowIdentity(HWND hwnd);
bool writeIdentityKey(HKEY root, std::wstring_view subKey, std::wstring_view displayName,
                      const std::filesystem::path& iconPng, std::string* error = nullptr);
bool removeRegistryTreeIfPresent(HKEY root, std::wstring_view subKey);
void registerIdentity(const std::filesystem::path& exe);

bool systemUsesLightTheme();
uint32_t glyphColor(bool lightSurface);
std::vector<uint32_t> renderGlyph(std::string_view name, int px, uint32_t rgb);
std::vector<uint32_t> renderAppIcon(int px, uint32_t accentRgb);
HICON makeIcon(const std::vector<uint32_t>& argb, int px);
HICON appIcon(int px, uint32_t accentRgb);
HICON trayMarkIcon(int px, uint32_t rgb);
std::vector<uint8_t> pngFromArgb(const std::vector<uint32_t>& argb, int px);
std::vector<uint8_t> squareCoverPng(std::wstring_view source, int targetPx = 256);

struct IcoImage {
    int px = 0;
    std::vector<uint32_t> argb;
};
std::vector<uint8_t> icoFile(const std::vector<IcoImage>& images);

class WindowIcon {
public:
    explicit WindowIcon(HWND hwnd = nullptr) : hwnd_(hwnd) {}
    ~WindowIcon();
    WindowIcon(const WindowIcon&) = delete;
    WindowIcon& operator=(const WindowIcon&) = delete;

    void setHwnd(HWND hwnd) { hwnd_ = hwnd; }
    void apply(uint32_t rgb);

private:
    HWND hwnd_ = nullptr;
    HICON big_ = nullptr;
    HICON small_ = nullptr;
    uint32_t rgb_ = 0xFFFFFFFFu;
    UINT dpi_ = 0;
};

struct JumpTask {
    Command command = Command::None;
    std::wstring title;
    const char* glyph = "";
};
std::vector<JumpTask> jumpTasks();
bool writeJumpListIcons(bool lightTheme, const std::filesystem::path& iconDir);
bool buildJumpList(const std::filesystem::path& exe, bool lightTheme,
                   const std::filesystem::path& iconDirOverride = {});
void refreshJumpList();

enum class PlayStatus { Idle, Resolving, Buffering, Playing, Paused, Error };

struct ProgressInput {
    bool enabled = true;
    bool hasTrack = false;
    bool live = false;
    PlayStatus status = PlayStatus::Idle;
    int64_t positionMs = 0;
    int64_t durationMs = 0;
    bool recentError = false;
};

struct Progress {
    TBPFLAG flag = TBPF_NOPROGRESS;
    ULONGLONG completed = 0;
    ULONGLONG total = 0;
    bool operator==(const Progress&) const = default;
};

Progress progressFor(const ProgressInput& in);

class ThumbBar {
public:
    struct State {
        bool hasTrack = false;
        bool playing = false;
        bool canNext = false;
        bool operator==(const State&) const = default;
    };
    struct Button {
        UINT id = 0;
        Command command = Command::None;
        const char* glyph = "";
        const wchar_t* tooltip = L"";
        bool enabled = false;
    };

    static std::array<Button, 3> describe(const State& s);

    explicit ThumbBar(HWND hwnd);
    ~ThumbBar();
    ThumbBar(const ThumbBar&) = delete;
    ThumbBar& operator=(const ThumbBar&) = delete;

    bool handleMessage(UINT msg, WPARAM wp, LPARAM lp);
    void setState(const State& s);
    bool added() const { return added_; }
    void setProgress(const Progress& p);

    std::function<void(Command)> onCommand;

private:
    void add();
    void update();
    bool renderIcons(UINT dpi);
    std::array<THUMBBUTTON, 3> buttons() const;
    void applyProgress();

    HWND hwnd_ = nullptr;
    UINT buttonCreatedMsg_ = 0;
    Microsoft::WRL::ComPtr<ITaskbarList3> taskbar_;
    State state_{};
    Progress progress_{};
    std::array<HICON, 4> icons_{};
    int iconPx_ = 0;
    bool iconLight_ = false;
    bool added_ = false;
    bool updateFailureLogged_ = false;
};

void initWinShell();
void shutdownWinShell();

} // namespace ot::winshell
