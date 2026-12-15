// GS1 SimScheduler tests: fixed-timestep accumulation, spiral-of-death clamp, TimeScale, StepOneTick,
// deterministic phase/order dispatch, staggered EveryNTicks buckets, and zero-cost Sleep/Wake + EventDriven auto-sleep.
#include "NoxCore/Simulation/SimScheduler.h"

#include <algorithm>
#include <cmath>

static void TestSimScheduler()
{
    using namespace Nox;
    SECTION("SimScheduler (GS1)");

    SimScheduler sim;
    CHECK(sim.GetTickRate() == 60 && std::abs(sim.GetFixedDelta() - (1.0 / 60.0)) < 1e-9,
          "default tick rate is 60 Hz");

    // Fixed-timestep accumulation + InterpolationAlpha
    sim.SetTickRate(50); // 0.02 s per tick
    CHECK(std::abs(sim.GetFixedDelta() - 0.02) < 1e-9, "custom tick rate 50 Hz -> 0.02 s fixed delta");
    CHECK(sim.Advance(0.01) == 0 && sim.GetCurrentTick() == 0 && std::abs(sim.GetInterpolationAlpha() - 0.5f) < 1e-4f,
          "half-tick frame accumulates 0 ticks with alpha ~0.5");
    CHECK(sim.Advance(0.015) == 1 && sim.GetCurrentTick() == 1 && sim.GetLastStepFirstTick() == 1 &&
          std::abs(sim.GetInterpolationAlpha() - 0.25f) < 1e-4f,
          "crossing threshold runs 1 tick with remaining alpha ~0.25");

    // Spiral-of-death clamp (default MaxCatchupTicks = 5)
    CHECK(sim.Advance(1.0) == 5 && sim.GetCurrentTick() == 6 && sim.GetLastStepFirstTick() == 2,
          "huge hitch is clamped to MaxCatchupTicks (5)");

    // TimeScale & Pause + StepOneTick
    sim.ResetTiming();
    sim.SetTimeScale(2.0f);
    CHECK(sim.Advance(0.02) == 2 && sim.GetCurrentTick() == 2, "TimeScale=2.0 runs 2 ticks in 0.02 s");
    sim.SetPaused(true);
    CHECK(sim.Advance(0.1) == 0 && sim.GetCurrentTick() == 2, "paused scheduler runs 0 ticks");
    sim.StepOneTick();
    CHECK(sim.Advance(0.0) == 1 && sim.GetCurrentTick() == 3, "StepOneTick advances exactly 1 tick while paused");
    CHECK(sim.Advance(0.1) == 0 && sim.GetCurrentTick() == 3, "remains paused after single step");
    sim.SetPaused(false);
    sim.SetTimeScale(1.0f);

    // Ordered C++ systems by (Phase, Order, Handle)
    std::vector<std::string> log;
    const uint32_t hB = sim.RegisterSystem("B", SimPhase::Simulation, 10, [&](const SimTickContext&) { log.push_back("B"); });
    const uint32_t hA = sim.RegisterSystem("A", SimPhase::Simulation, 0, [&](const SimTickContext&) { log.push_back("A"); });
    const uint32_t hC = sim.RegisterSystem("C", SimPhase::Simulation, 10, [&](const SimTickContext&) { log.push_back("C"); });
    const uint32_t hPre = sim.RegisterSystem("Pre", SimPhase::PrePhysics, 0, [&](const SimTickContext&) { log.push_back("Pre"); });

    const SimTickContext ctx = sim.MakeContext();
    sim.RunPhase(SimPhase::PrePhysics, ctx);
    sim.RunPhase(SimPhase::Simulation, ctx);
    CHECK(log.size() == 4 && log[0] == "Pre" && log[1] == "A" && log[2] == "B" && log[3] == "C",
          "systems run in deterministic (Phase, Order, Handle) order");

    CHECK(sim.UnregisterSystem(hB) && !sim.UnregisterSystem(hB), "UnregisterSystem removes once");
    log.clear();
    sim.RunPhase(SimPhase::Simulation, ctx);
    CHECK(log.size() == 2 && log[0] == "A" && log[1] == "C", "unregistered system is skipped");
    (void)hA;
    (void)hC;
    (void)hPre;

    // Sleep/Wake + EveryNTicks staggering + EventDriven auto-sleep
    sim.SetTickPolicy(100, SimTickPolicy::EveryTick);
    sim.SetTickPolicy(101, SimTickPolicy::EveryNTicks, 4); // 101 % 4 == 1
    sim.SetTickPolicy(102, SimTickPolicy::EveryNTicks, 4); // 102 % 4 == 2
    sim.SetTickPolicy(200, SimTickPolicy::EventDriven);    // starts asleep

    CHECK(sim.GetTrackedEntityCount() == 4 && sim.GetAwakeEntityCount() == 3 && !sim.IsAwake(200),
          "EveryTick/EveryNTicks start awake, EventDriven starts asleep");

    std::vector<uint64_t> due;
    auto contains = [&](uint64_t id) { return std::find(due.begin(), due.end(), id) != due.end(); };

    sim.CollectDueEntities(1, due);
    CHECK(contains(100) && contains(101) && !contains(102) && !contains(200),
          "tick 1 runs EveryTick (100) + staggered EveryNTicks (101)");

    sim.CollectDueEntities(2, due);
    CHECK(contains(100) && !contains(101) && contains(102) && !contains(200),
          "tick 2 runs EveryTick (100) + staggered EveryNTicks (102)");

    // Sleep removes entity from active list
    sim.Sleep(100);
    CHECK(!sim.IsAwake(100) && sim.GetAwakeEntityCount() == 2, "Sleep removes entity from awake list");
    sim.CollectDueEntities(3, due);
    CHECK(due.empty(), "tick 3 has no due entities while 100 is asleep and 101/102 are staggered");

    // Wake EventDriven entity -> runs once then auto-sleeps
    sim.Wake(200);
    CHECK(sim.IsAwake(200), "Wake activates EventDriven entity");
    sim.CollectDueEntities(3, due);
    CHECK(due.size() == 1 && due[0] == 200 && !sim.IsAwake(200),
          "EventDriven entity runs once on next tick and auto-sleeps");
    sim.CollectDueEntities(4, due);
    CHECK(due.empty(), "auto-slept EventDriven entity costs 0 work on subsequent ticks");

    sim.RemoveEntity(101);
    sim.RemoveEntity(102);
    sim.RemoveEntity(100);
    sim.RemoveEntity(200);
    CHECK(sim.GetTrackedEntityCount() == 0 && sim.GetAwakeEntityCount() == 0,
          "RemoveEntity cleans up both map and awake list");
}
