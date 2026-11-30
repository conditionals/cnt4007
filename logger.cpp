#include "logger.h"
#include <iostream>
#include <chrono>
#include <iomanip>
#include <sstream>
#include <stdexcept>

Logger::Logger(uint32_t peerId) : myPeerId(peerId) {
    std::string filename = "log_peer_" + std::to_string(peerId) + ".log";
    logFile.open(filename, std::ios::out | std::ios::trunc);
    if (!logFile.is_open()) {
        throw std::runtime_error("Failed to create log file: " + filename);
    }
}

Logger::~Logger() {
    if (logFile.is_open()) {
        logFile.close();
    }
}

std::string Logger::getCurrentTime() {
    auto now = std::chrono::system_clock::now();
    auto time = std::chrono::system_clock::to_time_t(now);
    std::stringstream ss;
    // Format: YYYY-MM-DD HH:MM:SS
    ss << std::put_time(std::localtime(&time), "%Y-%m-%d %H:%M:%S");
    return ss.str();
}

void Logger::log(const std::string& message) {
    std::lock_guard<std::mutex> lock(mtx);
    logFile << "[" << getCurrentTime() << "]: " << message << std::endl;
}

void Logger::logConnectionMade(uint32_t peerId2) {
    // Format: [Time]: Peer[peer_ID 1] makes a connection to Peer[peer_ID 2]
    log("Peer[" + std::to_string(myPeerId) + "] makes a connection to Peer[" + std::to_string(peerId2) + "]");
}

void Logger::logConnectedFrom(uint32_t peerId2) {
    // Format: [Time]: Peer[peer_ID 1] is connected from Peer[peer_ID 2]
    log("Peer[" + std::to_string(myPeerId) + "] is connected from Peer[" + std::to_string(peerId2) + "]");
}