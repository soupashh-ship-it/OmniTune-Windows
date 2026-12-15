#include "audio/QuickJsEngine.h"

#include <quickjs.h>

#include <process.h>
#include <windows.h>

#include <functional>
#include <stdexcept>
#include <utility>

namespace ot::audio {

namespace {

constexpr size_t kThreadStack = size_t{8} << 20;
constexpr size_t kJsStack = size_t{6} << 20;

void runOnBigStack(const std::function<void()>& fn) {
    struct Job {
        const std::function<void()>* fn;
    } job{&fn};
    auto entry = [](void* p) -> unsigned {
        (*static_cast<Job*>(p)->fn)();
        return 0;
    };
    const uintptr_t h = _beginthreadex(nullptr, static_cast<unsigned>(kThreadStack), entry, &job,
                                       STACK_SIZE_PARAM_IS_A_RESERVATION, nullptr);
    if (!h) throw std::runtime_error("QuickJS: could not start evaluation thread");
    ::WaitForSingleObject(reinterpret_cast<HANDLE>(h), INFINITE);
    ::CloseHandle(reinterpret_cast<HANDLE>(h));
}

std::string exceptionText(JSContext* ctx) {
    JSValue e = JS_GetException(ctx);
    std::string text = "JavaScript error";
    if (const char* s = JS_ToCString(ctx, e)) {
        text = s;
        JS_FreeCString(ctx, s);
    }
    JS_FreeValue(ctx, e);
    return text;
}

} // namespace

struct QuickJsEngine::Context {
    JSRuntime* rt = nullptr;
    JSContext* ctx = nullptr;
    std::chrono::steady_clock::time_point deadline{};
    const YoutubeExplode::CancellationToken* cancel = nullptr;
    bool timedOut = false;
    bool cancelled = false;

    static int onInterrupt(JSContext*, void* opaque) {
        auto* self = static_cast<Context*>(opaque);
        if (self->cancel && self->cancel->isCancellationRequested()) {
            self->cancelled = true;
            return 1;
        }
        if (std::chrono::steady_clock::now() > self->deadline) {
            self->timedOut = true;
            return 1;
        }
        return 0;
    }

    Context() {
        rt = JS_NewRuntime();
        if (!rt) throw std::runtime_error("QuickJS: failed to create runtime");
        JS_SetMemoryLimit(rt, kMemoryLimit);
        JS_SetMaxStackSize(rt, kJsStack);
        JS_SetInterruptHandler(rt, &Context::onInterrupt, this);
        ctx = JS_NewContext(rt);
        if (!ctx) {
            JS_FreeRuntime(rt);
            throw std::runtime_error("QuickJS: failed to create context");
        }
    }

    bool interrupted() const { return timedOut || cancelled; }

    ~Context() {
        if (ctx) JS_FreeContext(ctx);
        if (rt) JS_FreeRuntime(rt);
    }

    std::string eval(const std::string& code, bool wantResult, std::chrono::milliseconds limit,
                     const YoutubeExplode::CancellationToken& ct) {
        JS_UpdateStackTop(rt);
        deadline = std::chrono::steady_clock::now() + limit;
        cancel = &ct;
        timedOut = cancelled = false;
        JSValue v = JS_Eval(ctx, code.c_str(), code.size(), "<player>", JS_EVAL_TYPE_GLOBAL);
        cancel = nullptr;
        if (JS_IsException(v)) {
            const std::string text = exceptionText(ctx);
            if (cancelled) throw std::runtime_error("QuickJS: evaluation was cancelled");
            if (timedOut) {
                throw std::runtime_error("QuickJS: evaluation took longer than " + std::to_string(limit.count()) +
                                         " ms");
            }
            throw std::runtime_error(text);
        }
        std::string out;
        if (wantResult) {
            if (const char* s = JS_ToCString(ctx, v)) {
                out = s;
                JS_FreeCString(ctx, s);
            }
        }
        JS_FreeValue(ctx, v);
        return out;
    }
};

QuickJsEngine::QuickJsEngine() = default;

QuickJsEngine::~QuickJsEngine() {
    std::lock_guard lock(_mutex);
    _kept.reset();
}

std::string QuickJsEngine::evaluate(const std::string& script) { return run(nullptr, script, {}); }

std::string QuickJsEngine::evaluate(const std::string& setup, const std::string& expression) {
    return run(&setup, expression, {});
}

std::string QuickJsEngine::evaluate(const std::string& script, const YoutubeExplode::CancellationToken& ct) {
    return run(nullptr, script, ct);
}

std::string QuickJsEngine::evaluate(const std::string& setup, const std::string& expression,
                                    const YoutubeExplode::CancellationToken& ct) {
    return run(&setup, expression, ct);
}

void QuickJsEngine::setLimits(std::chrono::milliseconds setup, std::chrono::milliseconds expression) {
    std::lock_guard lock(_mutex);
    _setupLimit = setup;
    _expressionLimit = expression;
}

std::string QuickJsEngine::run(const std::string* setup, const std::string& code,
                               const YoutubeExplode::CancellationToken& ct) {
    if (ct.isCancellationRequested()) throw std::runtime_error("QuickJS: evaluation was cancelled");
    if (gate && !gate()) throw std::runtime_error("QuickJS: evaluation gated");
    std::lock_guard lock(_mutex);
    const auto now = std::chrono::steady_clock::now();
    if (_kept && now - _lastUse > kIdle) _kept.reset();
    _lastUse = now;
    std::string result;
    std::exception_ptr error;
    runOnBigStack([&] {
        try {
            if (!setup) {
                Context once;
                result = once.eval(code, true, _setupLimit, ct);
                return;
            }
            const size_t hash = std::hash<std::string>{}(*setup);
            if (!_kept || _keptHash != hash || _keptSize != setup->size()) {
                _kept.reset();
                auto fresh = std::make_unique<Context>();
                fresh->eval(*setup, false, _setupLimit, ct);
                _kept = std::move(fresh);
                _keptHash = hash;
                _keptSize = setup->size();
            }
            try {
                result = _kept->eval(code, true, _expressionLimit, ct);
            } catch (...) {
                if (_kept->interrupted()) _kept.reset();
                throw;
            }
        } catch (...) {
            error = std::current_exception();
        }
    });
    if (error) std::rethrow_exception(error);
    return result;
}

void QuickJsEngine::trim() {
    std::unique_lock lock(_mutex, std::try_to_lock);
    if (!lock) return;
    if (_kept && std::chrono::steady_clock::now() - _lastUse > kIdle) _kept.reset();
}

bool QuickJsEngine::holdsSetup() const {
    std::lock_guard lock(_mutex);
    return _kept != nullptr;
}

} // namespace ot::audio
