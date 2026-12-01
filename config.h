#ifndef CONFIG_H
#define CONFIG_H

#include <cstdint>
#include <string>
#include <vector>

// Holds the global configuration parsed from Common.cfg
struct CommonConfig {
    int numPreferredNeighbors;
    int unchokingInterval; // in seconds
    int optimisticUnchokingInterval; // in seconds
    std::string fileName;
    uint64_t fileSize;
    uint32_t pieceSize;
    uint32_t totalPieces;
};

// Holds information about a single peer parsed from PeerInfo.cfg
struct PeerInfo {
    uint32_t peerId;
    std::string hostname;
    int port;
    bool hasFile;
};

// Parses the common configuration file.
// Throws std::runtime_error on failure
CommonConfig parseCommonConfig(const std::string& filename);

// Parses the peer information file
// Maintains the order of peers as they appear in the file
std::vector<PeerInfo> parsePeerInfoConfig(const std::string& filename);

#endif