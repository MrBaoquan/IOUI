#include "../Source/Private/HubRelay.hpp"
#include <atomic>
#include <cassert>
#include <iostream>
#include <thread>
#include <vector>

using netio_hub::HubRelay;

static void TestFifoAndScreenIsolation()
{
    HubRelay relay(8, 8, 1024, 4096);
    assert(relay.Enqueue("screen-a", "a1", 1000, 5000));
    assert(relay.Enqueue("screen-b", "b1", 1001, 5000));
    assert(relay.Enqueue("screen-a", "a2", 1002, 5000));
    auto ready = relay.DrainReady(1100);
    assert(ready.size() == 3);
    assert(ready[0].target == "screen-a" && ready[0].payload == "a1");
    assert(ready[1].target == "screen-b" && ready[1].payload == "b1");
    assert(ready[2].target == "screen-a" && ready[2].payload == "a2");
}

static void TestTtlAndDuplicate()
{
    HubRelay relay(8, 8, 1024, 4096);
    assert(relay.Enqueue("screen-a", "old", 1000, 50, "key-1"));
    assert(!relay.Enqueue("screen-a", "duplicate", 1001, 50, "key-1"));
    auto empty = relay.DrainReady(1060);
    assert(empty.empty());
    auto stats = relay.Stats();
    assert(stats.expired == 1);
    assert(stats.duplicateDrops == 1);
}

static void TestBackpressure()
{
    HubRelay relay(2, 2, 16, 24);
    assert(relay.Enqueue("screen-a", "12345678", 0, 1000));
    assert(relay.Enqueue("screen-a", "abcdefgh", 0, 1000));
    assert(!relay.Enqueue("screen-a", "overflow", 0, 1000));
    assert(relay.Enqueue("screen-b", "12345678", 0, 1000));
    assert(!relay.Enqueue("screen-c", "new-target", 0, 1000));
    auto stats = relay.Stats();
    assert(stats.rejectedBackpressure >= 2);
    assert(stats.pendingMessages == 3);
}

static void TestConcurrentProducers()
{
    HubRelay relay(8, 512, 1 << 20, 4 << 20);
    std::atomic<int> accepted{0};
    std::vector<std::thread> workers;
    for (int worker = 0; worker < 4; ++worker)
    {
        workers.emplace_back([&, worker] {
            for (int i = 0; i < 100; ++i)
            {
                const std::string target = (i % 2 == 0) ? "screen-a" : "screen-b";
                if (relay.Enqueue(target, std::to_string(worker) + ":" + std::to_string(i), 1000, 5000))
                    ++accepted;
            }
        });
    }
    for (auto& worker : workers) worker.join();
    auto ready = relay.DrainReady(1100, 1000);
    assert(ready.size() == static_cast<size_t>(accepted.load()));
    assert(ready.size() == 400);
}

int main()
{
    TestFifoAndScreenIsolation();
    TestTtlAndDuplicate();
    TestBackpressure();
    TestConcurrentProducers();
    std::cout << "HubRelayTests passed: fifo, screens, ttl, duplicate, backpressure, 4 producers" << std::endl;
    return 0;
}