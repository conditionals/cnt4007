#include "file_manager.h"
#include <cassert>
#include <cstdlib>
#include <filesystem>
#include <thread>

int main() {
    namespace fs = std::filesystem;
    const auto originalDir = fs::current_path();
    char testDir[] = "/tmp/cnt4007-pieces-XXXXXX";
    if (!mkdtemp(testDir)) return 1;
    fs::current_path(testDir);

    FileManager files(1001, CommonConfig{2, 5, 15, "test.dat", 2, 1, 2}, false);
    std::optional<uint32_t> first, second;
    std::thread a([&] { first = files.reservePiece(1002, {true, false}); });
    std::thread b([&] { second = files.reservePiece(1003, {true, false}); });
    a.join();
    b.join();
    assert(first.has_value() != second.has_value());
    auto winner = first ? 1002u : 1003u;
    auto other = first ? 1003u : 1002u;
    assert(!files.reservePiece(winner, {true, true}));

    files.releaseRequest(winner);
    assert(files.reservePiece(other, {true, false}) == 0);
    assert(files.savePiece(0, {42}));
    assert(!files.reservePiece(winner, {true, false}));
    assert(files.reservePiece(other, {true, true}) == 1);

    fs::current_path(originalDir);
    fs::remove_all(testDir);
}
