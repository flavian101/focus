#include <doctest/doctest.h>

#include <atomic>
#include <chrono>
#include <stdexcept>
#include <thread>

#include "core/LazyResource.h"

using namespace focus;
using namespace std::chrono_literals;

namespace {

// Counts how many were made and how many are alive, so a test can see loading and freeing happen.
struct Thing {
    static inline std::atomic<int> made{0};
    static inline std::atomic<int> alive{0};
    bool usable = true;
    Thing() {
        ++made;
        ++alive;
    }
    ~Thing() {
        usable = false;
        --alive;
    }
};

struct Reset {
    Reset() {
        Thing::made  = 0;
        Thing::alive = 0;
    }
};

bool eventually(const std::function<bool()>& condition, std::chrono::milliseconds limit = 3000ms) {
    const auto end = std::chrono::steady_clock::now() + limit;
    while (std::chrono::steady_clock::now() < end) {
        if (condition()) return true;
        std::this_thread::sleep_for(5ms);
    }
    return condition();
}

}  // namespace

TEST_CASE("lazy resource: nothing is loaded until it is used, and it is loaded once for many uses") {
    Reset reset;
    LazyResource<Thing> r([] { return std::make_unique<Thing>(); }, 0ms);
    CHECK_FALSE(r.loaded());
    CHECK(Thing::made == 0);

    int uses = 0;
    CHECK(r.use([&](Thing& t) { uses += t.usable ? 1 : 0; }));
    CHECK(r.use([&](Thing& t) { uses += t.usable ? 1 : 0; }));
    CHECK(uses == 2);
    CHECK(Thing::made == 1);
    CHECK(r.loaded());
}

TEST_CASE("lazy resource: a failed load runs nothing and is tried again next time") {
    int attempts = 0;
    LazyResource<Thing> r(
        [&]() -> std::unique_ptr<Thing> {
            ++attempts;
            return nullptr;
        },
        0ms);
    bool ran = false;
    CHECK_FALSE(r.use([&](Thing&) { ran = true; }));
    CHECK_FALSE(ran);
    CHECK_FALSE(r.loaded());
    CHECK_FALSE(r.use([&](Thing&) { ran = true; }));
    CHECK(attempts == 2);
}

TEST_CASE("lazy resource: with an idle time it is freed when unused, and loaded again on the next use") {
    Reset reset;
    LazyResource<Thing> r([] { return std::make_unique<Thing>(); }, 40ms);
    r.use([](Thing&) {});
    CHECK(r.loaded());
    CHECK(eventually([&] { return !r.loaded() && Thing::alive == 0; }));  // freed by the watcher, with nobody asking

    bool usable = false;
    CHECK(r.use([&](Thing& t) { usable = t.usable; }));
    CHECK(usable);
    CHECK(Thing::made == 2);
}

TEST_CASE("lazy resource: using it keeps it, because the idle clock restarts") {
    Reset reset;
    LazyResource<Thing> r([] { return std::make_unique<Thing>(); }, 300ms);
    for (int i = 0; i < 6; ++i) {  // 6 x 100 ms is twice the idle time, but never 300 ms in a row unused
        r.use([](Thing&) {});
        std::this_thread::sleep_for(100ms);
    }
    CHECK(Thing::made == 1);
}

TEST_CASE("lazy resource: keep-loaded (idle 0) is never freed on its own, but release() frees it") {
    Reset reset;
    LazyResource<Thing> r([] { return std::make_unique<Thing>(); }, 0ms);
    r.use([](Thing&) {});
    std::this_thread::sleep_for(150ms);
    CHECK(r.loaded());
    CHECK(Thing::alive == 1);
    r.release();
    CHECK_FALSE(r.loaded());
    CHECK(Thing::alive == 0);
}

TEST_CASE("lazy resource: it is never freed while a use is running, however long the use takes") {
    Reset reset;
    LazyResource<Thing> r([] { return std::make_unique<Thing>(); }, 20ms);
    bool stillUsable = false;
    r.use([&](Thing& t) {
        std::this_thread::sleep_for(120ms);  // six times the idle time, spent inside the use
        stillUsable = t.usable && Thing::alive == 1;
    });
    CHECK(stillUsable);
}

TEST_CASE("lazy resource: loaded() answers at once while another thread is inside a long use") {
    Reset reset;
    LazyResource<Thing> r([] { return std::make_unique<Thing>(); }, 0ms);
    std::atomic<bool> inside{false};
    std::thread worker([&] {
        r.use([&](Thing&) {
            inside = true;
            std::this_thread::sleep_for(300ms);
        });
    });
    REQUIRE(eventually([&] { return inside.load(); }));
    const auto start = std::chrono::steady_clock::now();
    CHECK(r.loaded());  // the UI thread asks like this: it must not wait for the question to finish
    CHECK(std::chrono::steady_clock::now() - start < 100ms);
    worker.join();
}

TEST_CASE("lazy resource: a callback that throws leaves it loaded and passes the exception on") {
    Reset reset;
    LazyResource<Thing> r([] { return std::make_unique<Thing>(); }, 0ms);
    CHECK_THROWS_AS(r.use([](Thing&) { throw std::runtime_error("boom"); }), std::runtime_error);
    CHECK(r.loaded());
    CHECK(r.use([](Thing&) {}));  // and the lock was released
}

TEST_CASE("lazy resource: destroying it frees the resource and stops the watcher promptly") {
    Reset reset;
    const auto start = std::chrono::steady_clock::now();
    {
        LazyResource<Thing> r([] { return std::make_unique<Thing>(); }, 10min);
        r.use([](Thing&) {});
        CHECK(Thing::alive == 1);
    }
    CHECK(Thing::alive == 0);
    CHECK(std::chrono::steady_clock::now() - start < 2s);  // not ten minutes
}
