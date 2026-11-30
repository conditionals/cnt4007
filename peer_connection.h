#ifndef PEER_CONNECTION_H
#define PEER_CONNECTION_H

#include "protocol.h"
#include "stream_decoder.h"
#include "logger.h"
#include <functional>
#include <thread>
#include <atomic>
#include <cstdint>

class PeerConnection {
public:
    // TODO: The callback signature that Ian will implement
    using MessageHandler = std::function<void(uint32_t peerId, const protocol::Message& msg)>;

    // Constructor for an OUTGOING connection (we know the remotePeerId)
    PeerConnection(int sockfd, uint32_t remotePeerId, uint32_t myPeerId, Logger& logger, MessageHandler handler);
    
    // Constructor for an INCOMING connection (remotePeerId is unknown until handshake)
    PeerConnection(int sockfd, uint32_t myPeerId, Logger& logger, MessageHandler handler);

    ~PeerConnection();

    // Starts the background thread to read from the socket and decode messages
    void start();

    // Sends the initial 32-byte handshake
    void sendHandshake();

    // Sends a fully encoded protocol message
    void sendMessage(const protocol::Message& msg);

    // Gracefully closes the socket and joins the read thread
    void close();

    uint32_t getRemotePeerId() const { return remotePeerId; }

private:
    int sockfd;
    uint32_t myPeerId;
    uint32_t remotePeerId; // 0 if incoming and handshake not yet received
    Logger& logger;
    MessageHandler messageHandler;
    
    protocol::StreamDecoder decoder;
    std::thread readThread;
    
    std::atomic<bool> isConnected;
    std::atomic<bool> handshakeSent;
    std::atomic<bool> handshakeReceived;
    bool isIncoming; // Flag to differentiate connection direction for logging

    void receiveLoop();
    void sendAll(const protocol::Bytes& data);
};

// Helper function to resolve hostname and establish a TCP connection
int connectToPeer(const std::string& hostname, int port);

#endif