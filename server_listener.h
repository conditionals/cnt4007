#ifndef SERVER_LISTENER_H
#define SERVER_LISTENER_H

#include "peer_connection.h"
#include <thread>
#include <atomic>
#include <vector>
#include <memory>
#include <mutex>

class ServerListener {
public:
    using MessageHandler = PeerConnection::MessageHandler;

    ServerListener(int port, uint32_t myPeerId, FileManager& files, MessageHandler handler);
    ~ServerListener();

    void start();
    void stop();
    std::vector<std::shared_ptr<PeerConnection>> getConnections();

private:
    int serverSockfd;
    int port;
    uint32_t myPeerId;
    FileManager& files;
    MessageHandler messageHandler;
    
    std::thread listenThread;
    std::atomic<bool> isListening;
    
    // Store connections to manage their lifetimes and prevent premature destruction
    std::vector<std::shared_ptr<PeerConnection>> connections;
    std::mutex connMutex;

    void acceptLoop();
};

#endif