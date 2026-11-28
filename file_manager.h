#ifndef FILE_MANAGER_H
#define FILE_MANAGER_H

#include "protocol.h"
#include <string>
#include <vector>
#include <mutex>
#include <cstdint>
#include <map>
#include <optional>
#include <random>

// Holds the configuration parsed from Common.cfg
struct CommonConfig {
    int numPreferredNeighbors;
    int unchokingInterval;
    int optimisticUnchokingInterval;
    std::string fileName;
    uint64_t fileSize;
    uint32_t pieceSize;
    uint32_t totalPieces;
};

// Holds information about a peer parsed from PeerInfo.cfg
struct PeerInfo {
    uint32_t peerId;
    std::string hostname;
    int port;
    bool hasFile;
};

class FileManager {
public:
    // Initialize the manager, create directories, and load the file if we are a seeder
    FileManager(uint32_t myPeerId, const CommonConfig& config, bool iHaveFile);

    // Get the local bitfield to send in the initial Bitfield message
    protocol::Bytes getLocalBitfieldBytes(size_t* downloadCount = nullptr) const;
    std::vector<uint32_t> downloadsSince(size_t count) const;
    void logEvent(const std::string& event);
    bool needsAnyPiece(const std::vector<bool>& neighborPieces) const;
    
    // Get a specific piece from disk to send to a neighbor
    protocol::Bytes getPieceData(uint32_t pieceIndex) const;

    // Save a received piece to disk and update the local bitfield
    bool savePiece(uint32_t pieceIndex, const protocol::Bytes& pieceData,
                   std::optional<uint32_t> sender = std::nullopt);

    std::optional<uint32_t> reservePiece(uint32_t neighborId, std::vector<bool> neighborPieces);
    void releaseRequest(uint32_t neighborId);

    // Check if we have completed the download
    bool hasCompleteFile() const;

    // Getters for config
    uint32_t getTotalPieces() const { return config.totalPieces; }
    uint32_t getPieceSize() const { return config.pieceSize; }

private:
    uint32_t myPeerId;
    CommonConfig config;
    std::string peerDir; // eg "peer_1001/"
    std::string dataPath;
    
    // Tracks which pieces we currently have
    std::vector<bool> localBitfield; 
    std::vector<uint32_t> downloads;
    std::mutex logMutex;
    
    // Mutex to protect file writes and bitfield updates from multiple peer threads
    mutable std::mutex stateMutex;
    std::map<uint32_t, uint32_t> requestByNeighbor;
    std::mt19937 randomEngine{std::random_device{}()};

    void loadInitialFile();
    void createPeerDirectory();
};

#endif
