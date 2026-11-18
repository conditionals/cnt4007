#include "peer_connection.h"
#include "file_manager.h"
#include <iostream>
#include <unistd.h>
#include <sys/socket.h>
#include <cerrno>
#include <poll.h>
#include <stdexcept>

// Helper to send all bytes (handles partial sends)
void sendAll(int sockfd, const protocol::Bytes& data) {
    size_t totalSent = 0;
    while (totalSent < data.size()) {
        ssize_t sent = send(sockfd, data.data() + totalSent, data.size() - totalSent, MSG_NOSIGNAL);
        if (sent < 0 && errno == EINTR) continue;
        if (sent <= 0) {
            throw std::runtime_error("Failed to send data to socket.");
        }
        totalSent += sent;
    }
}

PeerConnection::PeerConnection(int socketFd, uint32_t remotePeerId, uint32_t myPeerId, FileManager& fileMgr)
    : sockfd(socketFd), myPeerId(myPeerId), remotePeerId(remotePeerId), 
      fileManager(fileMgr), neighborPieces(fileMgr.getTotalPieces(), false),
      decoder(1024 * 1024), isConnected(true) {} // 1MB max msg size

PeerConnection::PeerConnection(int socketFd, uint32_t myPeerId, FileManager& fileMgr)
    : PeerConnection(socketFd, 0, myPeerId, fileMgr) {}

PeerConnection::~PeerConnection() {
    closeConnection();
}

void PeerConnection::sendHandshake() {
    protocol::Bytes handshake = protocol::encodeHandshake(myPeerId);
    std::lock_guard<std::mutex> lock(sendMutex);
    if (!isConnected) throw std::runtime_error("Connection is closed.");
    sendAll(sockfd, handshake);
    std::cout << "[Network] Peer " << myPeerId << " sent handshake to Peer " << remotePeerId << std::endl;
}

void PeerConnection::sendMessage(const protocol::Message& msg) {
    protocol::Bytes encoded = protocol::encodeMessage(msg);
    std::lock_guard<std::mutex> lock(sendMutex);
    if (!isConnected) throw std::runtime_error("Connection is closed.");
    sendAll(sockfd, encoded);
}

void PeerConnection::startReadLoop() {
    // Launch a dedicated thread for this peer to handle incoming TCP data
    readThread = std::thread(&PeerConnection::receiveLoop, this);
}

void PeerConnection::receiveLoop() {
    protocol::Bytes buffer(4096);
    try {
        while (isConnected) {
            // Another connection can finish or release a piece while this socket is idle.
            bool recheck = lastInterestSent.value_or(false);
            pollfd descriptor{sockfd, POLLIN, 0};
            int ready = poll(&descriptor, 1, recheck ? 500 : -1);
            if (ready < 0 && errno == EINTR) continue;
            if (ready < 0) throw std::runtime_error("Socket poll failed.");
            if (ready > 0) {
                ssize_t count = recv(sockfd, buffer.data(), buffer.size(), 0);
                if (count < 0 && errno == EINTR) continue;
                if (count < 0) throw std::runtime_error("Socket read failed.");
                if (count == 0) break;
                decoder.append({buffer.begin(), buffer.begin() + count});
                if (decoder.hasHandshake()) {
                    auto id = decoder.getPeerId();
                    if (remotePeerId != 0 && remotePeerId != id) {
                        throw std::runtime_error("Unexpected peer ID in handshake.");
                    }
                    remotePeerId = id;
                }
                while (decoder.hasMessage()) handleMessage(decoder.popMessage());
            }
            if (recheck) updateInterest();
            requestNextPiece();
        }
    } catch (const std::exception& e) {
        if (isConnected) std::cerr << "[Network] " << e.what() << std::endl;
    }
    if (pendingPiece) fileManager.releaseRequest(remotePeerId);
    isConnected = false;
    shutdown(sockfd, SHUT_RDWR);
}

void PeerConnection::requestNextPiece() {
    if (choked || pendingPiece || !lastInterestSent.value_or(false)) return;
    pendingPiece = fileManager.reservePiece(remotePeerId, neighborPieces);
    if (pendingPiece) {
        sendMessage(protocol::makeIndexMessage(protocol::MessageType::Request, *pendingPiece));
    }
}

void PeerConnection::updateInterest() {
    bool interested = fileManager.needsAnyPiece(neighborPieces);
    if (lastInterestSent == interested) return;
    auto type = interested ? protocol::MessageType::Interested : protocol::MessageType::NotInterested;
    sendMessage({type, {}});
    lastInterestSent = interested;
}

void PeerConnection::handleMessage(const protocol::Message& msg) {
    using protocol::MessageType;
    switch (msg.type) {
    case MessageType::Bitfield:
        neighborPieces = protocol::unpackBitfield(msg.payload, fileManager.getTotalPieces());
        updateInterest();
        break;
    case MessageType::Have:
        neighborPieces.at(protocol::getPieceIndex(msg)) = true;
        updateInterest();
        break;
    case MessageType::Unchoke:
        choked = false;
        break;
    case MessageType::Choke:
        choked = true;
        if (pendingPiece) fileManager.releaseRequest(remotePeerId);
        pendingPiece.reset();
        break;
    case MessageType::Piece: {
        auto index = protocol::getPieceIndex(msg);
        if (pendingPiece != index) break; // A reply can arrive after a choke.
        fileManager.savePiece(index, {msg.payload.begin() + 4, msg.payload.end()});
        pendingPiece.reset();
        break;
    }
    default:
        std::cout << "[Message] Peer " << myPeerId << " received message type: "
                  << static_cast<int>(msg.type) << " from Peer " << remotePeerId << std::endl;
    }
}

void PeerConnection::closeConnection() {
    if (sockfd < 0) return;
    isConnected = false;
    shutdown(sockfd, SHUT_RDWR);
    if (readThread.joinable()) readThread.join();
    std::lock_guard<std::mutex> lock(sendMutex);
    close(sockfd);
    sockfd = -1;
}
