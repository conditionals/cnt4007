#ifndef LOGGER_H
#define LOGGER_H

#include <cstdint>
#include <string>
#include <fstream>
#include <mutex>

class Logger {
public:
    // Initializes the log file: log_peer_[peerID].log
    explicit Logger(uint32_t peerId);
    ~Logger();

    // Specific log methods matching the exact project description formats
    void logConnectionMade(uint32_t peerId2);
    void logConnectedFrom(uint32_t peerId2);
    
    // Generic log method for other events (piece exchange, choking, etc)
    void log(const std::string& message);

private:
    std::ofstream logFile;
    std::mutex mtx; // Protects concurrent writes from multiple peer threads
    uint32_t myPeerId;

    // Helper to get formatted current time
    std::string getCurrentTime();
};

#endif