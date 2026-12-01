#ifndef NEIGHBORS_H
#define NEIGHBORS_H

#include "peer_connection.h"
#include <memory>
#include <random>
#include <set>

using Connections = std::vector<std::shared_ptr<PeerConnection>>;

class Neighbors {
public:
    void update(const Connections& connections, FileManager& files, size_t limit,
                bool pickPreferred, bool pickOptimistic);

private:
    std::set<uint32_t> preferred;
    std::optional<uint32_t> optimistic;
    std::mt19937 random{std::random_device{}()};
};

#endif
