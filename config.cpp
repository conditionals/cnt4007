#include "config.h"
#include <fstream>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <iostream>

CommonConfig parseCommonConfig(const std::string& filename) {
    std::ifstream file(filename);
    if (!file.is_open()) {
        throw std::runtime_error("Failed to open Common.cfg: " + filename);
    }

    CommonConfig config{};
    std::string line;
    
    // Read key-value pairs (space-separated)
    while (std::getline(file, line)) {
        if (line.empty()) continue;
        
        std::istringstream iss(line);
        std::string key;
        iss >> key;

        if (key == "NumberOfPreferredNeighbors") iss >> config.numPreferredNeighbors;
        else if (key == "UnchokingInterval") iss >> config.unchokingInterval;
        else if (key == "OptimisticUnchokingInterval") iss >> config.optimisticUnchokingInterval;
        else if (key == "FileName") {
            // FileName might have spaces, so read the rest of the line
            std::getline(iss >> std::ws, config.fileName); 
        }
        else if (key == "FileSize") iss >> config.fileSize;
        else if (key == "PieceSize") iss >> config.pieceSize;
    }

    if (config.pieceSize == 0) throw std::runtime_error("PieceSize must be positive.");
    auto pieces = config.fileSize / config.pieceSize + (config.fileSize % config.pieceSize != 0);
    if (pieces > std::numeric_limits<uint32_t>::max()) throw std::runtime_error("Too many pieces.");
    config.totalPieces = static_cast<uint32_t>(pieces);
    return config;
}

std::vector<PeerInfo> parsePeerInfoConfig(const std::string& filename) {
    std::ifstream file(filename);
    if (!file.is_open()) {
        throw std::runtime_error("Failed to open PeerInfo.cfg: " + filename);
    }

    std::vector<PeerInfo> peers;
    std::string line;

    while (std::getline(file, line)) {
        if (line.empty()) continue;
        
        std::istringstream iss(line);
        PeerInfo info{};
        int hasFileInt = 0;
        
        // Format: [peer ID] [host name] [listening port] [has file or not]
        if (!(iss >> info.peerId >> info.hostname >> info.port >> hasFileInt)) {
            throw std::runtime_error("Malformed line in PeerInfo.cfg: " + line);
        }
        
        info.hasFile = (hasFileInt == 1);
        peers.push_back(info);
    }

    return peers;
}