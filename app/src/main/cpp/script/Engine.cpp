#include "Engine.h"
#include "Storage.h"
#include <quickjs/quickjs.h>
#include <algorithm>
#include <vector>
#include <cmath>

namespace infinite::script {
namespace {

constexpr char bootstrap[] =
#include "Builtin.inc"
;

Engine& engine(JSContext* context) { return *static_cast<Engine*>(JS_GetContextOpaque(context)); }

struct LocalValue {
    JSContext* context;
    JSValue value;
    LocalValue(JSContext* context, JSValue value) : context(context), value(value) {}
    LocalValue(const LocalValue&) = delete;
    LocalValue& operator=(const LocalValue&) = delete;
    ~LocalValue() { JS_FreeValue(context, value); }
};

std::string text(JSContext* context, JSValueConst value) {
    size_t length = 0;
    const auto release = [context](const char* bytes) { JS_FreeCString(context, bytes); };
    const std::unique_ptr<const char, decltype(release)> bytes(JS_ToCStringLen(context, &length, value), release);
    if (!bytes) throw Error("script_value", "无法读取脚本字符串");
    return std::string(bytes.get(), length);
}

std::string exception(JSContext* context) {
    const LocalValue value(context, JS_GetException(context));
    std::string result;
    try { result = truncateText(text(context, value.value), 1024); }
    catch (const Error&) { result = "script exception"; }
    return result;
}

JSValue call(JSContext* context, JSValueConst, int count, JSValueConst* arguments) {
    try {
        if (count != 1 || !JS_IsString(arguments[0])) return JS_ThrowTypeError(context, "invalid bridge message");
        const auto input = text(context, arguments[0]);
        if (input.size() > 128 * 1024) return JS_ThrowRangeError(context, "bridge message too large");
        auto reply = Value::object();
        try {
            reply.set("value", engine(context).host(Value::parse(input)));
        } catch (const Error& failure) {
            reply.set("error", failure.what());
            reply.set("code", failure.code);
        } catch (const std::exception& error) { reply.set("error", error.what()); }
        const auto output = reply.dump();
        return JS_NewStringLen(context, output.data(), output.size());
    } catch (const std::exception& error) { return JS_ThrowInternalError(context, "%s", error.what()); }
}

JSValue now(JSContext* context, JSValueConst, int, JSValueConst*) {
    const auto value = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
    return JS_NewInt64(context, value);
}

JSValue sleep(JSContext* context, JSValueConst, int count, JSValueConst* arguments) {
    double delay;
    if (count != 1 || JS_ToFloat64(context, &delay, arguments[0]) < 0) return JS_EXCEPTION;
    if (!std::isfinite(delay) || delay < 0 || delay > 86400000) return JS_ThrowRangeError(context, "invalid sleep duration");
    try {
        engine(context).wait(std::chrono::milliseconds(static_cast<int64_t>(delay)));
        engine(context).beginTurn();
    } catch (const std::exception& error) { return JS_ThrowInternalError(context, "%s", error.what()); }
    return JS_UNDEFINED;
}

JSValue exit(JSContext* context, JSValueConst, int, JSValueConst*) {
    engine(context).exited = true;
    auto value = JS_ThrowInternalError(context, "script exited");
    JS_SetUncatchableException(context, true);
    return value;
}

JSValue collect(JSContext* context, JSValueConst, int, JSValueConst*) {
    JS_RunGC(JS_GetRuntime(context));
    return JS_UNDEFINED;
}

JSValue heap(JSContext* context, JSValueConst, int, JSValueConst*) {
    JSMemoryUsage usage{};
    JS_ComputeMemoryUsage(JS_GetRuntime(context), &usage);
    auto result = JS_NewObject(context);
    JS_SetPropertyStr(context, result, "usedBytes", JS_NewInt64(context, usage.memory_used_size));
    JS_SetPropertyStr(context, result, "allocatedBytes", JS_NewInt64(context, usage.malloc_size));
    return result;
}

class Rejections {
public:
    explicit Rejections(JSContext* context) : context(context) { pending.reserve(64); }
    ~Rejections() {
        JS_SetHostPromiseRejectionTracker(JS_GetRuntime(context), nullptr, nullptr);
        for (const auto& item : pending) {
            JS_FreeValue(context, item.promise);
            JS_FreeValue(context, item.reason);
        }
    }
    static void track(JSContext* context, JSValueConst promise, JSValueConst reason, JS_BOOL handled, void* opaque) {
        auto& self = *static_cast<Rejections*>(opaque);
        if (handled) {
            const auto found = std::find_if(self.pending.begin(), self.pending.end(), [&](const auto& item) {
                return JS_StrictEq(context, promise, item.promise);
            });
            if (found != self.pending.end()) {
                JS_FreeValue(context, found->promise);
                JS_FreeValue(context, found->reason);
                self.pending.erase(found);
            }
        } else if (self.pending.size() < 64) {
            self.pending.push_back({JS_DupValue(context, promise), JS_DupValue(context, reason)});
        } else self.overflow = true;
    }
    std::string error() const {
        if (overflow) return "too many unhandled promise rejections";
        if (pending.empty()) return {};
        return truncateText(text(context, pending.front().reason), 1024);
    }
private:
    struct Entry { JSValue promise, reason; };
    JSContext* context;
    std::vector<Entry> pending;
    bool overflow = false;
};

}

Engine::Engine(Host host, std::function<bool()> authorized) : host(std::move(host)), authorized(std::move(authorized)) {}

void Engine::stop() { stopped.store(true, std::memory_order_release); wake.notify_all(); }

bool Engine::interrupted() const {
    return stopped.load(std::memory_order_acquire) || exited ||
        std::chrono::steady_clock::now() >= deadline || !authorized();
}

void Engine::beginTurn() { deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2); }

