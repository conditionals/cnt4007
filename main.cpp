#include "config.h"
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

// TODO: Global flag for graceful shutdown (Diego will tie this to the completion condition)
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

        // 3. Define the Message Handler (Placeholder for piece exchange logic)
        // TODO: Replace this lambda with the actual state machine implementation
        PeerConnection::MessageHandler messageHandler = [](uint32_t peerId, const protocol::Message& msg) {
            // TODO: Diego will implement the piece exchange logic here
            // For now, we just log that a message was received to prove the pipeline works
            std::cout << "[Main] Received message type " << static_cast<int>(msg.type) 
                      << " from Peer " << peerId << std::endl;
        };

        // 4. Start Server Listener (Listen for peers that start AFTER us)
        ServerListener server(myInfo.port, myPeerId, logger, messageHandler);
        server.start();
        logger.log("Listening on port " + std::to_string(myInfo.port));

        // 5. Connect to peers that started BEFORE us (peers listed earlier in PeerInfo.cfg)
        std::vector<std::shared_ptr<PeerConnection>> outgoingConnections;
        
        for (int i = 0; i < myIndex; ++i) {
            const PeerInfo& target = allPeers[i];
            try {
                logger.logConnectionMade(target.peerId);
                int sockfd = connectToPeer(target.hostname, target.port);
                
                auto conn = std::make_shared<PeerConnection>(sockfd, target.peerId, myPeerId, logger, messageHandler);
                outgoingConnections.push_back(conn);
                
                conn->sendHandshake();
                conn->start();
                
                std::cout << "[Main] Successfully connected to Peer " << target.peerId << std::endl;
            } catch (const std::exception& e) {
                std::cerr << "[Main] Failed to connect to Peer " << target.peerId << ": " << e.what() << std::endl;
            }
        }

        // 6. Main Loop
        // The peer stays alive until the completion condition is met or a SIGINT is received.
        while (keepRunning) {
            std::this_thread::sleep_for(std::chrono::seconds(1));
            
            // TODO: Diefo will add logic here to check if all peers have the complete file
            // if (allPeersHaveCompleteFile()) { keepRunning = false; }
        }

        // 7. Graceful Shutdown
        logger.log("Peer[" + std::to_string(myPeerId) + "] shutting down.");
        server.stop();
        for (auto& conn : outgoingConnections) {
            conn->close();
        }

    } catch (const std::exception& e) {
        std::cerr << "[Fatal Error] " << e.what() << std::endl;
        return 1;
    }

    return 0;
}