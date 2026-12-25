#include "MusicPlayback.h"

#include "core/Json.h"
#include <algorithm>
#include <cassert>
#include <cstdlib>

namespace infinite {
namespace {
constexpr size_t maximumBatchCommands = 128;
constexpr std::string_view uuidPrefix = "infinitecz_music_";
}

const char* MusicPlayback::name(State value) {
    switch (value) {
    case State::Idle: return "idle";
    case State::Running: return "running";
    case State::Finished: return "finished";
    case State::Cancelled: return "cancelled";
    case State::Failed: return "failed";
    }
    std::abort();
}

uint64_t MusicPlayback::start(Scope next, uint64_t startTick, std::vector<Point> plan, uint64_t duration) {
    assert(!plan.empty());
    for (size_t index = 0; index < plan.size(); ++index) {
        assert(!plan[index].command.empty());
        assert(index == 0 || plan[index - 1].tick <= plan[index].tick);
    }
    std::lock_guard lock(mutex);
    if (state == State::Running) throw Error("music_busy", "命令音乐正在播放");
    scope = next;
    startUpdate = startTick;
    durationTicks = duration;
    elapsedTicks = 0;
    submitted = 0;
    points = std::move(plan);
    error.clear();
    state = State::Running;
    return ++sequence;
}

void MusicPlayback::advance(std::optional<Scope> current, bool admitted, uint64_t updateTick, const Send& send) {
    std::vector<std::string> batch;
    std::string uuid;
    uint64_t operation;
    Scope expected;
    size_t first;
    {
        std::lock_guard lock(mutex);
        if (state != State::Running) return;
        if (!current || *current != *scope || !admitted) {
            finish(State::Cancelled, "music_context_changed");
            return;
        }
        if (updateTick < startUpdate) return;
        elapsedTicks = updateTick - startUpdate;
        first = submitted;
        size_t due = submitted;
        while (due < points.size() && points[due].tick <= elapsedTicks &&
            due - submitted < maximumBatchCommands) ++due;
        if (due == submitted) {
            if (elapsedTicks >= durationTicks) finish(State::Finished, "");
            return;
        }
        if (!send) return;
        batch.reserve(due - submitted);
        for (size_t index = submitted; index < due; ++index) batch.push_back(points[index].command);
        operation = sequence;
        expected = *scope;
        uuid.assign(uuidPrefix);
        uuid += std::to_string(operation);
        uuid += '_';
        uuid += std::to_string(first);
    }
    const bool transmitted = send(batch, uuid, [this, operation, expected](size_t, const std::function<void()>& transmit) {
        bool active;
        {
            std::lock_guard lock(mutex);
            active = sequence == operation && state == State::Running && scope == expected;
        }
        if (active) transmit();
        return active;
    });
    if (!transmitted) return;
    std::lock_guard lock(mutex);
    if (sequence != operation || state != State::Running || scope != expected || submitted != first) return;
    submitted += batch.size();
    if (submitted == points.size() && elapsedTicks >= durationTicks) finish(State::Finished, "");
}

void MusicPlayback::cancel() {
    std::lock_guard lock(mutex);
    if (state == State::Running) finish(State::Cancelled, "music_cancelled");
}

void MusicPlayback::reset() {
    std::lock_guard lock(mutex);
    state = State::Idle;
    scope.reset();
    points.clear();
    submitted = 0;
    elapsedTicks = 0;
    durationTicks = 0;
    error.clear();
}

MusicPlayback::Status MusicPlayback::status() const {
    std::lock_guard lock(mutex);
    return {state, sequence, submitted, points.size(), elapsedTicks, durationTicks, error};
}

bool MusicPlayback::busy() const {
    std::lock_guard lock(mutex);
    return state == State::Running;
}

void MusicPlayback::finish(State next, std::string reason) {
    state = next;
    error = std::move(reason);
}

}
