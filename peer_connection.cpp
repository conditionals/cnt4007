#include "peer_connection.h"
#include <iostream>
#include <unistd.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <netdb.h>
#include <cstring>
#include <stdexcept>

// Helper to establish outgoing TCP connection
int connectToPeer(const std::string& hostname, int port) {
    struct addrinfo hints{}, *res;
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;

    std::string portStr = std::to_string(port);
    if (getaddrinfo(hostname.c_str(), portStr.c_str(), &hints, &res) != 0) {
        throw std::runtime_error("Failed to resolve hostname: " + hostname);
    }

    int sockfd = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
    if (sockfd < 0) {
        freeaddrinfo(res);
        throw std::runtime_error("Failed to create socket");
    }

    if (connect(sockfd, res->ai_addr, res->ai_addrlen) < 0) {
        close(sockfd);
        freeaddrinfo(res);
        throw std::runtime_error("Failed to connect to " + hostname + ":" + std::to_string(port));
    }

    freeaddrinfo(res);
    return sockfd;
}

// Constructors
PeerConnection::PeerConnection(int sockfd, uint32_t remotePeerId, uint32_t myPeerId, Logger& logger, MessageHandler handler)
    : sockfd(sockfd), remotePeerId(remotePeerId), myPeerId(myPeerId), logger(logger), 
      messageHandler(handler), decoder(1024 * 1024), isConnected(true), 
      handshakeSent(false), handshakeReceived(false), isIncoming(false) {}

PeerConnection::PeerConnection(int sockfd, uint32_t myPeerId, Logger& logger, MessageHandler handler)
    : sockfd(sockfd), remotePeerId(0), myPeerId(myPeerId), logger(logger), 
      messageHandler(handler), decoder(1024 * 1024), isConnected(true), 
      handshakeSent(false), handshakeReceived(false), isIncoming(true) {}

PeerConnection::~PeerConnection() {
    close();
}

// Network Operations
void PeerConnection::sendAll(const protocol::Bytes& data) {
    size_t totalSent = 0;
    while (totalSent < data.size() && isConnected) {
        ssize_t sent = send(sockfd, data.data() + totalSent, data.size() - totalSent, MSG_NOSIGNAL);
        if (sent <= 0) {
            isConnected = false;
            break;
        }
        totalSent += sent;
    }
}

void PeerConnection::sendHandshake() {
    if (handshakeSent) return;
    protocol::Bytes handshake = protocol::encodeHandshake(myPeerId);
    sendAll(handshake);
    handshakeSent = true;
}

void PeerConnection::sendMessage(const protocol::Message& msg) {
    if (!isConnected) return;
    protocol::Bytes encoded = protocol::encodeMessage(msg);
    sendAll(encoded);
}

void PeerConnection::start() {
    readThread = std::thread(&PeerConnection::receiveLoop, this);
}

void PeerConnection::receiveLoop() {
    protocol::Bytes buffer(4096);
    
    while (isConnected) {
        ssize_t bytesRead = recv(sockfd, buffer.data(), buffer.size(), 0);
        
        if (bytesRead <= 0) {
            isConnected = false;
            break;
        }

        protocol::Bytes chunk(buffer.begin(), buffer.begin() + bytesRead);
        
        try {
            decoder.append(chunk);
        } catch (const std::exception& e) {
            std::cerr << "[PeerConnection] Decoder error for peer " << remotePeerId 
                      << ": " << e.what() << std::endl;
            isConnected = false;
            break;
        }

        // Verify Handshake
        if (!handshakeReceived && decoder.hasHandshake()) {
            handshakeReceived = true;
            uint32_t receivedId = decoder.getPeerId();
            
            if (isIncoming) {
                remotePeerId = receivedId;
                logger.logConnectedFrom(remotePeerId);
            } else {
                // Verify the peer is who we expected
                if (remotePeerId != receivedId) {
                    std::cerr << "[PeerConnection] Handshake verification failed! Expected " 
                              << remotePeerId << " but got " << receivedId << std::endl;
                    isConnected = false;
                    break;
                }
            }
        }

        // Route fully decoded messages to the handler
        while (decoder.hasMessage()) {
            protocol::Message msg = decoder.popMessage();
            if (messageHandler) {
                messageHandler(remotePeerId, msg);
            }
        }
    }
}

void PeerConnection::close() {
    if (isConnected) {
        isConnected = false;
        if (readThread.joinable()) {
            readThread.join();
        }
        ::close(sockfd);
    }
}