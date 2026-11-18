#include "file_manager.h"
#include <algorithm>
#include <iostream>
#include <fstream>
#include <sys/stat.h>
#include <sys/types.h>
#include <cstring>
#include <stdexcept>

FileManager::FileManager(uint32_t myPeerId, const CommonConfig& config, bool iHaveFile)
    : myPeerId(myPeerId), config(config) {
    
    this->peerDir = "peer_" + std::to_string(myPeerId) + "/";
    createPeerDirectory();

    // Initialize bitfield to all false (0)
    localBitfield.assign(config.totalPieces, false);

    if (iHaveFile) {
        loadInitialFile();
    }
}

void FileManager::createPeerDirectory() {
    // Create the peer_[ID] directory if it doesn't exist
    mkdir(peerDir.c_str(), 0755);
}

void FileManager::loadInitialFile() {
    // If we are a seeder, we read the file, verify it, and set all bits to 1
    std::ifstream inFile(config.fileName, std::ios::binary);
    if (!inFile) {
        throw std::runtime_error("Seeder cannot find the file: " + config.fileName);
    }

    // We don't necessarily need to keep the whole file in RAM
    // We just mark our bitfield as complete; the getPieceData() method will read from disk on demand
    for (uint32_t i = 0; i < config.totalPieces; ++i) {
        localBitfield[i] = true;
    }
    
    std::cout << "[FileManager] Peer " << myPeerId << " loaded complete file. Total pieces: " 
              << config.totalPieces << std::endl;
}

protocol::Bytes FileManager::getLocalBitfieldBytes() const {
    std::lock_guard<std::mutex> lock(stateMutex);
    return protocol::packBitfield(localBitfield);
}

bool FileManager::needsAnyPiece(const std::vector<bool>& neighborPieces) const {
    std::lock_guard<std::mutex> lock(stateMutex);
    if (neighborPieces.size() != localBitfield.size()) {
        throw std::invalid_argument("Wrong number of pieces in neighbor bitfield.");
    }
    for (size_t i = 0; i < neighborPieces.size(); ++i) {
        if (neighborPieces[i] && !localBitfield[i]) return true;
    }
    return false;
}

std::optional<uint32_t> FileManager::reservePiece(uint32_t neighborId, std::vector<bool> neighborPieces) {
    std::lock_guard<std::mutex> lock(stateMutex);
    if (neighborPieces.size() != localBitfield.size()) {
        throw std::invalid_argument("Wrong number of pieces in neighbor bitfield.");
    }
    if (requestByNeighbor.count(neighborId)) return std::nullopt;

    // Exclude requests already in flight on any connection.
    for (const auto& request : requestByNeighbor) {
        neighborPieces[request.second] = false;
    }
    std::vector<uint32_t> candidates;
    for (uint32_t i = 0; i < neighborPieces.size(); ++i) {
        if (neighborPieces[i] && !localBitfield[i]) candidates.push_back(i);
    }
    if (candidates.empty()) return std::nullopt;

    std::uniform_int_distribution<size_t> pick(0, candidates.size() - 1);
    uint32_t piece = candidates[pick(randomEngine)];
    requestByNeighbor.emplace(neighborId, piece);
    return piece;
}

void FileManager::releaseRequest(uint32_t neighborId) {
    std::lock_guard<std::mutex> lock(stateMutex);
    requestByNeighbor.erase(neighborId);
}

protocol::Bytes FileManager::getPieceData(uint32_t pieceIndex) const {
    {
        std::lock_guard<std::mutex> lock(stateMutex);
        if (pieceIndex >= config.totalPieces || !localBitfield[pieceIndex]) {
            throw std::invalid_argument("Requested piece not available locally.");
        }
    }

    std::ifstream inFile(config.fileName, std::ios::binary);
    if (!inFile) throw std::runtime_error("Cannot open file for reading piece.");

    // Calculate offset and size for this specific piece
    uint64_t offset = static_cast<uint64_t>(pieceIndex) * config.pieceSize;
    uint32_t sizeToRead = config.pieceSize;
    
    // Handle the last piece which might be smaller
    if (pieceIndex == config.totalPieces - 1) {
        sizeToRead = config.fileSize - offset;
    }

    protocol::Bytes data(sizeToRead);
    inFile.seekg(offset);
    inFile.read(reinterpret_cast<char*>(data.data()), sizeToRead);

    return data;
}

bool FileManager::savePiece(uint32_t pieceIndex, const protocol::Bytes& pieceData) {
    std::lock_guard<std::mutex> lock(stateMutex);
    
    if (localBitfield.at(pieceIndex)) {
        return false; // Already have it
    }
    uint64_t offset = static_cast<uint64_t>(pieceIndex) * config.pieceSize;
    auto expectedSize = std::min<uint64_t>(config.pieceSize, config.fileSize - offset);
    if (pieceData.size() != expectedSize) throw std::invalid_argument("Wrong piece size.");

    // Open the peer's specific file in append/binary mode or seek to write
    std::string filePath = peerDir + config.fileName;
    std::fstream outFile(filePath, std::ios::in | std::ios::out | std::ios::binary);
    
    // If file doesn't exist yet, create it
    if (!outFile) {
        outFile.open(filePath, std::ios::out | std::ios::binary);
        // Pre-allocate file size if needed, or just let it grow
        outFile.close();
        outFile.open(filePath, std::ios::in | std::ios::out | std::ios::binary);
    }

    outFile.seekp(offset);
    outFile.write(reinterpret_cast<const char*>(pieceData.data()), pieceData.size());
    outFile.close();
    if (!outFile) throw std::runtime_error("Cannot save piece to " + filePath);

    // Update local state
    localBitfield[pieceIndex] = true;
    auto request = std::find_if(requestByNeighbor.begin(), requestByNeighbor.end(),
        [pieceIndex](const auto& entry) { return entry.second == pieceIndex; });
    if (request != requestByNeighbor.end()) requestByNeighbor.erase(request);
    
    std::cout << "[FileManager] Peer " << myPeerId << " saved piece " << pieceIndex 
              << ". Progress: " << pieceIndex + 1 << "/" << config.totalPieces << std::endl;

    return true;
}

bool FileManager::hasCompleteFile() const {
    std::lock_guard<std::mutex> lock(stateMutex);
    for (bool has : localBitfield) {
        if (!has) return false;
    }
    return true;
}
