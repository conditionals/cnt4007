#include "config.h"
#include "neighbors.h"
#include <algorithm>
#include "file_manager.h"
#include "logger.h"
#include "server_listener.h"
#include "peer_connection.h"
#include <iostream>
#include <vector>
#include <memory>
#include <thread>
#include <chrono>
#include <csignal>
#include <atomic>

std::atomic<bool> keepRunning(true);

void signalHandler(int signum) {
    std::cout << "\nInterrupt signal (" << signum << ") received. Shutting down...\n";
    keepRunning = false;
}

int main(int argc, char* argv[]) {
    if (argc != 2) {
        std::cerr << "Usage: " << argv[0] << " <peerID>" << std::endl;
        return 1;
    }

    uint32_t myPeerId = std::stoul(argv[1]);

    // Register signal handler for clean shutdown
    signal(SIGINT, signalHandler);

    try {
        // 1. Parse Configuration Files
        CommonConfig commonCfg = parseCommonConfig("Common.cfg");
        if (commonCfg.unchokingInterval <= 0 || commonCfg.optimisticUnchokingInterval <= 0 ||
            commonCfg.numPreferredNeighbors < 0) {
            throw std::runtime_error("Invalid neighbor configuration.");
        }
        std::vector<PeerInfo> allPeers = parsePeerInfoConfig("PeerInfo.cfg");

        // Find our own peer info
        PeerInfo myInfo{};
        bool foundSelf = false;
        int myIndex = -1;
        for (size_t i = 0; i < allPeers.size(); ++i) {
            if (allPeers[i].peerId == myPeerId) {
                myInfo = allPeers[i];
                myIndex = i;
                foundSelf = true;
                break;
            }
        }
        if (!foundSelf) {
            throw std::runtime_error("Peer ID " + std::to_string(myPeerId) + " not found in PeerInfo.cfg");
        }

        // 2. Initialize Logger
        Logger logger(myPeerId);
        logger.log("Peer[" + std::to_string(myPeerId) + "] starting up...");

        // 3. Share file state across incoming and outgoing connections
        FileManager files(myPeerId, commonCfg, myInfo.hasFile);
        PeerConnection::MessageHandler messageHandler = [](uint32_t peerId, const protocol::Message& msg) {
            std::cout << "[Main] Received message type " << static_cast<int>(msg.type) 
                      << " from Peer " << peerId << std::endl;
        };

        // 4. Start Server Listener (Listen for peers that start AFTER us)
        ServerListener server(myInfo.port, myPeerId, files, messageHandler);
        server.start();
        logger.log("Listening on port " + std::to_string(myInfo.port));

        // 5. Connect to peers that started BEFORE us (peers listed earlier in PeerInfo.cfg)
        std::vector<std::shared_ptr<PeerConnection>> outgoingConnections;
        
        for (int i = 0; i < myIndex; ++i) {
            const PeerInfo& target = allPeers[i];
            try {
                int sockfd = connectToPeer(target.hostname, target.port);
                
                auto conn = std::make_shared<PeerConnection>(sockfd, target.peerId, myPeerId, files, messageHandler);
                conn->startReadLoop();
                outgoingConnections.push_back(conn);
                
                std::cout << "[Main] Successfully connected to Peer " << target.peerId << std::endl;
            } catch (const std::exception& e) {
                std::cerr << "[Main] Failed to connect to Peer " << target.peerId << ": " << e.what() << std::endl;
            }
        }

        // 6. Main Loop
        // The peer stays alive until the completion condition is met or a SIGINT is received.
        using Clock = std::chrono::steady_clock;
        auto preferredInterval = std::chrono::seconds(commonCfg.unchokingInterval);
        auto optimisticInterval = std::chrono::seconds(commonCfg.optimisticUnchokingInterval);
        auto nextPreferred = Clock::now() + preferredInterval;
        auto nextOptimistic = Clock::now() + optimisticInterval;
        Neighbors neighbors;
        while (keepRunning) {
            auto connections = server.getConnections();
            connections.insert(connections.end(), outgoingConnections.begin(), outgoingConnections.end());
            if (files.hasCompleteFile()) {
                std::set<uint32_t> complete{myPeerId};
                for (const auto& conn : connections) {
                    if (conn->finishedExchange()) complete.insert(conn->getRemotePeerId());
                }
                if (std::all_of(allPeers.begin(), allPeers.end(), [&](const PeerInfo& peer) {
                    return complete.count(peer.peerId) != 0;
                })) break;
            }

            auto now = Clock::now();
            bool preferred = now >= nextPreferred;
            bool optimistic = now >= nextOptimistic;
            if (preferred || optimistic) {
                neighbors.update(connections, files, commonCfg.numPreferredNeighbors, preferred, optimistic);
                if (preferred) nextPreferred = now + preferredInterval;
                if (optimistic) nextOptimistic = now + optimisticInterval;
            }
            std::this_thread::sleep_until(std::min({nextPreferred, nextOptimistic,
                                                   now + std::chrono::milliseconds(250)}));
        }

        // 7. Graceful Shutdown
        logger.log("Peer[" + std::to_string(myPeerId) + "] shutting down.");
        server.stop();
        for (auto& conn : outgoingConnections) {
            conn->closeConnection();
        }

    } catch (const std::exception& e) {
        std::cerr << "[Fatal Error] " << e.what() << std::endl;
        return 1;
    }

    return 0;
}