#include "audio/YouTubeCatalogSearch.h"
#include "TestHarness.h"

#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>

namespace {

void testDebouncedSearchAndResultSnapshot() {
    std::atomic<int> calls{0};
    ot::audio::YouTubeCatalogSearch search([&](std::string_view query, const std::atomic<bool>*, std::string&) {
        ++calls;
        return std::vector<ot::audio::CatalogVideoResult>{{"dQw4w9WgXcQ", std::string(query), "Test Artist", 42'000}};
    });
    search.setQuery(" ja ");
    search.setQuery("jaz ");
    search.setQuery(" jazz ");
    EXPECT(search.waitUntilSettled(std::chrono::seconds(3)));
    const auto result = search.snapshot();
    EXPECT_EQ(calls.load(), 1);
    EXPECT_EQ(result.query, std::string("jazz"));
    EXPECT(!result.searching);
    EXPECT(result.error.empty());
    EXPECT_EQ(result.results.size(), static_cast<size_t>(1));
    if (!result.results.empty()) {
        EXPECT_EQ(result.results[0].videoId, std::string("dQw4w9WgXcQ"));
        EXPECT_EQ(result.results[0].title, std::string("jazz"));
        EXPECT_EQ(result.results[0].artist, std::string("Test Artist"));
        EXPECT_EQ(result.results[0].durationMs, static_cast<int64_t>(42'000));
    }

    search.setQuery("x");
    EXPECT(search.waitUntilSettled(std::chrono::seconds(1)));
    EXPECT(search.snapshot().results.empty());
    EXPECT_EQ(calls.load(), 1);
}

void testNewQueryCancelsStaleSearch() {
    std::mutex mutex;
    std::condition_variable ready;
    bool slowSearchEntered = false;
    ot::audio::YouTubeCatalogSearch search(
        [&](std::string_view query, const std::atomic<bool>* cancellation, std::string& error) {
            if (query == "slow") {
                {
                    std::lock_guard lock(mutex);
                    slowSearchEntered = true;
                }
                ready.notify_all();
                while (!cancellation->load(std::memory_order_relaxed)) std::this_thread::sleep_for(std::chrono::milliseconds(2));
                error = "cancelled";
                return std::vector<ot::audio::CatalogVideoResult>{};
            }
            return std::vector<ot::audio::CatalogVideoResult>{{"abcdefghijk", std::string(query), "Artist", 1'000}};
        });

    search.setQuery("slow");
    {
        std::unique_lock lock(mutex);
        EXPECT(ready.wait_for(lock, std::chrono::seconds(3), [&] { return slowSearchEntered; }));
    }
    search.setQuery("new query");
    EXPECT(search.waitUntilSettled(std::chrono::seconds(3)));
    const auto result = search.snapshot();
    EXPECT_EQ(result.query, std::string("new query"));
    EXPECT(!result.searching);
    EXPECT(result.error.empty());
    EXPECT_EQ(result.results.size(), static_cast<size_t>(1));
    if (!result.results.empty()) EXPECT_EQ(result.results[0].title, std::string("new query"));
}

} // namespace

int main(int argc, char** argv) {
    if (argc > 1 && std::string_view(argv[1]) == "--live") {
        ot::audio::YouTubeCatalogSearch search;
        search.setQuery("Daft Punk One More Time");
        EXPECT(search.waitUntilSettled(std::chrono::seconds(20)));
        const auto result = search.snapshot();
        EXPECT(result.error.empty());
        EXPECT(!result.results.empty());
        if (!result.results.empty()) std::printf("live search: %zu result(s), first: %s\n", result.results.size(),
                                                 result.results.front().title.c_str());
        else if (!result.error.empty()) std::fprintf(stderr, "live search error: %s\n", result.error.c_str());
        return ottest::report("youtube_search_live_test");
    }
    testDebouncedSearchAndResultSnapshot();
    testNewQueryCancelsStaleSearch();
    return ottest::report("youtube_search_test");
}
