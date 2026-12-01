#include "neighbors.h"
#include "file_manager.h"
#include <algorithm>
#include <iostream>

void Neighbors::update(const Connections& connections, FileManager& files, size_t limit,
                       bool pickPreferred, bool pickOptimistic) {
    auto previous = preferred;
    if (optimistic) previous.insert(*optimistic);

    if (pickPreferred) {
        std::vector<std::pair<uint32_t, uint64_t>> ranked;
        for (const auto& conn : connections) {
            auto bytes = conn->takeDownloadedBytes();
            if (conn->isNeighborInterested()) ranked.emplace_back(conn->getRemotePeerId(), bytes);
        }
        std::shuffle(ranked.begin(), ranked.end(), random);
        if (!files.hasCompleteFile()) {
            std::stable_sort(ranked.begin(), ranked.end(), [](const auto& a, const auto& b) {
                return a.second > b.second;
            });
        }
        std::set<uint32_t> selected;
        for (size_t i = 0; i < std::min(limit, ranked.size()); ++i) selected.insert(ranked[i].first);
        if (preferred != selected) {
            preferred = selected;
            std::string ids;
            for (auto id : preferred) {
                if (!ids.empty()) ids += ", ";
                ids += std::to_string(id);
            }
            files.logEvent("has the preferred neighbors " + ids + ".");
        }
    }

    if (pickOptimistic) {
        std::vector<uint32_t> candidates;
        bool keepCurrent = false;
        for (const auto& conn : connections) {
            auto id = conn->getRemotePeerId();
            if (!conn->isNeighborInterested() || preferred.count(id)) continue;
            if (optimistic == id) keepCurrent = true;
            else if (!previous.count(id)) candidates.push_back(id);
        }
        if (!candidates.empty()) {
            std::uniform_int_distribution<size_t> pick(0, candidates.size() - 1);
            optimistic = candidates[pick(random)];
            files.logEvent("has the optimistically unchoked neighbor " + std::to_string(*optimistic) + ".");
        } else if (!keepCurrent) {
            optimistic.reset();
        }
    }

    auto selected = preferred;
    if (optimistic) selected.insert(*optimistic);
    for (bool unchoke : {false, true}) {
        for (const auto& conn : connections) {
            auto id = conn->getRemotePeerId();
            bool chosen = selected.count(id) != 0;
            if (chosen != unchoke || chosen == (previous.count(id) != 0)) continue;
            auto type = chosen ? protocol::MessageType::Unchoke : protocol::MessageType::Choke;
            try {
                conn->sendMessage({type, {}});
            } catch (const std::runtime_error& error) {
                std::cerr << "[Network] " << error.what() << std::endl;
            }
        }
    }
}
