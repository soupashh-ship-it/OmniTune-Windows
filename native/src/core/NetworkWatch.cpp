#include "core/NetworkWatch.h"

#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#include <windows.h>

#include "core/Log.h"

#include <atomic>

namespace ot::core {

struct NetworkWatch::State : std::enable_shared_from_this<NetworkWatch::State> {
    std::function<void(bool)> onChanged;
    std::atomic<bool> alive{true};
    std::atomic<int> lastOnline{-1};

    void fire(bool online) {
        if (!alive.load(std::memory_order_acquire)) return;
        const int prev = lastOnline.exchange(online ? 1 : 0, std::memory_order_acq_rel);
        if (prev == (online ? 1 : 0)) return;
        if (onChanged) onChanged(online);
    }
};

namespace {

// NL_NETWORK_CONNECTIVITY_HINT (Windows 10 2004+), declared inline so older SDKs compile cleanly.
struct ConnectivityHint {
    int level; // 0 unknown, 1 none, 2 local, 3 internet, 4 constrained internet, 5 hidden
    int cost;
    BOOLEAN approachingDataLimit;
    BOOLEAN overDataLimit;
    BOOLEAN roaming;
};

using HintCallback = void(WINAPI*)(void* context, ConnectivityHint hint);
using NotifyHintChangeFn = DWORD(WINAPI*)(HintCallback callback, void* context,
                                          BOOLEAN initialNotification, HANDLE* handle);
using GetHintFn = DWORD(WINAPI*)(ConnectivityHint* hint);

bool hintMeansOnline(int level) {
    // 3 = InternetAccess, 4 = ConstrainedInternetAccess; 0 = Unknown (optimistic).
    return level == 0 || level == 3 || level == 4;
}

void WINAPI onConnectivityHint(void* context, ConnectivityHint hint) {
    if (!context) return;
    static_cast<NetworkWatch::State*>(context)->fire(hintMeansOnline(hint.level));
}

void WINAPI onIpInterfaceChange(void* context, MIB_IPINTERFACE_ROW*, MIB_NOTIFICATION_TYPE type) {
    if (!context || type == MibInitialNotification) return;
    static_cast<NetworkWatch::State*>(context)->fire(NetworkWatch::isOnline());
}

} // namespace

bool NetworkWatch::isOnline() {
    HMODULE iphlp = ::GetModuleHandleW(L"iphlpapi.dll");
    if (!iphlp) iphlp = ::LoadLibraryW(L"iphlpapi.dll");
    if (iphlp) {
        const auto getHint = reinterpret_cast<GetHintFn>(::GetProcAddress(iphlp, "GetNetworkConnectivityHint"));
        if (getHint) {
            ConnectivityHint hint{};
            if (getHint(&hint) == NO_ERROR) {
                return hintMeansOnline(hint.level);
            }
        }
    }
    // Fallback: check if any route exists to a public IPv4 address (1.1.1.1) without sending packets.
    DWORD bestIf = 0;
    const DWORD rc = ::GetBestInterface(0x01010101u, &bestIf);
    return rc == NO_ERROR;
}

NetworkWatch::NetworkWatch(std::function<void(bool)> onChanged)
    : state_(std::make_shared<State>()) {
    state_->onChanged = std::move(onChanged);
    HANDLE h = nullptr;
    HMODULE iphlp = ::GetModuleHandleW(L"iphlpapi.dll");
    if (!iphlp) iphlp = ::LoadLibraryW(L"iphlpapi.dll");
    const auto notifyHint = iphlp
        ? reinterpret_cast<NotifyHintChangeFn>(::GetProcAddress(iphlp, "NotifyNetworkConnectivityHintChange"))
        : nullptr;
    if (notifyHint && notifyHint(&onConnectivityHint, state_.get(), FALSE, &h) == NO_ERROR && h) {
        handle_ = h;
        Log::info("NetworkWatch", "watching OS network connectivity hints");
        return;
    }
    h = nullptr;
    if (::NotifyIpInterfaceChange(AF_UNSPEC, &onIpInterfaceChange, state_.get(), FALSE, &h) == NO_ERROR && h) {
        handle_ = h;
        Log::info("NetworkWatch", "watching IP interface changes");
        return;
    }
    Log::warn("NetworkWatch", "network watch unavailable; connectivity retries use backoff");
}

NetworkWatch::~NetworkWatch() {
    state_->alive.store(false, std::memory_order_release);
    if (handle_) {
        ::CancelMibChangeNotify2(static_cast<HANDLE>(handle_));
        handle_ = nullptr;
    }
}

} // namespace ot::core
