#ifndef SERVER_LISTENER_H
#define SERVER_LISTENER_H

#include "peer_connection.h"
#include "logger.h"
#include <thread>
#include <atomic>
#include <vector>
#include <memory>
#include <mutex>

class ServerListener {
public:
    using MessageHandler = PeerConnection::MessageHandler;

    ServerListener(int port, uint32_t myPeerId, Logger& logger, MessageHandler handler);
    ~ServerListener();

    void start();
    void stop();

private:
    int serverSockfd;
    int port;
    uint32_t myPeerId;
    Logger& logger;
    MessageHandler messageHandler;
    
    std::thread listenThread;
    std::atomic<bool> isListening;
    
    // Store connections to manage their lifetimes and prevent premature destruction
    std::vector<std::shared_ptr<PeerConnection>> connections;
    std::mutex connMutex;

    void acceptLoop();
};

#endif