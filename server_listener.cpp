#include "server_listener.h"
#include <iostream>
#include <unistd.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <cstring>
#include <stdexcept>

ServerListener::ServerListener(int port, uint32_t myPeerId, Logger& logger, MessageHandler handler)
    : serverSockfd(-1), port(port), myPeerId(myPeerId), logger(logger), 
      messageHandler(handler), isListening(false) {}

ServerListener::~ServerListener() {
    stop();
}

void ServerListener::start() {
    serverSockfd = socket(AF_INET, SOCK_STREAM, 0);
    if (serverSockfd < 0) {
        throw std::runtime_error("Failed to create server socket");
    }

    // Allow port reuse to prevent "Address already in use" errors during testing
    int opt = 1;
    setsockopt(serverSockfd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    struct sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = INADDR_ANY;
    addr.sin_port = htons(port);

    if (bind(serverSockfd, (struct sockaddr*)&addr, sizeof(addr)) < 0) {
        throw std::runtime_error("Failed to bind to port " + std::to_string(port));
    }

    if (listen(serverSockfd, 10) < 0) {
        throw std::runtime_error("Failed to listen on port " + std::to_string(port));
    }

    isListening = true;
    listenThread = std::thread(&ServerListener::acceptLoop, this);
}

void ServerListener::acceptLoop() {
    while (isListening) {
        struct sockaddr_in clientAddr{};
        socklen_t clientLen = sizeof(clientAddr);
        
        int clientSockfd = accept(serverSockfd, (struct sockaddr*)&clientAddr, &clientLen);
        
        if (clientSockfd < 0) {
            if (isListening) {
                std::cerr << "[ServerListener] Accept failed" << std::endl;
            }
            continue;
        }

        // Create a new PeerConnection for this incoming client
        // We use the incoming constructor because we don't know their Peer ID yet
        auto conn = std::make_shared<PeerConnection>(clientSockfd, myPeerId, logger, messageHandler);
        
        {
            std::lock_guard<std::mutex> lock(connMutex);
            connections.push_back(conn);
        }

        // Send our handshake first, then start reading theirs
        conn->sendHandshake();
        conn->start();
    }
}

void ServerListener::stop() {
    if (isListening) {
        isListening = false;
        // Close the server socket to unblock the accept() call
        if (serverSockfd >= 0) {
            ::close(serverSockfd);
        }
        if (listenThread.joinable()) {
            listenThread.join();
        }
        
        // Clean up all peer connections
        std::lock_guard<std::mutex> lock(connMutex);
        for (auto& conn : connections) {
            conn->close();
        }
        connections.clear();
    }
}