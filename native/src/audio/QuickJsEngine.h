#pragma once
// JavaScript engine backed by QuickJS-ng for YoutubeExplode's IJsEngine: solves signature ciphers and the "n"
// throttling parameter, keeping the compiled player context between tracks so repeated resolves take milliseconds.
#include <YoutubeExplode/JavaScript/IJsEngine.hpp>

#include <chrono>
#include <cstddef>
#include <functional>
#include <memory>
#include <mutex>
#include <string>

namespace ot::audio {

class QuickJsEngine final : public YoutubeExplode::JavaScript::IJsEngine {
public:
    static constexpr auto kIdle = std::chrono::minutes(10);
    static constexpr size_t kMemoryLimit = size_t{512} << 20;
    static constexpr auto kSetupLimit = std::chrono::seconds(10);
    static constexpr auto kExpressionLimit = std::chrono::seconds(2);

    QuickJsEngine();
    ~QuickJsEngine() override;
    QuickJsEngine(const QuickJsEngine&) = delete;
    QuickJsEngine& operator=(const QuickJsEngine&) = delete;

    std::string evaluate(const std::string& script) override;
    std::string evaluate(const std::string& setup, const std::string& expression) override;
    std::string evaluate(const std::string& script, const YoutubeExplode::CancellationToken& ct) override;
    std::string evaluate(const std::string& setup, const std::string& expression,
                         const YoutubeExplode::CancellationToken& ct) override;

    std::function<bool()> gate;

    void trim();
    bool holdsSetup() const;
    void setLimits(std::chrono::milliseconds setup, std::chrono::milliseconds expression);

private:
    struct Context;
    std::string run(const std::string* setup, const std::string& code, const YoutubeExplode::CancellationToken& ct);

    mutable std::mutex _mutex;
    std::unique_ptr<Context> _kept;
    size_t _keptHash = 0;
    size_t _keptSize = 0;
    std::chrono::steady_clock::time_point _lastUse{};
    std::chrono::milliseconds _setupLimit = kSetupLimit;
    std::chrono::milliseconds _expressionLimit = kExpressionLimit;
};

} // namespace ot::audio
