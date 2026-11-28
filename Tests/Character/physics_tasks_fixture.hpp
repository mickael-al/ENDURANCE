#pragma once

#include "PhysicsWraper.hpp"
#include <atomic>
#include <chrono>
#include <cmath>
#include <memory>
#include <stdexcept>
#include <thread>
#include <vector>

// Runs against the already running engine physics worker, never a substitute
// queue/registry. The render thread only polls copied atomics and acknowledgments.
inline void checkCharacterPhysicsTasks(Ge::PhysicsWraper& physics)
{
    using Clock = std::chrono::steady_clock;
    const auto require = [](bool ok, const char* message)
    {
        if (!ok) throw std::runtime_error(message);
    };
    const auto waitFor = [&](const auto& predicate, const char* message)
    {
        const auto deadline = Clock::now() + std::chrono::seconds(2);
        while (!predicate())
        {
            require(Clock::now() < deadline, message);
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    };
    const auto barrier = [&]
    {
        auto acknowledged = physics.enqueueBarrier();
        waitFor([&] { return acknowledged->load(std::memory_order_acquire); },
            "Physics task FIFO barrier timed out");
    };
    struct Cleanup
    {
        Ge::PhysicsWraper& physics;
        bool paused;
        std::vector<Ge::CharacterTaskToken> tokens;
        ~Cleanup()
        {
            for (auto& token : tokens)
                try { physics.removeCharacterTask(std::move(token)); } catch (...) {}
            physics.setPaused(paused);
        }
    } cleanup{physics, physics.isPaused(), {}};
    physics.setPaused(true);
    barrier();

    struct Runtime
    {
        std::shared_ptr<std::atomic<unsigned>> count = std::make_shared<std::atomic<unsigned>>(0);
        std::atomic<bool> wrongStep{false};
    };
    auto runtime = std::make_shared<Runtime>();
    std::weak_ptr<Runtime> lifetime = runtime;
    auto counter = runtime->count;
    auto token = physics.addCharacterTask([runtime](float dt, Ge::CharacterSurfaceQuery& query)
    {
        if (std::abs(dt - 1.f / 60.f) > 1.e-7f) runtime->wrongStep.store(true, std::memory_order_release);
        Ge::SurfaceHit unused;
        query.raycast({0, 5, 0}, {0, -5, 0}, unused);
        runtime->count->fetch_add(1, std::memory_order_release);
    });
    require(bool(token), "Character task registration did not return a lifetime token");
    cleanup.tokens.push_back(token);
    barrier();
    require(counter->load(std::memory_order_acquire) == 0, "Paused physics executed a character task");
    physics.setPaused(false);
    waitFor([&] { return counter->load(std::memory_order_acquire) >= 3; },
        "Registered character task did not execute on fixed physics steps");
    physics.setPaused(true);
    barrier();
    const unsigned pausedCount = counter->load(std::memory_order_acquire);
    std::this_thread::sleep_for(std::chrono::milliseconds(40));
    require(counter->load(std::memory_order_acquire) == pausedCount,
        "Pausing Bullet did not pause character tasks");
    require(!runtime->wrongStep.load(std::memory_order_acquire),
        "Character task received a variable/rounded timestep");

    physics.removeCharacterTask(token);
    require(!token->active.load(std::memory_order_acquire), "Removal did not immediately disable the task");
    runtime.reset(); token.reset(); cleanup.tokens.clear();
    barrier();
    require(lifetime.expired(), "Queued removal retained the shared character runtime after its FIFO barrier");

    // Cancelling before the queued registration executes must not resurrect it.
    auto cancelledCount = std::make_shared<std::atomic<unsigned>>(0);
    auto cancelled = physics.addCharacterTask([cancelledCount](float, Ge::CharacterSurfaceQuery&)
    {
        cancelledCount->fetch_add(1, std::memory_order_relaxed);
    });
    physics.removeCharacterTask(cancelled);
    cancelled.reset();
    barrier();

    auto resumed = std::make_shared<std::atomic<bool>>(false);
    auto sentinel = physics.addCharacterTask([resumed](float, Ge::CharacterSurfaceQuery&)
    {
        resumed->store(true, std::memory_order_release);
    });
    cleanup.tokens.push_back(sentinel);
    physics.setPaused(false);
    waitFor([&] { return resumed->load(std::memory_order_acquire); },
        "Physics task processing did not resume after unpause");
    require(counter->load(std::memory_order_acquire) == pausedCount &&
        cancelledCount->load(std::memory_order_acquire) == 0,
        "A removed/cancelled character task resumed with the physics world");
    physics.removeCharacterTask(sentinel);
    sentinel.reset(); cleanup.tokens.clear();
    barrier();
}
