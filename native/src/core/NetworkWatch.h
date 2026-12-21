#pragma once

#include <functional>
#include <memory>

namespace ot::core {

// Watches OS network connectivity changes (Windows 10 2004+ NotifyNetworkConnectivityHintChange,
// falling back to NotifyIpInterfaceChange on older Windows builds).
// Invokes `onChanged(bool online)` on a worker/callback thread (caller may post to UI thread).
class NetworkWatch {
public:
    explicit NetworkWatch(std::function<void(bool online)> onChanged);
    ~NetworkWatch();

    NetworkWatch(const NetworkWatch&) = delete;
    NetworkWatch& operator=(const NetworkWatch&) = delete;

    bool active() const { return handle_ != nullptr; }

    // Best-effort synchronous connectivity probe (returns true when internet or constrained
    // internet access is available, or when the OS hint API is unavailable).
    static bool isOnline();

    struct State;

private:
    std::shared_ptr<State> state_;
    void* handle_ = nullptr;
};

} // namespace ot::core