void Engine::wait(std::chrono::milliseconds delay) {
    const auto end = std::chrono::steady_clock::now() + delay;
    std::unique_lock lock(mutex);
    // Check authorization during long sleeps as well as while executing JS.
    while (!stopped.load(std::memory_order_acquire) && !exited && authorized() && std::chrono::steady_clock::now() < end)
        wake.wait_until(lock, std::min(end, std::chrono::steady_clock::now() + std::chrono::milliseconds(100)));
}

std::string Engine::execute(const std::string& source, const std::string& filename) {
    const auto runtime = std::unique_ptr<JSRuntime, decltype(&JS_FreeRuntime)>(JS_NewRuntime(), JS_FreeRuntime);
    if (!runtime) throw std::bad_alloc();
    JS_SetMemoryLimit(runtime.get(), 16 * 1024 * 1024);
    JS_SetMaxStackSize(runtime.get(), 384 * 1024);
    JS_SetCanBlock(runtime.get(), false);
    const auto context = std::unique_ptr<JSContext, decltype(&JS_FreeContext)>(JS_NewContext(runtime.get()), JS_FreeContext);
    if (!context) throw std::bad_alloc();
    auto* ctx = context.get();
    JS_SetContextOpaque(ctx, this);
    JS_SetInterruptHandler(runtime.get(), [](JSRuntime*, void* opaque) {
        return static_cast<Engine*>(opaque)->interrupted() ? 1 : 0;
    }, this);
    Rejections rejected(ctx);
    JS_SetHostPromiseRejectionTracker(runtime.get(), Rejections::track, &rejected);
    const LocalValue global(ctx, JS_GetGlobalObject(ctx));
    for (const auto& binding : std::initializer_list<std::pair<const char*, JSCFunction*>>{
        {"__call", call}, {"__now", now}, {"__sleep", sleep}, {"exit", exit}, {"gc", collect}, {"__heap", heap}})
        JS_SetPropertyStr(ctx, global.value, binding.first, JS_NewCFunction(ctx, binding.second, binding.first, 1));
    beginTurn();
    const LocalValue pump(ctx, JS_Eval(ctx, bootstrap, sizeof(bootstrap) - 1, "runtime.js", JS_EVAL_TYPE_GLOBAL));
    std::string error;
    if (JS_IsException(pump.value)) error = exception(ctx);
    if (error.empty()) {
        const LocalValue value(ctx, JS_Eval(ctx, source.c_str(), source.size(), filename.c_str(), JS_EVAL_TYPE_GLOBAL));
        if (JS_IsException(value.value)) error = exception(ctx);
    }
    while (error.empty() && !interrupted()) {
        JSContext* jobContext = nullptr;
        int jobs;
        while ((jobs = JS_ExecutePendingJob(runtime.get(), &jobContext)) > 0 && !interrupted()) {}
        if (jobs < 0) { error = exception(jobContext); break; }
        if (interrupted()) break;
        error = rejected.error();
        if (!error.empty()) break;
        const LocalValue next(ctx, JS_Call(ctx, pump.value, JS_UNDEFINED, 0, nullptr));
        int64_t delay = -1;
        if (JS_IsException(next.value) || JS_ToInt64(ctx, &delay, next.value) < 0) error = exception(ctx);
        if (!error.empty() || delay < 0) break;
        if (delay) { wait(std::chrono::milliseconds(delay)); beginTurn(); }
    }
    if (error.empty() && !exited && !stopped.load(std::memory_order_acquire) && interrupted()) error = "script interrupted";
    JS_SetHostPromiseRejectionTracker(runtime.get(), nullptr, nullptr);
    return exited ? std::string{} : error;
}

}
