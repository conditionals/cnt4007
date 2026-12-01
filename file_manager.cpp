#include "file_manager.h"
#include <algorithm>
#include <iostream>
#include <fstream>
#include <filesystem>
#include <ctime>
#include <iomanip>
#include <sys/stat.h>
#include <sys/types.h>
#include <cstring>
#include <stdexcept>

FileManager::FileManager(uint32_t myPeerId, const CommonConfig& config, bool iHaveFile)
    : myPeerId(myPeerId), config(config) {
    
    this->peerDir = "peer_" + std::to_string(myPeerId) + "/";
    createPeerDirectory();
    dataPath = peerDir + config.fileName;

    // Initialize bitfield to all false (0)
    localBitfield.assign(config.totalPieces, false);

    if (iHaveFile) {
        if (!std::filesystem::exists(dataPath) && std::filesystem::exists(config.fileName)) {
            std::filesystem::copy_file(config.fileName, dataPath);
        }
        loadInitialFile();
    } else {
        std::ofstream output(dataPath, std::ios::binary | std::ios::trunc);
        if (!output) throw std::runtime_error("Cannot create file: " + dataPath);
    }
}

void FileManager::createPeerDirectory() {
    // Create the peer_[ID] directory if it doesn't exist
    std::filesystem::create_directories(peerDir);
}

void FileManager::loadInitialFile() {
    // If we are a seeder, we read the file, verify it, and set all bits to 1
    std::ifstream inFile(dataPath, std::ios::binary);
    if (!inFile) {
        throw std::runtime_error("Seeder cannot find the file: " + dataPath);
    }

    if (std::filesystem::file_size(dataPath) != config.fileSize) {
        throw std::runtime_error("Wrong seed file size: " + dataPath);
    }

    // We don't necessarily need to keep the whole file in RAM
    // We just mark our bitfield as complete; the getPieceData() method will read from disk on demand
    for (uint32_t i = 0; i < config.totalPieces; ++i) {
        localBitfield[i] = true;
    }
    
    std::cout << "[FileManager] Peer " << myPeerId << " loaded complete file. Total pieces: " 
              << config.totalPieces << std::endl;
}

protocol::Bytes FileManager::getLocalBitfieldBytes(size_t* downloadCount) const {
    std::lock_guard<std::mutex> lock(stateMutex);
    if (downloadCount) *downloadCount = downloads.size();
    return protocol::packBitfield(localBitfield);
}

std::vector<uint32_t> FileManager::downloadsSince(size_t count) const {
    std::lock_guard<std::mutex> lock(stateMutex);
    if (count > downloads.size()) throw std::out_of_range("Invalid download count");
    return {downloads.begin() + count, downloads.end()};
}

void FileManager::logEvent(const std::string& event) {
    std::lock_guard<std::mutex> lock(logMutex);
    std::ofstream log("log_peer_" + std::to_string(myPeerId) + ".log", std::ios::app);
    log.exceptions(std::ios::badbit | std::ios::failbit);
    auto now = std::time(nullptr);
    std::tm local{};
    localtime_r(&now, &local);
    log << std::put_time(&local, "%Y-%m-%d %H:%M:%S") << ": Peer " << myPeerId << ' ' << event << std::endl;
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

    std::ifstream inFile(dataPath, std::ios::binary);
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
    if (!inFile.read(reinterpret_cast<char*>(data.data()), sizeToRead)) {
        throw std::runtime_error("Cannot read the complete piece from " + dataPath);
    }

    return data;
}

bool FileManager::savePiece(uint32_t pieceIndex, const protocol::Bytes& pieceData, std::optional<uint32_t> sender) {
    std::lock_guard<std::mutex> lock(stateMutex);
    
    if (localBitfield.at(pieceIndex)) {
        return false; // Already have it
    }
    uint64_t offset = static_cast<uint64_t>(pieceIndex) * config.pieceSize;
    auto expectedSize = std::min<uint64_t>(config.pieceSize, config.fileSize - offset);
    if (pieceData.size() != expectedSize) throw std::invalid_argument("Wrong piece size.");

    // Open the peer's specific file in append/binary mode or seek to write
    std::fstream outFile(dataPath, std::ios::in | std::ios::out | std::ios::binary);
    
    // If file doesn't exist yet, create it
    if (!outFile) {
        outFile.open(dataPath, std::ios::out | std::ios::binary);
        // Pre-allocate file size if needed, or just let it grow
        outFile.close();
        outFile.open(dataPath, std::ios::in | std::ios::out | std::ios::binary);
    }

    outFile.seekp(offset);
    outFile.write(reinterpret_cast<const char*>(pieceData.data()), pieceData.size());
    outFile.close();
    if (!outFile) throw std::runtime_error("Cannot save piece to " + dataPath);

    // Update local state
    localBitfield[pieceIndex] = true;
    downloads.push_back(pieceIndex);
    auto request = std::find_if(requestByNeighbor.begin(), requestByNeighbor.end(),
        [pieceIndex](const auto& entry) { return entry.second == pieceIndex; });
    if (request != requestByNeighbor.end()) requestByNeighbor.erase(request);
    
    if (sender) {
        logEvent("has downloaded the piece " + std::to_string(pieceIndex) + " from " +
                 std::to_string(*sender) + ". Now the number of pieces it has is " +
                 std::to_string(downloads.size()) + ".");
        if (downloads.size() == config.totalPieces) logEvent("has downloaded the complete file.");
    }

    return true;
}

bool FileManager::hasCompleteFile() const {
    std::lock_guard<std::mutex> lock(stateMutex);
    for (bool has : localBitfield) {
        if (!has) return false;
    }
    return true;
}
