#include "server_listener.h"
#include <iostream>
#include <unistd.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <cstring>
#include <stdexcept>

ServerListener::ServerListener(int port, uint32_t myPeerId, FileManager& files, MessageHandler handler)
    : serverSockfd(-1), port(port), myPeerId(myPeerId), files(files),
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
        auto conn = std::make_shared<PeerConnection>(clientSockfd, myPeerId, files, messageHandler);
        
        try {
            conn->startReadLoop();
        } catch (const std::exception& e) {
            std::cerr << "[ServerListener] Failed to start connection: " << e.what() << std::endl;
            continue;
        }
        std::lock_guard<std::mutex> lock(connMutex);
        connections.push_back(conn);
    }
}

void ServerListener::stop() {
    if (isListening) {
        isListening = false;
        // Wake accept() before joining the listener and closing its descriptor.
        if (serverSockfd >= 0) {
            ::shutdown(serverSockfd, SHUT_RDWR);
        }
        if (listenThread.joinable()) {
            listenThread.join();
        }
        ::close(serverSockfd);
        serverSockfd = -1;
        
        // Clean up all peer connections
        std::lock_guard<std::mutex> lock(connMutex);
        for (auto& conn : connections) {
            conn->closeConnection();
        }
        connections.clear();
    }
}
std::vector<std::shared_ptr<PeerConnection>> ServerListener::getConnections() {
    std::lock_guard<std::mutex> lock(connMutex);
    return connections;
}
